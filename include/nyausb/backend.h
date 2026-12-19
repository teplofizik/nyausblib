/*
 * nyausb - portable USB device logic
 *
 * Controller backend contract.
 *
 * A backend drives one USB device controller. It provides packet-level EP0
 * primitives, whole-transfer primitives for non-control endpoints, endpoint
 * reservation/enabling and a pull-based event queue. It must not parse USB
 * requests or know anything about device classes.
 */
#ifndef NYAUSB_BACKEND_H
#define NYAUSB_BACKEND_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/error.h"
#include "nyausb/endpoint.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Capabilities reported by a backend. */
#define NYAUSB_BACKEND_CAP_FULL_SPEED 0x00000001u
#define NYAUSB_BACKEND_CAP_ISO 0x00000002u
#define NYAUSB_BACKEND_CAP_REMOTE_WAKEUP 0x00000004u

typedef struct nyausb_backend_info {
    uint32_t caps;
    uint8_t ep0_max_packet; /* 8, 16, 32 or 64 for full speed */
} nyausb_backend_info_t;

/* Events delivered by a backend to the core. */
enum {
    NYAUSB_EVENT_RESET = 1,
    NYAUSB_EVENT_SETUP = 2,
    NYAUSB_EVENT_EP0_TX_DONE = 3,
    NYAUSB_EVENT_EP0_RX_DONE = 4,
    NYAUSB_EVENT_EP0_STATUS_DONE = 5,
    NYAUSB_EVENT_EP_COMPLETE = 6,
    NYAUSB_EVENT_SOF = 7,
    NYAUSB_EVENT_SUSPEND = 8,
    NYAUSB_EVENT_RESUME = 9
};

typedef struct nyausb_event {
    uint8_t type;
    union {
        struct {
            uint8_t setup[8];
        } setup;
        struct {
            uint16_t len;
        } ep0_rx;
        struct {
            uint8_t addr;
            uint8_t status; /* NYAUSB_XFER_* */
            uint16_t transferred;
        } ep_complete;
        struct {
            uint16_t frame;
        } sof;
    } u;
} nyausb_event_t;

typedef struct nyausb_backend_ops {
    nyausb_status_t (*init)(void *ctx);
    void (*deinit)(void *ctx);

    nyausb_status_t (*info)(const void *ctx, nyausb_backend_info_t *info);
    nyausb_status_t (*set_connected)(void *ctx, bool connected);

    /*
     * Pull one pending event. Returns false when there are no events.
     * Events must not be lost; ISR must only record them for this call.
     */
    bool (*poll_event)(void *ctx, nyausb_event_t *event);

    /*
     * Reserve a physical endpoint address for a descriptor being built.
     * Must not require the endpoint to be enabled yet. Returns the assigned
     * bEndpointAddress in *addr.
     */
    nyausb_status_t (*ep_reserve)(void *ctx, const nyausb_ep_spec_t *spec,
                                  uint8_t *addr);
    void (*ep_release)(void *ctx, uint8_t addr);

    nyausb_status_t (*ep_enable)(void *ctx, uint8_t addr);
    void (*ep_disable)(void *ctx, uint8_t addr);
    nyausb_status_t (*ep_set_stall)(void *ctx, uint8_t addr, bool stall);

    /*
     * Start one whole transfer (possibly multi-packet, including ZLP when
     * NYAUSB_XFER_ZLP is set). Buffer stays valid until completion.
     * Completion is reported by NYAUSB_EVENT_EP_COMPLETE.
     */
    nyausb_status_t (*ep_start_xfer)(void *ctx, uint8_t addr, void *buf,
                                     uint16_t len, uint32_t flags);

    /* EP0 data stage: send/receive one packet. */
    nyausb_status_t (*ep0_send_packet)(void *ctx, const void *data, uint8_t len);
    nyausb_status_t (*ep0_recv_packet)(void *ctx, void *buf, uint8_t max_len);
    nyausb_status_t (*ep0_status_in)(void *ctx);
    nyausb_status_t (*ep0_status_out)(void *ctx);
    void (*ep0_stall)(void *ctx);

    /* Apply the address after the status stage of SET_ADDRESS. */
    void (*set_address)(void *ctx, uint8_t addr);

    /*
     * Optional. Called before the status stage of SET_ADDRESS. Controllers
     * such as DWC2 must latch the new address before the status packet is
     * sent so that the next control transfer can arrive at the new address
     * immediately. May be NULL; set_address() is still called afterwards.
     */
    void (*set_address_prepare)(void *ctx, uint8_t addr);
} nyausb_backend_ops_t;

typedef struct nyausb_backend {
    const nyausb_backend_ops_t *ops;
    void *ctx;
} nyausb_backend_t;

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_BACKEND_H */
