/*
 * nyausb ESP32-S3 USB Audio UAC1 firmware for the sound analyzer board.
 *
 * Board hardware:
 *   I2S TX -> STA339BWS: MCLK=14, BCLK=13, WS=12, DOUT=11
 *   STA339BWS control:   I2C SDA=15, SCL=16, addr 0x1D
 *   AMP_RES=10, PWRDN=17
 *   Microphone: ADC1_CH8 (GPIO9)
 *
 * USB: 1209:0008, UAC1 speaker (stereo 48 kHz S16) + microphone (mono 48 kHz).
 */
#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/stream_buffer.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "driver/i2c_master.h"
#include "esp_adc/adc_continuous.h"
#include "soc/soc_caps.h"

#include "nyausb/nyausb.h"
#include "nyausb_backend_esp32s3.h"

static const char *TAG = "nyausb_audio";

#define PIN_I2S_MCLK 14
#define PIN_I2S_BCLK 13
#define PIN_I2S_WS 12
#define PIN_I2S_DOUT 11
#define PIN_AMP_RESET 10
#define PIN_AMP_POWERDN 17
#define PIN_I2C_SDA 15
#define PIN_I2C_SCL 16

#define AUDIO_SAMPLE_RATE 48000
#define PLAY_CHANNELS 2
#define CAP_CHANNELS 1
#define PLAY_PACKET_BYTES (48 * PLAY_CHANNELS * 2)
#define CAP_PACKET_BYTES (48 * CAP_CHANNELS * 2)

#define MIC_ADC_UNIT ADC_UNIT_1
#define MIC_ADC_CHANNEL ADC_CHANNEL_8

#define ADC_FRAME_SAMPLES 48
#define ADC_FRAME_BYTES (ADC_FRAME_SAMPLES * SOC_ADC_DIGI_RESULT_BYTES)

#define PLAY_Q_SLOTS 8u
#define PLAY_HIGH_WATER 6u
#define CAP_SB_SIZE 4096

#define STA339_CONFA 0x00
#define STA339_CONFB 0x01
#define STA339_CONFC 0x02
#define STA339_CONFD 0x03
#define STA339_CONFF 0x05
#define STA339_MVOL 0x07
#define STA339_C1VOL 0x08
#define STA339_C2VOL 0x09
#define STA339_C3VOL 0x0A
#define STA339_AUTO1 0x0B
#define STA339_C3CFG 0x10

static nyausb_audio_t s_audio;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

static i2s_chan_handle_t s_i2s_tx;
static i2c_master_bus_handle_t s_i2c_bus;
static i2c_master_dev_handle_t s_amp_dev;
static adc_continuous_handle_t s_adc;
typedef struct play_item {
    uint16_t len;
    uint8_t data[PLAY_PACKET_BYTES];
} play_item_t;

static QueueHandle_t s_play_q;
static StreamBufferHandle_t s_cap_sb;
static TaskHandle_t s_usb_task;
static esp_timer_handle_t s_usb_timer;
static uint8_t s_amp_mute;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

/* ------------------------------------------------------------------------- */
/* STA339BWS amplifier                                                       */
/* ------------------------------------------------------------------------- */

static esp_err_t amp_write(uint8_t reg, uint8_t value)
{
    uint8_t buf[2];
    buf[0] = reg;
    buf[1] = value;
    return i2c_master_transmit(s_amp_dev, buf, 2u, 100);
}

static void amp_set_volume(void)
{
    /*
     * Windows maps the UAC volume slider to [-127..+127] dB (1/256 dB).
     * Compress the whole slider into a safe physical attenuation range
     * [6..80] dB so 0..100% of the Windows slider is useful and the top
     * is 6 dB below the amplifier's 0 dB gain to avoid high-volume ringing.
     * STA339BWS C3VOL: 0x60 = 0 dB, 0x61..0xD7 = -0.5 dB steps to -59.5 dB,
     * 0xD8..0xEC = -60..-80 dB, 0xFF = hard mute.
     */
    uint8_t reg;

    if (s_amp_mute != 0u) {
        reg = 0xFFu;
    } else {
        int32_t v = (int32_t)s_audio.play_volume; /* 1/256 dB, -32512..32512 */
        int32_t span = 32512 - v;
        int32_t att_db;
        if (span < 0) {
            span = 0;
        } else if (span > 65024) {
            span = 65024;
        }
        att_db = 6 + (span * 74) / 65024; /* 6..80 dB attenuation */
        if (att_db < 60) {
            reg = (uint8_t)(0x60u + (uint32_t)att_db * 2u);
        } else {
            if (att_db > 80) {
                att_db = 80;
            }
            reg = (uint8_t)(0xD8u + (uint32_t)att_db - 60u);
        }
    }
    (void)amp_write(STA339_C3VOL, reg);
}

