/*
 * nyausb ESP32-S3 AVRISP mkII (V2 protocol) programmer with real ISP pins.
 *
 * Bit-banged SPI mode 0 + RESET control on GPIO:
 *   SCK   = GPIO4  -> AVR SCK   (Arduino Nano D13)
 *   MOSI  = GPIO5  -> AVR MOSI  (Arduino Nano D11)
 *   MISO  = GPIO6  <- AVR MISO  (Arduino Nano D12, via 1k/2k divider if the
 *                               target runs at 5 V)
 *   RESET = GPIO7  -> AVR RESET (Arduino Nano RESET)
 *   GND   <-> AVR GND
 *
 * Target power: 3.3 V (safe direct connection) or 5 V with a divider on MISO.
 * VID:PID 1209:0007, bulk OUT 0x01 / IN 0x81.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "esp_log.h"
#include "esp_rom_sys.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "nyausb/nyausb.h"
#include "nyausb/avrisp.h"
#include "nyausb_backend_esp32s3.h"

#define PIN_SCK 4
#define PIN_MOSI 5
#define PIN_MISO 6
#define PIN_RESET 7

static const char *TAG = "avrisp_hw";

static nyausb_avrisp_t s_avr;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

/* Half-period of SCK in microseconds (minimum 2 us -> about 200 kHz max
 * with bit-bang overhead; safe for 1 MHz AVR targets and above). */
static uint32_t s_half_us = 4u;

/* SPI clock frequencies for AVRISP mkII SCK_DURATION indices (Atmel table). */
static const uint32_t s_sck_hz[] = {
    8000000u, 4000000u, 2000000u, 1000000u, 500000u, 250000u, 125000u,
    91472u, 87185u, 83099u, 79204u, 75492u, 71954u, 68582u, 65368u,
    62304u
};

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static void pin_cfg(int pin, gpio_mode_t mode, bool pull_up)
{
    gpio_config_t io;

    memset(&io, 0, sizeof(io));
    io.pin_bit_mask = (1ULL << pin);
    io.mode = mode;
    io.pull_up_en = pull_up ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io.intr_type = GPIO_INTR_DISABLE;
    (void)gpio_config(&io);
}

static void isp_gpio_init(void)
{
    pin_cfg(PIN_SCK, GPIO_MODE_INPUT, false);
    pin_cfg(PIN_MOSI, GPIO_MODE_INPUT, false);
    pin_cfg(PIN_MISO, GPIO_MODE_INPUT, true);
    pin_cfg(PIN_RESET, GPIO_MODE_INPUT, true);
}

static uint8_t isp_transfer(void *user, uint8_t out)
{
    uint8_t in = 0u;
    int i;

    (void)user;
    for (i = 7; i >= 0; i--) {
        gpio_set_level(PIN_MOSI, ((out >> i) & 1u) ? 1 : 0);
        esp_rom_delay_us(s_half_us);
        gpio_set_level(PIN_SCK, 1);
        esp_rom_delay_us(s_half_us);
        if (gpio_get_level(PIN_MISO) != 0) {
            in |= (uint8_t)(1u << i);
        }
        gpio_set_level(PIN_SCK, 0);
    }
    return in;
}

static void isp_set_reset(void *user, bool asserted, uint8_t polarity)
{
    (void)user;
    if (asserted) {
        /* polarity 1: active low; polarity 0: active high. */
        int level = (polarity != 0u) ? 0 : 1;
        gpio_set_level(PIN_RESET, level);
        gpio_set_direction(PIN_RESET, GPIO_MODE_OUTPUT);
    } else {
        /* Release RESET to high-Z (target pull-up keeps it inactive). */
        gpio_set_direction(PIN_RESET, GPIO_MODE_INPUT);
    }
}

static void isp_set_sck(void *user, uint8_t duration)
{
    uint32_t freq;
    uint32_t half;

    (void)user;
    if (duration < (uint8_t)(sizeof(s_sck_hz) / sizeof(s_sck_hz[0]))) {
        freq = s_sck_hz[duration];
    } else {
        freq = 50000u;
    }
    half = (500000u + freq - 1u) / freq;
    if (half < 2u) {
        half = 2u;
    }
    s_half_us = half;
}

static void isp_enable(void *user, bool enabled)
{
    (void)user;
    if (enabled) {
        gpio_set_level(PIN_SCK, 0);
        gpio_set_level(PIN_MOSI, 0);
        gpio_set_direction(PIN_SCK, GPIO_MODE_OUTPUT);
        gpio_set_direction(PIN_MOSI, GPIO_MODE_OUTPUT);
        gpio_set_direction(PIN_RESET, GPIO_MODE_INPUT);
    } else {
        gpio_set_direction(PIN_SCK, GPIO_MODE_INPUT);
        gpio_set_direction(PIN_MOSI, GPIO_MODE_INPUT);
        gpio_set_direction(PIN_RESET, GPIO_MODE_INPUT);
    }
}

static void isp_delay_ms(void *user, uint16_t ms)
{
    (void)user;
    if (ms == 0u) {
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(ms));
}

static void usb_task(void *arg)
{
    (void)arg;
    for (;;) {
        nyausb_task(&s_dev);
        vTaskDelay(1);
    }
}

void app_main(void)
{
    nyausb_avrisp_config_t ac;
    nyausb_avrisp_callbacks_t cb;
    nyausb_function_t *functions[1];
    nyausb_status_t status;

    isp_gpio_init();

    nyausb_avrisp_config_defaults(&ac);
    memset(&cb, 0, sizeof(cb));
    cb.transfer = isp_transfer;
    cb.set_reset = isp_set_reset;
    cb.set_sck = isp_set_sck;
    cb.enable = isp_enable;
    cb.delay_ms = isp_delay_ms;
    ac.interface_string = rom_str("AVRISP");
    ac.build_number_low = 4u;
    ac.build_number_high = 5u;
    ac.hw_version = 3u;
    ac.sw_major = 1u;
    ac.sw_minor = 2u;
    ac.vtarget = 50u;
    ac.sck_duration = 6u;
    ac.reset_polarity = 1u;
    ac.discharge_delay = 7u;
    nyausb_avrisp_init(&s_avr, NULL, &ac, &cb);

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x0007u;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.device_class = 0xFFu;
    s_cfg.device_subclass = 0x00u;
    s_cfg.device_protocol = 0x00u;
    s_cfg.max_power = 50u;
    s_cfg.manufacturer = rom_str("nyausb");
    s_cfg.product = rom_str("nyausb AVRISP");
    s_cfg.serial = rom_str("ESP32S3-AVRISP");

    functions[0] = &s_avr.function;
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
    ESP_LOGI(TAG, "nyausb AVRISP GPIO ISP started (SCK=%d MOSI=%d MISO=%d RST=%d)",
             PIN_SCK, PIN_MOSI, PIN_MISO, PIN_RESET);

    (void)xTaskCreate(usb_task, "nyausb", 4096, NULL, 10, NULL);
}
