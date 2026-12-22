/*
 * nyausb ATmega32U4 (Arduino Pro Micro 16 MHz) Mass Storage firmware.
 *
 * VID:PID 1209:0005. One Bulk-Only Transport MSC interface. The 16x512
 * logical RAM disk uses a deterministic byte pattern for untouched sectors
 * and a single 512-byte RAM cache for the most recently written sector
 * (ATmega32U4 has only 2.5 KiB SRAM).
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <avr/io.h>
#include <avr/interrupt.h>
#include <avr/pgmspace.h>

#include "nyausb/nyausb.h"
#include "nyausb_backend_atmega32u4.h"

#define DISK_BLOCKS 16u
#define DISK_BLOCK_SIZE 512u

static const char s_manufacturer[] PROGMEM = "nyausb";
static const char s_product[] PROGMEM = "nyausb MSC";
static const char s_serial[] PROGMEM = "ATmega32U4-MSC";
static const char s_vendor[] PROGMEM = "nyausb";
static const char s_inquiry_product[] PROGMEM = "RAMDisk 16x512";
static const char s_revision[] PROGMEM = "1.0";
static const char s_iface[] PROGMEM = "MSC";

static uint8_t s_cache[DISK_BLOCK_SIZE];
static uint8_t s_cache_lba;
static uint8_t s_cache_valid;

static nyausb_msc_t s_msc;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

static void error_loop(void)
{
    for (;;) {
    }
}

static bool disk_ready(void *user)
{
    (void)user;
    return true;
}

static bool disk_read(void *user, uint32_t lba, uint16_t offset, void *buf,
                      uint16_t len)
{
    uint8_t *out = (uint8_t *)buf;
    uint16_t i;

    (void)user;
    if (buf == NULL || lba >= DISK_BLOCKS ||
        (uint32_t)offset + (uint32_t)len > DISK_BLOCK_SIZE) {
        return false;
    }
    if (s_cache_valid != 0u && s_cache_lba == (uint8_t)lba) {
        memcpy(out, &s_cache[offset], len);
        return true;
    }
    for (i = 0u; i < len; i++) {
        out[i] = (uint8_t)((lba * 37u + (uint32_t)offset + (uint32_t)i) &
                           0xFFu);
    }
    return true;
}

static bool disk_write(void *user, uint32_t lba, uint16_t offset,
                       const void *buf, uint16_t len)
{
    uint16_t i;

    (void)user;
    if (buf == NULL || lba >= DISK_BLOCKS ||
        (uint32_t)offset + (uint32_t)len > DISK_BLOCK_SIZE) {
        return false;
    }
    if (s_cache_valid == 0u || s_cache_lba != (uint8_t)lba) {
        for (i = 0u; i < DISK_BLOCK_SIZE; i++) {
            s_cache[i] = (uint8_t)((lba * 37u + (uint32_t)i) & 0xFFu);
        }
        s_cache_lba = (uint8_t)lba;
        s_cache_valid = 1u;
    }
    memcpy(&s_cache[offset], buf, len);
    return true;
}

static void disk_flush(void *user)
{
    (void)user;
}

int main(void)
{
    nyausb_msc_config_t mc;
    nyausb_function_t *functions[1];
    nyausb_status_t status;

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x0005u;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.max_power = 50u;
    s_cfg.manufacturer = nyausb_rom_progmem(s_manufacturer,
                                            (uint16_t)(sizeof(s_manufacturer) - 1u));
    s_cfg.product = nyausb_rom_progmem(s_product,
                                       (uint16_t)(sizeof(s_product) - 1u));
    s_cfg.serial = nyausb_rom_progmem(s_serial,
                                      (uint16_t)(sizeof(s_serial) - 1u));

    memset(&mc, 0, sizeof(mc));
    mc.block_count = DISK_BLOCKS;
    mc.block_size = (uint16_t)DISK_BLOCK_SIZE;
    mc.vendor = nyausb_rom_progmem(s_vendor, (uint16_t)(sizeof(s_vendor) - 1u));
    mc.product = nyausb_rom_progmem(s_inquiry_product,
                                    (uint16_t)(sizeof(s_inquiry_product) - 1u));
    mc.revision = nyausb_rom_progmem(s_revision,
                                     (uint16_t)(sizeof(s_revision) - 1u));
    mc.interface_string = nyausb_rom_progmem(s_iface,
                                             (uint16_t)(sizeof(s_iface) - 1u));
    nyausb_msc_callbacks_t cb;

    memset(&cb, 0, sizeof(cb));
    cb.ready = disk_ready;
    cb.read = disk_read;
    cb.write = disk_write;
    cb.flush = disk_flush;
    nyausb_msc_init(&s_msc, NULL, &mc, &cb);

    functions[0] = &s_msc.function;
    s_backend = nyausb_backend_atmega32u4();
    status = nyausb_init(&s_dev, &s_backend, &s_cfg, functions, 1u);
    if (status != NYAUSB_OK) {
        error_loop();
    }
    sei();
    status = nyausb_set_connected(&s_dev, true);
    if (status != NYAUSB_OK) {
        error_loop();
    }

    for (;;) {
        nyausb_task(&s_dev);
    }
}
