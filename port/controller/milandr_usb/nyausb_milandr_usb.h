/* nyausb - Milandr MDR USB FS controller layer. */
#ifndef NYAUSB_MILANDR_USB_H
#define NYAUSB_MILANDR_USB_H
#include <stdint.h>
#include <stdbool.h>
#include "nyausb/nyausb.h"
#ifdef __cplusplus
extern "C" {
#endif
#define NYAUSB_MILANDR_USB_MAX_EPS 3u
#define NYAUSB_MILANDR_USB_MAX_PACKET 64u
#define NYAUSB_MILANDR_USB_EVENT_QUEUE_SIZE 32u
typedef struct nyausb_milandr_usb_port {
    void *ctx;
    nyausb_status_t (*hw_init)(void *ctx);
    void (*hw_deinit)(void *ctx);
    void (*hw_connect)(void *ctx, bool connected);
    void (*enter_critical)(void *ctx);
    void (*exit_critical)(void *ctx);
} nyausb_milandr_usb_port_t;
typedef struct nyausb_milandr_usb_ep_slot {
    nyausb_ep_spec_t spec;
    uint8_t used, enabled, stalled, busy, addr, dir_in, data1, zlp_stage;
    uint16_t xfer_len, actual;
    const uint8_t *in_buf;
    uint8_t *out_buf;
} nyausb_milandr_usb_ep_slot_t;
typedef struct nyausb_milandr_usb {
    nyausb_milandr_usb_port_t port;
    uint8_t initialized, connected, ep0_state, ep0_in_kind, ep0_out_kind;
    uint8_t ep0_out_max, ep0_data1, *ep0_out_buf;
    volatile uint8_t armed_mask, pending_mask, reset_pending, sof_pending;
    volatile uint16_t sof_frame;
    nyausb_milandr_usb_ep_slot_t eps[NYAUSB_MILANDR_USB_MAX_EPS];
    nyausb_event_t events[NYAUSB_MILANDR_USB_EVENT_QUEUE_SIZE];
    uint8_t event_head, event_tail, event_count;
    uint16_t event_overflow;
} nyausb_milandr_usb_t;
nyausb_backend_t nyausb_milandr_usb_backend(nyausb_milandr_usb_t *usb);
void nyausb_milandr_usb_isr(nyausb_milandr_usb_t *usb);
#ifdef __cplusplus
}
#endif
#endif
