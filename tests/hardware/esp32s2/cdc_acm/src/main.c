/*
 * nyausb ESP32-S2 CDC-ACM echo firmware.
 *
 * VID:PID 1209:0001. Any data received on the CDC bulk OUT endpoint is
 * echoed back through bulk IN. Windows binds usbser.sys automatically.
 */
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "nyausb/nyausb.h"
#include "nyausb_backend_esp32s2.h"

static const char *TAG = "cdc_echo";

static nyausb_cdc_acm_t s_cdc;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static void usb_task(void *arg)
{
    uint8_t buf[64];

    (void)arg;
    for (;;) {
        uint16_t n;
        uint16_t off = 0u;

        nyausb_task(&s_dev);
        n = nyausb_cdc_acm_read(&s_cdc, buf, (uint16_t)sizeof(buf));
        while (off < n) {
            uint16_t accepted = nyausb_cdc_acm_write(
                &s_cdc, buf + off, (uint16_t)(n - off));
            if (accepted == 0u) {
                break;
            }
            off = (uint16_t)(off + accepted);
        }
        vTaskDelay(1);
    }
}

void app_main(void)
{
    nyausb_function_t *functions[1];
    nyausb_cdc_acm_config_t cc;
    nyausb_status_t status;

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x0001u;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.device_class = 0x02u; /* CDC */
    s_cfg.max_power = 50u;
    s_cfg.manufacturer = rom_str("nyausb");
    s_cfg.product = rom_str("nyausb CDC ACM");
    s_cfg.serial = rom_str("ESP32S2-CDC");

    memset(&cc, 0, sizeof(cc));
    cc.interface_string = rom_str("CDC Port");
    nyausb_cdc_acm_init(&s_cdc, NULL, &cc, NULL);
    functions[0] = &s_cdc.function;

    s_backend = nyausb_backend_esp32s2();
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
    ESP_LOGI(TAG, "nyausb CDC ACM echo started");

    (void)xTaskCreate(usb_task, "nyausb", 4096, NULL, 10, NULL);
}