static esp_err_t amp_init(void)
{
    static const uint8_t seq[][2] = {
        { STA339_CONFA, 0x63u },
        { STA339_CONFB, 0x81u },
        { STA339_CONFF, 0x5Fu },
        { STA339_MVOL, 0xC0u },
        { STA339_CONFC, 0x96u },
        { STA339_CONFD, 0x04u },
        { STA339_AUTO1, 0x90u },
        { STA339_C3CFG, 0x83u },
        { STA339_MVOL, 0x00u },
        { STA339_C1VOL, 0xFFu },
        { STA339_C2VOL, 0xFFu },
        { STA339_C3VOL, 0xFFu },
        { STA339_CONFF, 0xDFu }
    };
    i2c_master_bus_config_t bus_cfg;
    i2c_device_config_t dev_cfg;
    esp_err_t err;
    size_t i;

    memset(&bus_cfg, 0, sizeof(bus_cfg));
    bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    bus_cfg.i2c_port = I2C_NUM_0;
    bus_cfg.scl_io_num = PIN_I2C_SCL;
    bus_cfg.sda_io_num = PIN_I2C_SDA;
    bus_cfg.glitch_ignore_cnt = 7;
    bus_cfg.flags.enable_internal_pullup = true;
    err = i2c_new_master_bus(&bus_cfg, &s_i2c_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c bus init failed: %d", (int)err);
        return err;
    }

    memset(&dev_cfg, 0, sizeof(dev_cfg));
    dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev_cfg.device_address = 0x1Du;
    dev_cfg.scl_speed_hz = 400000;
    err = i2c_master_bus_add_device(s_i2c_bus, &dev_cfg, &s_amp_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c add device failed: %d", (int)err);
        return err;
    }

    for (i = 0u; i < (sizeof(seq) / sizeof(seq[0])); i++) {
        err = amp_write(seq[i][0], seq[i][1]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "STA339 write 0x%02X failed: %d",
                     (unsigned)seq[i][0], (int)err);
            return err;
        }
    }
    vTaskDelay(pdMS_TO_TICKS(215));
    amp_set_volume();
    ESP_LOGI(TAG, "STA339BWS initialized");
    return ESP_OK;
}

static void amp_gpio_init(void)
{
    gpio_reset_pin(PIN_AMP_RESET);
    gpio_set_direction(PIN_AMP_RESET, GPIO_MODE_OUTPUT);
    gpio_set_pull_mode(PIN_AMP_RESET, GPIO_FLOATING);
    gpio_set_level(PIN_AMP_RESET, 0);

    gpio_reset_pin(PIN_AMP_POWERDN);
    gpio_set_direction(PIN_AMP_POWERDN, GPIO_MODE_OUTPUT);
    gpio_set_pull_mode(PIN_AMP_POWERDN, GPIO_FLOATING);
    gpio_set_level(PIN_AMP_POWERDN, 1);
}

/* ------------------------------------------------------------------------- */
/* I2S playback                                                              */
/* ------------------------------------------------------------------------- */

static esp_err_t i2s_init(void)
{
    i2s_chan_config_t chan_cfg =
        I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE),
        .slot_cfg = I2S_STD_MSB_SLOT_DEFAULT_CONFIG(
            I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = PIN_I2S_MCLK,
            .bclk = PIN_I2S_BCLK,
            .ws = PIN_I2S_WS,
            .dout = PIN_I2S_DOUT,
            .din = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false
            }
        }
    };
    esp_err_t err;

    err = i2s_new_channel(&chan_cfg, &s_i2s_tx, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_new_channel failed: %d", (int)err);
        return err;
    }

    err = i2s_channel_init_std_mode(s_i2s_tx, &std_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s init std failed: %d", (int)err);
        return err;
    }
    {
        uint8_t zeros[2] = { 0u, 0u };
        size_t loaded = 0u;
        (void)i2s_channel_preload_data(s_i2s_tx, zeros, sizeof(zeros), &loaded);
    }
    return ESP_OK;
}

