/*
 * nyausb - portable USB MIDI 1.0 function (MIDI Streaming, bulk only).
 *
 * One Audio/MIDIStreaming interface with one embedded MIDI IN jack (host to
 * device, bulk OUT) and one embedded MIDI OUT jack (device to host, bulk IN).
 * Data consists of 4-byte USB-MIDI event packets, sent/received in bulk
 * packets of up to 64 bytes.
 */
#ifndef NYAUSB_MIDI_H
#define NYAUSB_MIDI_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/config.h"
#include "nyausb/device.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NYAUSB_MIDI_CLASS 0x01u        /* Audio */
#define NYAUSB_MIDI_SUBCLASS 0x03u     /* MIDI Streaming */
#define NYAUSB_MIDI_PROTOCOL 0x00u
#define NYAUSB_MIDI_PACKET_SIZE 64u
#define NYAUSB_MIDI_EVENT_SIZE 4u

typedef struct nyausb_midi_config {
    nyausb_rom_t interface_string; /* optional */
} nyausb_midi_config_t;

typedef struct nyausb_midi nyausb_midi_t;

typedef struct nyausb_midi_callbacks {
    void (*in_done)(nyausb_midi_t *midi, void *user, nyausb_status_t status,
                    uint16_t transferred);
    void (*out_ready)(nyausb_midi_t *midi, void *user, const uint8_t *data,
                      uint16_t len);
} nyausb_midi_callbacks_t;

struct nyausb_midi {
    nyausb_function_t function;
    void *user;
    nyausb_midi_config_t config;
    nyausb_midi_callbacks_t callbacks;
    uint8_t interface_string_index;
    uint8_t interface;
    uint8_t active;
    uint8_t in_busy;
    uint8_t out_busy;
    nyausb_ep_t *ep_in;
    nyausb_ep_t *ep_out;
    uint8_t in_buf[NYAUSB_MIDI_PACKET_SIZE];
    uint8_t out_buf[NYAUSB_MIDI_PACKET_SIZE];
};

void nyausb_midi_init(nyausb_midi_t *midi, void *user,
                      const nyausb_midi_config_t *config,
                      const nyausb_midi_callbacks_t *callbacks);

/*
 * Queue one bulk IN packet of USB-MIDI event packets. len must be a non-zero
 * multiple of 4, <= 64. Data is copied into an internal buffer.
 */
nyausb_status_t nyausb_midi_write(nyausb_midi_t *midi, const void *data,
                                  uint16_t len);

bool nyausb_midi_is_configured(const nyausb_midi_t *midi);
bool nyausb_midi_in_busy(const nyausb_midi_t *midi);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_MIDI_H */
