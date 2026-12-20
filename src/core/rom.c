/*
 * nyausb - ROM sources.
 */
#include <string.h>

#include "nyausb/rom.h"

#if defined(__AVR__)
#include <avr/pgmspace.h>
#endif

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

#if defined(__AVR__)
static uint16_t rom_progmem_read(const void *ctx, uint16_t offset,
                                 void *dst, uint16_t len)
{
    const uint8_t *src = (const uint8_t *)ctx;
    uint8_t *out = (uint8_t *)dst;
    uint16_t i;

    if (src == NULL || dst == NULL || len == 0u) {
        return 0u;
    }
    for (i = 0u; i < len; i++) {
        out[i] = pgm_read_byte(src + offset + i);
    }
    return len;
}

nyausb_rom_t nyausb_rom_progmem(const void *data, uint16_t size)
{
    nyausb_rom_t rom;

    rom.ctx = data;
    rom.size = size;
    rom.read = (data != NULL && size > 0u) ? rom_progmem_read : NULL;
    return rom;
}
#endif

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
