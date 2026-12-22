/*
 * nyausb ESP32-S3 Mass Storage smoke firmware.
 *
 * VID:PID 1209:0005. One Bulk-Only Transport MSC interface backed by a
 * 16-sector RAM disk (512 bytes per sector). Initial contents are a
 * deterministic byte pattern; writes update the RAM disk.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "nyausb/nyausb.h"
#include "nyausb_backend_esp32s3.h"

#define DISK_BLOCKS 16u
#define DISK_BLOCK_SIZE 512u

static const char *TAG = "msc_ramdisk";

static uint8_t s_disk[DISK_BLOCKS][DISK_BLOCK_SIZE];

static nyausb_msc_t s_msc;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static bool disk_ready(void *user)
{
    (void)user;
    return true;
}

static bool disk_read(void *user, uint32_t lba, uint16_t offset, void *buf,
                      uint16_t len)
{
    (void)user;
    if (buf == NULL || lba >= DISK_BLOCKS ||
        (uint32_t)offset + (uint32_t)len > DISK_BLOCK_SIZE) {
        return false;
    }
    memcpy(buf, &s_disk[lba][offset], len);
    return true;
}

static bool disk_write(void *user, uint32_t lba, uint16_t offset,
                       const void *buf, uint16_t len)
{
    (void)user;
    if (buf == NULL || lba >= DISK_BLOCKS ||
        (uint32_t)offset + (uint32_t)len > DISK_BLOCK_SIZE) {
        return false;
    }
    memcpy(&s_disk[lba][offset], buf, len);
    return true;
}

static void disk_flush(void *user)
{
    (void)user;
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
    nyausb_msc_config_t mc;
    nyausb_function_t *functions[1];
    nyausb_status_t status;
    uint32_t lba;
    uint32_t i;

    for (lba = 0u; lba < DISK_BLOCKS; lba++) {
        for (i = 0u; i < DISK_BLOCK_SIZE; i++) {
            s_disk[lba][i] = (uint8_t)((lba * 37u + i) & 0xFFu);
        }
    }

    memset(&mc, 0, sizeof(mc));
    mc.block_count = DISK_BLOCKS;
    mc.block_size = (uint16_t)DISK_BLOCK_SIZE;
    mc.vendor = rom_str("nyausb");
    mc.product = rom_str("RAMDisk 16x512");
    mc.revision = rom_str("1.0");
    mc.interface_string = rom_str("MSC");
    nyausb_msc_callbacks_t cb;

    memset(&cb, 0, sizeof(cb));
    cb.ready = disk_ready;
    cb.read = disk_read;
    cb.write = disk_write;
    cb.flush = disk_flush;
    nyausb_msc_init(&s_msc, NULL, &mc, &cb);

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x0005u;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.max_power = 50u;
    s_cfg.manufacturer = rom_str("nyausb");
    s_cfg.product = rom_str("nyausb MSC");
    s_cfg.serial = rom_str("ESP32S3-MSC");

    functions[0] = &s_msc.function;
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
    ESP_LOGI(TAG, "nyausb MSC RAM disk started");

    (void)xTaskCreate(usb_task, "nyausb", 4096, NULL, 10, NULL);
}