static void i2s_task(void *arg)
{
    uint8_t buf[PLAY_PACKET_BYTES];
    uint8_t last_frame[4] = { 0u, 0u, 0u, 0u };
    uint8_t have_frame = 0u;
    play_item_t item;
    (void)arg;

    if (i2s_channel_enable(s_i2s_tx) != ESP_OK) {
        vTaskDelete(NULL);
        return;
    }

    for (;;) {
        size_t written = 0u;
        size_t frames;
        if (xQueueReceive(s_play_q, &item, pdMS_TO_TICKS(2)) == pdTRUE) {
            size_t copy_len = item.len;
            if (copy_len > sizeof(buf)) {
                copy_len = sizeof(buf);
            }
            copy_len -= copy_len % 4u;
            memcpy(buf, item.data, copy_len);
            frames = copy_len / 4u;
            if (frames > 0u) {
                memcpy(last_frame, buf + copy_len - 4u, 4u);
                have_frame = 1u;
            }
        } else {
            frames = 0u;
        }
        while (frames < PLAY_PACKET_BYTES / 4u) {
            if (have_frame != 0u) {
                memcpy(buf + frames * 4u, last_frame, 4u);
            } else {
                memset(buf + frames * 4u, 0, 4u);
            }
            frames++;
        }
        (void)i2s_channel_write(s_i2s_tx, buf, sizeof(buf), &written,
                                portMAX_DELAY);
    }
}

/* ------------------------------------------------------------------------- */
/* ADC microphone capture                                                    */
/* ------------------------------------------------------------------------- */

static esp_err_t adc_init(void)
{
    adc_continuous_handle_cfg_t cfg;
    adc_continuous_config_t dig_cfg;
    adc_digi_pattern_config_t pattern[1];
    esp_err_t err;

    memset(&cfg, 0, sizeof(cfg));
    cfg.max_store_buf_size = ADC_FRAME_BYTES * 8u;
    cfg.conv_frame_size = ADC_FRAME_BYTES;
    err = adc_continuous_new_handle(&cfg, &s_adc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "adc new handle failed: %d", (int)err);
        return err;
    }

    memset(pattern, 0, sizeof(pattern));
    pattern[0].atten = ADC_ATTEN_DB_12;
    pattern[0].channel = MIC_ADC_CHANNEL;
    pattern[0].unit = MIC_ADC_UNIT;
    pattern[0].bit_width = ADC_BITWIDTH_12;

    memset(&dig_cfg, 0, sizeof(dig_cfg));
    dig_cfg.pattern_num = 1;
    dig_cfg.sample_freq_hz = AUDIO_SAMPLE_RATE;
    dig_cfg.conv_mode = ADC_CONV_SINGLE_UNIT_1;
    dig_cfg.format = ADC_DIGI_OUTPUT_FORMAT_TYPE2;
    dig_cfg.adc_pattern = pattern;
    err = adc_continuous_config(s_adc, &dig_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "adc config failed: %d", (int)err);
        return err;
    }
    err = adc_continuous_start(s_adc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "adc start failed: %d", (int)err);
    }
    return err;
}

