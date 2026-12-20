/*
 * nyausb - portable USB device logic
 *
 * ROM source: a portable way to read constant bytes.
 *
 * On AVR constant data usually lives in flash and cannot be read through a
 * normal pointer. The core never dereferences const data directly; it calls
 * nyausb_rom_t::read, which may be backed by linear memory, PROGMEM or any
 * other storage.
 */
#ifndef NYAUSB_ROM_H
#define NYAUSB_ROM_H

#include <stdint.h>

typedef struct nyausb_rom {
    const void *ctx;
    uint16_t size;
    /* Reads up to len bytes at offset into dst; returns bytes actually read. */
    uint16_t (*read)(const void *ctx, uint16_t offset, void *dst, uint16_t len);
} nyausb_rom_t;

/* Wraps linearly addressable memory (RAM or memory-mapped flash). */
nyausb_rom_t nyausb_rom_ram(const void *data, uint16_t size);

#if defined(__AVR__)
/*
 * Wraps AVR flash memory (PROGMEM). Reads through pgm_read_byte(), so the
 * data pointer must point into the flash address space.
 */
nyausb_rom_t nyausb_rom_progmem(const void *data, uint16_t size);
#endif

/* An empty source (size == 0, read == NULL). */
nyausb_rom_t nyausb_rom_empty(void);

/* Reads from a source; returns bytes read (clamped to source size). */
uint16_t nyausb_rom_read(const nyausb_rom_t *rom, uint16_t offset,
                         void *dst, uint16_t len);

#endif /* NYAUSB_ROM_H */
