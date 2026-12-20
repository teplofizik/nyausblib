/*
 * nyausb - portable USB device logic
 *
 * Non-control endpoints.
 */
#ifndef NYAUSB_ENDPOINT_H
#define NYAUSB_ENDPOINT_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/error.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Endpoint types. Values match bmAttributes[1:0] of an endpoint descriptor. */
#define NYAUSB_EP_TYPE_ISO 0x01u
#define NYAUSB_EP_TYPE_BULK 0x02u
#define NYAUSB_EP_TYPE_INTERRUPT 0x03u

/* Endpoint directions. */
#define NYAUSB_EP_DIR_OUT 0u
#define NYAUSB_EP_DIR_IN 0x80u

/* Endpoint address helpers (bEndpointAddress format). */
#define NYAUSB_EP_ADDR_NUM(addr) ((uint8_t)((addr) & 0x0Fu))
#define NYAUSB_EP_ADDR_IS_IN(addr) (((addr) & 0x80u) != 0u)
#define NYAUSB_EP_ADDR(dir, num) ((uint8_t)((dir) | ((num) & 0x0Fu)))

/* Transfer flags. */
#define NYAUSB_XFER_ZLP 0x00000001u

struct nyausb_ep;
typedef struct nyausb_ep nyausb_ep_t;

typedef struct nyausb_ep_spec {
    uint8_t type;       /* NYAUSB_EP_TYPE_* */
    uint8_t direction;  /* NYAUSB_EP_DIR_* */
    uint16_t max_packet;
    uint8_t interval;   /* 0 for bulk; 1..255 for interrupt/iso */
    /*
     * Optional bmAttributes override for isochronous endpoints (0 = use
     * type only). Bits 1:0 must still select isochronous; bits 5:4 carry the
     * synchronization type and bits 3:2 the usage type, e.g. 0x0D for
     * isochronous synchronous data.
     */
    uint8_t attributes;
} nyausb_ep_spec_t;

/*
 * Start one IN transfer. The buffer must stay valid until the function's
 * ep_complete callback. Only one transfer per endpoint may be in flight.
 */
nyausb_status_t nyausb_ep_write(nyausb_ep_t *ep, const void *data,
                                uint16_t len, uint32_t flags);

/*
 * Arm an OUT transfer. Until this is called the endpoint NAKs the host.
 * The buffer must stay valid until ep_complete.
 */
nyausb_status_t nyausb_ep_read(nyausb_ep_t *ep, void *buf,
                               uint16_t max_len, uint32_t flags);

/* Set/clear endpoint stall (function-initiated). */
nyausb_status_t nyausb_ep_set_stall(nyausb_ep_t *ep, bool stall);

/* bEndpointAddress assigned by the backend while describing the device. */
uint8_t nyausb_ep_address(const nyausb_ep_t *ep);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_ENDPOINT_H */
