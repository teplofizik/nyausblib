/*
 * Virtual USB controller backend for host tests.
 */
#ifndef MOCK_BACKEND_H
#define MOCK_BACKEND_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/nyausb.h"

#define MOCK_EVENT_QUEUE_CAP 32u
#define MOCK_EP_SLOTS 32u

enum {
    MOCK_EP0_IDLE = 0,
    MOCK_EP0_TX_PACKET = 1,
    MOCK_EP0_RX_PACKET = 2,
    MOCK_EP0_STATUS_IN = 3,
    MOCK_EP0_STATUS_OUT = 4,
    MOCK_EP0_STALLED = 5
};

typedef struct mock_ep_state {
    uint8_t reserved;
    uint8_t enabled;
    uint8_t stalled;
    uint8_t busy;
    nyausb_ep_spec_t spec;
    void *buf;
    uint16_t len;
    uint32_t flags;
} mock_ep_state_t;

typedef struct mock_backend {
    nyausb_backend_t backend;

    /* Configurable before nyausb_init(). */
    uint32_t caps;
    uint8_t ep0_max_packet;
    uint8_t max_in;
    uint8_t max_out;

    /* Bus/controller state. */
    uint8_t connected;
    uint8_t address;

    nyausb_event_t events[MOCK_EVENT_QUEUE_CAP];
    uint8_t event_head;
    uint8_t event_tail;
    uint8_t event_count;
    uint32_t event_overflow;

    mock_ep_state_t eps[MOCK_EP_SLOTS];

    /* What the core has asked EP0 to do next. */
    uint8_t ep0_mode;
    uint8_t ep0_tx_buf[NYAUSB_EP0_PACKET_MAX];
    uint8_t ep0_tx_len;
    uint8_t *ep0_rx_buf;
    uint8_t ep0_rx_max;

    /* Counters for assertions. */
    uint32_t ep0_stall_count;
    uint32_t set_address_count;
    uint32_t init_count;
    uint32_t deinit_count;
} mock_backend_t;

/* Initializes the mock and returns backend pointer (&mock->backend). */
nyausb_backend_t *mock_backend_init(mock_backend_t *mock);

/* Event queue helpers used by the virtual host. */
bool mock_event_push(mock_backend_t *mock, const nyausb_event_t *event);
void mock_events_clear(mock_backend_t *mock);

/* Returns endpoint slot for a bEndpointAddress, or NULL. */
mock_ep_state_t *mock_ep(mock_backend_t *mock, uint8_t addr);

/* Host-side completion of a pending non-control transfer. */
bool mock_ep_complete(mock_backend_t *mock, uint8_t addr, uint8_t status,
                      uint16_t transferred);

#endif /* MOCK_BACKEND_H */
