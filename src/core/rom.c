/*
 * nyausb - ROM sources.
 */
#include <string.h>

#include "nyausb/rom.h"

static uint16_t rom_ram_read(const void *ctx, uint16_t offset,
                             void *dst, uint16_t len)
{
    const uint8_t *src = (const uint8_t *)ctx;
    uint16_t n;

    if (src == NULL || dst == NULL || len == 0u) {
        return 0u;
    }
    memcpy(dst, src + offset, len);
    n = len;
    return n;
}

nyausb_rom_t nyausb_rom_ram(const void *data, uint16_t size)
{
    nyausb_rom_t rom;

    rom.ctx = data;
    rom.size = size;
    rom.read = (data != NULL && size > 0u) ? rom_ram_read : NULL;
    return rom;
}

nyausb_rom_t nyausb_rom_empty(void)
{
    nyausb_rom_t rom;

    rom.ctx = NULL;
    rom.size = 0u;
    rom.read = NULL;
    return rom;
}

uint16_t nyausb_rom_read(const nyausb_rom_t *rom, uint16_t offset,
                         void *dst, uint16_t len)
{
    uint16_t avail;
    uint16_t got;

    if (rom == NULL || dst == NULL || len == 0u || rom->read == NULL) {
        return 0u;
    }
    if (offset >= rom->size) {
        return 0u;
    }
    avail = (uint16_t)(rom->size - offset);
    if (len > avail) {
        len = avail;
    }
    got = rom->read(rom->ctx, offset, dst, len);
    if (got > len) {
        got = len;
    }
    return got;
}
