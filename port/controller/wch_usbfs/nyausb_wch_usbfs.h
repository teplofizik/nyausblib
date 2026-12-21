/*
 * nyausb - WCH USBFS device-controller backend (CH32V307 / CH32V20x style).
 *
 * The WCH USBFS peripheral has 8 endpoint registers (EP0..EP7), endpoint
 * buffers in system SRAM addressed through UEPn_DMA, and per-endpoint
 * TX/RX control registers (handshake response + data toggle).
 *
 * EP0 is control 64 bytes. Endpoints 1..7 are bulk/interrupt IN or OUT
 * (one direction per endpoint number). Interrupts only record events;
 * buffer copies and control data stages run in task context via poll_event().
 */
#ifndef NYAUSB_WCH_USBFS_H
#define NYAUSB_WCH_USBFS_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/nyausb.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NYAUSB_WCH_USBFS_MAX_EPS 7u
#define NYAUSB_WCH_USBFS_MAX_PACKET 64u
#define NYAUSB_WCH_USBFS_EVENT_QUEUE_SIZE 32u

typedef struct nyausb_wch_usbfs_port {
    void *ctx;

    uintptr_t base; /* USBFS register block base (0x50000000) */

    nyausb_status_t (*hw_init)(void *ctx);
    void (*hw_deinit)(void *ctx);

    /* Save/restore interrupt enable and disable/enable interrupts. */
    void (*enter_critical)(void *ctx);
    void (*exit_critical)(void *ctx);
} nyausb_wch_usbfs_port_t;

typedef struct nyausb_wch_usbfs_ep_slot {
    nyausb_ep_spec_t spec;
    uint8_t used;
    uint8_t enabled;
    uint8_t stalled;
    uint8_t zlp_stage;
    uint8_t addr;
    uint8_t busy;
    uint8_t tx_tog;
    uint8_t rx_tog;
    volatile uint8_t ctr_rx;
    volatile uint8_t ctr_tx;
    volatile uint16_t rx_len;
    uint16_t xfer_len;
    uint16_t actual;
    uint8_t *out_buf;
    /* Whole-transfer IN state (multi-packet transfers). */
    const uint8_t *in_buf;
    uint16_t in_len;
    uint16_t in_off;
    uint16_t in_chunk;
} nyausb_wch_usbfs_ep_slot_t;

typedef struct nyausb_wch_usbfs {
    nyausb_wch_usbfs_port_t port;
    uint8_t initialized;
    uint8_t connected;
    uint8_t suspended;
    uint8_t ep0_max_packet;

    /* EP0 state: kinds are 0 none, 1 data, 2 status. */
    uint8_t ep0_in_kind;
    uint8_t ep0_out_kind;
    uint8_t ep0_out_max;
    uint8_t *ep0_out_buf;
    uint8_t ep0_tx_tog;
    uint8_t ep0_rx_tog;
    volatile uint8_t ep0_tx_pending;
    volatile uint8_t ep0_out_pending;
    volatile uint16_t ep0_rx_len;

    uint8_t ep0_buf[NYAUSB_WCH_USBFS_MAX_PACKET] __attribute__((aligned(4)));
    uint8_t ep_buf[NYAUSB_WCH_USBFS_MAX_EPS][NYAUSB_WCH_USBFS_MAX_PACKET]
        __attribute__((aligned(4)));

    nyausb_wch_usbfs_ep_slot_t eps[NYAUSB_WCH_USBFS_MAX_EPS];
    nyausb_event_t events[NYAUSB_WCH_USBFS_EVENT_QUEUE_SIZE];
    uint8_t event_head;
    uint8_t event_tail;
    uint8_t event_count;
    uint16_t event_overflow;
} nyausb_wch_usbfs_t;

nyausb_backend_t nyausb_wch_usbfs_backend(nyausb_wch_usbfs_t *usb);

/* Called from USBFS_IRQHandler. */
void nyausb_wch_usbfs_isr(nyausb_wch_usbfs_t *usb);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_WCH_USBFS_H */