static void adc_task(void *arg)
{
    uint8_t raw[ADC_FRAME_BYTES] __attribute__((aligned(4)));
    int16_t pcm[ADC_FRAME_SAMPLES];
    (void)arg;

    for (;;) {
        uint32_t out_len = 0u;
        esp_err_t err = adc_continuous_read(s_adc, raw, sizeof(raw), &out_len,
                                            pdMS_TO_TICKS(100));
        if (err != ESP_OK || out_len == 0u) {
            continue;
        }
        {
            uint32_t count = out_len / SOC_ADC_DIGI_RESULT_BYTES;
            uint32_t n = 0u;
            uint32_t i;
            for (i = 0u; i < count; i++) {
                adc_digi_output_data_t *p = (adc_digi_output_data_t *)
                    (raw + i * SOC_ADC_DIGI_RESULT_BYTES);
                if (p->type2.channel == MIC_ADC_CHANNEL &&
                    p->type2.unit == MIC_ADC_UNIT) {
                    int32_t v = ((int32_t)p->type2.data - 2048) << 4;
                    if (v > 32767) {
                        v = 32767;
                    } else if (v < -32768) {
                        v = -32768;
                    }
                    pcm[n++] = (int16_t)v;
                }
            }
            if (n > 0u) {
                (void)xStreamBufferSend(s_cap_sb, pcm,
                                        n * (uint32_t)sizeof(int16_t), 0u);
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* nyausb Audio callbacks                                                    */
/* ------------------------------------------------------------------------- */

static void cb_playback(nyausb_audio_t *audio, void *user,
                        const uint8_t *data, uint16_t len)
{
    play_item_t item;
    uint16_t copy_len;
    (void)audio;
    (void)user;

    if (len == 0u || len > PLAY_PACKET_BYTES || uxQueueSpacesAvailable(s_play_q) == 0u) {
        return;
    }
    copy_len = len;
    if (copy_len == PLAY_PACKET_BYTES &&
        uxQueueMessagesWaiting(s_play_q) >= PLAY_HIGH_WATER) {
        /* Near overflow: drop one stereo frame to follow the I2S clock. */
        data += 4u;
        copy_len = (uint16_t)(copy_len - 4u);
    }
    copy_len = (uint16_t)(copy_len & ~3u);
    if (copy_len == 0u) {
        return;
    }
    item.len = copy_len;
    memcpy(item.data, data, copy_len);
    (void)xQueueSend(s_play_q, &item, 0u);
}

static uint16_t cb_capture(nyausb_audio_t *audio, void *user,
                           uint8_t *data, uint16_t max_len)
{
    size_t got;
    (void)audio;
    (void)user;
    got = xStreamBufferReceive(s_cap_sb, data, max_len, 0u);
    return (uint16_t)got;
}

static void cb_control(nyausb_audio_t *audio, void *user, bool capture_path,
                       uint8_t mute, int16_t volume)
{
    (void)audio;
    (void)user;
    (void)volume;
    if (!capture_path) {
        s_amp_mute = mute;
        amp_set_volume();
    }
}

/* ------------------------------------------------------------------------- */
/* USB task and timer tick                                                   */
/* ------------------------------------------------------------------------- */

static void usb_timer_cb(void *arg)
{
    (void)arg;
    if (s_usb_task != NULL) {
        (void)xTaskNotifyGive(s_usb_task);
    }
}

static void usb_task(void *arg)
{
    (void)arg;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5));
        nyausb_task(&s_dev);
    }
}

void app_main(void)
{
    nyausb_audio_config_t ac;
    nyausb_function_t *functions[1];
    nyausb_status_t status;
    esp_timer_create_args_t timer_args;
    esp_err_t err;

    s_play_q = xQueueCreate(PLAY_Q_SLOTS, sizeof(play_item_t));
    s_cap_sb = xStreamBufferCreate(CAP_SB_SIZE, 1u);
    if (s_play_q == NULL || s_cap_sb == NULL) {
        ESP_LOGE(TAG, "audio queue allocation failed");
        return;
    }

    nyausb_audio_config_defaults(&ac);
    ac.interface_string = rom_str("Audio");
    ac.playback_string = rom_str("Speakers");
    ac.capture_string = rom_str("Microphone");
    ac.playback = 1u;
    ac.capture = 1u;
    ac.playback_channels = PLAY_CHANNELS;
    ac.capture_channels = CAP_CHANNELS;
    ac.sample_rate = AUDIO_SAMPLE_RATE;
    nyausb_audio_callbacks_t cb;

    memset(&cb, 0, sizeof(cb));
    cb.playback = cb_playback;
    cb.capture = cb_capture;
    cb.control_changed = cb_control;
    nyausb_audio_init(&s_audio, NULL, &ac, &cb);
    s_audio.play_volume = 0; /* middle of UAC volume range (safe initial) */

    amp_gpio_init();
    gpio_set_level(PIN_AMP_RESET, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(PIN_AMP_RESET, 1);
    vTaskDelay(pdMS_TO_TICKS(1));

    err = i2s_init();
    if (err != ESP_OK) {
        return;
    }
    (void)xTaskCreate(i2s_task, "i2s_tx", 4096, NULL, 6, NULL);
    vTaskDelay(pdMS_TO_TICKS(5));

    err = amp_init();
    if (err != ESP_OK) {
        return;
    }

    err = adc_init();
    if (err != ESP_OK) {
        return;
    }
    (void)xTaskCreate(adc_task, "adc_mic", 4096, NULL, 6, NULL);

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x0008u;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.max_power = 50u;
    s_cfg.manufacturer = rom_str("nyausb");
    s_cfg.product = rom_str("nyausb Audio");
    s_cfg.serial = rom_str("ESP32S3-AUDIO");

    functions[0] = &s_audio.function;
    s_backend = nyausb_backend_esp32s3();
    status = nyausb_init(&s_dev, &s_backend, &s_cfg, functions, 1u);
    if (status != NYAUSB_OK) {
        ESP_LOGE(TAG, "nyausb_init failed: %u", (unsigned)status);
        return;
    }
    status = nyausb_set_connected(&s_dev, true);
    if (status != NYAUSB_OK) {
        ESP_LOGE(TAG, "nyausb_set_connected failed: %u", (unsigned)status);
        return;
    }

    (void)xTaskCreate(usb_task, "nyausb", 4096, NULL, 10, &s_usb_task);
    memset(&timer_args, 0, sizeof(timer_args));
    timer_args.callback = usb_timer_cb;
    timer_args.arg = NULL;
    timer_args.dispatch_method = ESP_TIMER_TASK;
    timer_args.name = "usb_tick";
    err = esp_timer_create(&timer_args, &s_usb_timer);
    if (err == ESP_OK) {
        err = esp_timer_start_periodic(s_usb_timer, 250);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "usb timer start failed: %d", (int)err);
    }
    ESP_LOGI(TAG, "nyausb Audio UAC1 started (1209:0008)");
}
