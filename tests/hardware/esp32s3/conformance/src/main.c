/*
 * nyausb ESP32-S3 backend conformance firmware.
 *
 * Builds a vendor-class conformance device (tests/conformance) on top of the
 * ESP32-S3 DWC2 backend. Run tools/host/conformance_usb.py on a PC against
 * VID:PID 1209:0002 (the vendor interface needs WinUSB/libusb driver).
 */
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "nyausb/nyausb.h"
#include "conformance_device.h"
#include "nyausb_backend_esp32s3.h"

static const char *TAG = "conformance";

static nyausb_conformance_t s_conf;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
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
    nyausb_function_t *functions[1];
    nyausb_status_t status;

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x0002u;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.max_power = 50u;
    s_cfg.manufacturer = rom_str("nyausb");
    s_cfg.product = rom_str("nyausb conformance");
    s_cfg.serial = rom_str("ESP32S3-CONF");

    nyausb_conformance_init(&s_conf);
    functions[0] = &s_conf.function;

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
    ESP_LOGI(TAG, "nyausb conformance device started");

    (void)xTaskCreate(usb_task, "nyausb", 4096, NULL, 10, NULL);
}
