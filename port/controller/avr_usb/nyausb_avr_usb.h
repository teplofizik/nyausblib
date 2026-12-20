/*
 * nyausb - AVR8 USB device-controller backend (ATmega32U4 / AT90USB).
 *
 * Register-level device backend for the AVR USB controller. SoC glue
 * provides clock/PLL bring-up, connect/disconnect and critical sections
 * through nyausb_avr_usb_port_t and wires the USB_GEN/USB_COM vectors to
 * nyausb_avr_usb_isr_gen()/nyausb_avr_usb_isr_com().
 *
 * The controller is used in single-bank mode: EP0 is control 64 bytes,
 * endpoints 1..N are bulk/interrupt IN or OUT (one direction per number).
 * Endpoint FIFO data is moved in task context (poll_event); the ISR only
 * records general events and SETUP packets.
 */
#ifndef NYAUSB_AVR_USB_H
#define NYAUSB_AVR_USB_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/nyausb.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef NYAUSB_AVR_USB_MAX_EPS
#define NYAUSB_AVR_USB_MAX_EPS 6u /* endpoints 1..6 on ATmega32U4 */
#endif

#ifndef NYAUSB_AVR_USB_EVENT_QUEUE_SIZE
#define NYAUSB_AVR_USB_EVENT_QUEUE_SIZE 16u
#endif

typedef struct nyausb_avr_usb_port {
    void *ctx;

    /* Enable PLL/USB clock and controller, leaving it detached. */
    nyausb_status_t (*hw_init)(void *ctx);
    void (*hw_deinit)(void *ctx);
    /* Drive the D+ pull-up via UDCON.DETACH. */
    void (*hw_connect)(void *ctx, bool connected);

    /* Save/restore SREG and disable/enable global interrupts. */
    void (*enter_critical)(void *ctx);
    void (*exit_critical)(void *ctx);
} nyausb_avr_usb_port_t;

typedef struct nyausb_avr_usb_ep_slot {
    nyausb_ep_spec_t spec;
    uint8_t used;
    uint8_t enabled;
    uint8_t stalled;
    uint8_t zlp_stage;
    uint8_t addr;
    uint8_t busy;
    uint16_t xfer_len;
    uint16_t actual;
    uint8_t *out_buf;
} nyausb_avr_usb_ep_slot_t;

typedef struct nyausb_avr_usb {
    nyausb_avr_usb_port_t port;
    uint8_t initialized;
    uint8_t connected;
    uint8_t suspended;
    uint8_t ep0_max_packet;

    /* EP0 state (task context sets, ISR resets on bus reset). */
    uint8_t ep0_in_kind;       /* 0 none, 1 data IN, 2 status IN */
    uint8_t ep0_out_kind;      /* 0 none, 1 data OUT, 2 status OUT */
    uint8_t ep0_out_max;
    uint8_t *ep0_out_buf;

    nyausb_avr_usb_ep_slot_t eps[NYAUSB_AVR_USB_MAX_EPS];
    nyausb_event_t events[NYAUSB_AVR_USB_EVENT_QUEUE_SIZE];
    uint8_t event_head;
    uint8_t event_tail;
    uint8_t event_count;
    uint16_t event_overflow;
} nyausb_avr_usb_t;

nyausb_backend_t nyausb_avr_usb_backend(nyausb_avr_usb_t *avr);

/* Call from USB_GEN_vect and USB_COM_vect. */
void nyausb_avr_usb_isr_gen(nyausb_avr_usb_t *avr);
void nyausb_avr_usb_isr_com(nyausb_avr_usb_t *avr);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_AVR_USB_H */
