/*
 * nyausb ATmega32U4 (Arduino Pro Micro 16 MHz) USB-MIDI loopback firmware.
 *
 * VID:PID 1209:0006. One MIDIStreaming interface with embedded IN/OUT jacks;
 * 64-byte bulk endpoints carrying 4-byte USB-MIDI event packets. Every bulk
 * OUT packet is echoed back as a bulk IN packet.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <avr/io.h>
#include <avr/interrupt.h>
#include <avr/pgmspace.h>

#include "nyausb/nyausb.h"
#include "nyausb_backend_atmega32u4.h"

static const char s_manufacturer[] PROGMEM = "nyausb";
static const char s_product[] PROGMEM = "nyausb MIDI";
static const char s_serial[] PROGMEM = "ATmega32U4-MIDI";
static const char s_iface[] PROGMEM = "MIDI";

static nyausb_midi_t s_midi;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

static volatile uint8_t s_pending;
static uint8_t s_pending_buf[NYAUSB_MIDI_PACKET_SIZE];
static uint16_t s_pending_len;

static void error_loop(void)
{
    for (;;) {
    }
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

int main(void)
{
    nyausb_midi_config_t mc;
    nyausb_function_t *functions[1];
    nyausb_status_t status;

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x0006u;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.device_class = 0x00u;
    s_cfg.max_power = 50u;
    s_cfg.manufacturer = nyausb_rom_progmem(s_manufacturer,
                                            (uint16_t)(sizeof(s_manufacturer) - 1u));
    s_cfg.product = nyausb_rom_progmem(s_product,
                                       (uint16_t)(sizeof(s_product) - 1u));
    s_cfg.serial = nyausb_rom_progmem(s_serial,
                                      (uint16_t)(sizeof(s_serial) - 1u));

    memset(&mc, 0, sizeof(mc));
    mc.interface_string = nyausb_rom_progmem(s_iface,
                                             (uint16_t)(sizeof(s_iface) - 1u));
    nyausb_midi_callbacks_t cb;

    memset(&cb, 0, sizeof(cb));
    cb.in_done = cb_in_done;
    cb.out_ready = cb_out_ready;
    nyausb_midi_init(&s_midi, NULL, &mc, &cb);

    functions[0] = &s_midi.function;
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
        if (s_pending != 0u && !nyausb_midi_in_busy(&s_midi) &&
            nyausb_midi_is_configured(&s_midi)) {
            uint8_t data[NYAUSB_MIDI_PACKET_SIZE];
            uint16_t len = s_pending_len;
            memcpy(data, s_pending_buf, len);
            s_pending = 0u;
            (void)nyausb_midi_write(&s_midi, data, len);
        }
    }
}
