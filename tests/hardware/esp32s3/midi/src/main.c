/*
 * nyausb ESP32-S3 USB-MIDI loopback smoke firmware.
 *
 * VID:PID 1209:0006. One MIDIStreaming interface with embedded IN/OUT jacks;
 * 64-byte bulk endpoints carrying 4-byte USB-MIDI event packets. Every bulk
 * OUT packet is echoed back as a bulk IN packet.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "nyausb/nyausb.h"
#include "nyausb_backend_esp32s3.h"

static const char *TAG = "midi_echo";

static nyausb_midi_t s_midi;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

static volatile uint8_t s_pending;
static uint8_t s_pending_buf[NYAUSB_MIDI_PACKET_SIZE];
static uint16_t s_pending_len;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static void cb_in_done(nyausb_midi_t *midi, void *user, nyausb_status_t status,
                       uint16_t transferred)
{
    (void)midi;
    (void)user;
    (void)status;
    (void)transferred;
}

static void cb_out_ready(nyausb_midi_t *midi, void *user, const uint8_t *data,
                         uint16_t len)
{
    (void)midi;
    (void)user;
    if (data == NULL || len == 0u || len > (uint16_t)sizeof(s_pending_buf) ||
        (len % NYAUSB_MIDI_EVENT_SIZE) != 0u) {
        return;
    }
    memcpy(s_pending_buf, data, len);
    s_pending_len = len;
    s_pending = 1u;
}

static void usb_task(void *arg)
{
    (void)arg;
    for (;;) {
        nyausb_task(&s_dev);
        if (s_pending != 0u && !nyausb_midi_in_busy(&s_midi) &&
            nyausb_midi_is_configured(&s_midi)) {
            uint8_t data[NYAUSB_MIDI_PACKET_SIZE];
            uint16_t len = s_pending_len;
            memcpy(data, s_pending_buf, len);
            s_pending = 0u;
            (void)nyausb_midi_write(&s_midi, data, len);
        }
        vTaskDelay(1);
    }
}

void app_main(void)
{
    nyausb_midi_config_t mc;
    nyausb_function_t *functions[1];
    nyausb_status_t status;

    memset(&mc, 0, sizeof(mc));
    mc.interface_string = rom_str("MIDI");
    nyausb_midi_callbacks_t cb;

    memset(&cb, 0, sizeof(cb));
    cb.in_done = cb_in_done;
    cb.out_ready = cb_out_ready;
    nyausb_midi_init(&s_midi, NULL, &mc, &cb);

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x0006u;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.device_class = 0x00u;
    s_cfg.max_power = 50u;
    s_cfg.manufacturer = rom_str("nyausb");
    s_cfg.product = rom_str("nyausb MIDI");
    s_cfg.serial = rom_str("ESP32S3-MIDI");

    functions[0] = &s_midi.function;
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
    ESP_LOGI(TAG, "nyausb MIDI echo started");

    (void)xTaskCreate(usb_task, "nyausb", 4096, NULL, 10, NULL);
}
