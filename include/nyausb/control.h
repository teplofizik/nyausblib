/*
 * nyausb - portable USB device logic
 *
 * USB control transfer definitions and the API available to functions while
 * handling class/vendor requests.
 */
#ifndef NYAUSB_CONTROL_H
#define NYAUSB_CONTROL_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/error.h"
#include "nyausb/rom.h"

#ifdef __cplusplus
extern "C" {
#endif

/* bmRequestType fields (USB 2.0, 9.3). */
#define NYAUSB_REQ_DIR_MASK 0x80u
#define NYAUSB_REQ_DIR_OUT 0x00u
#define NYAUSB_REQ_DIR_IN 0x80u

#define NYAUSB_REQ_TYPE_MASK 0x60u
#define NYAUSB_REQ_TYPE_STANDARD 0x00u
#define NYAUSB_REQ_TYPE_CLASS 0x20u
#define NYAUSB_REQ_TYPE_VENDOR 0x40u

#define NYAUSB_REQ_RECIP_MASK 0x1Fu
#define NYAUSB_REQ_RECIP_DEVICE 0x00u
#define NYAUSB_REQ_RECIP_INTERFACE 0x01u
#define NYAUSB_REQ_RECIP_ENDPOINT 0x02u
#define NYAUSB_REQ_RECIP_OTHER 0x03u

/* Standard requests. */
#define NYAUSB_REQ_GET_STATUS 0x00u
#define NYAUSB_REQ_CLEAR_FEATURE 0x01u
#define NYAUSB_REQ_SET_FEATURE 0x03u
#define NYAUSB_REQ_SET_ADDRESS 0x05u
#define NYAUSB_REQ_GET_DESCRIPTOR 0x06u
#define NYAUSB_REQ_SET_DESCRIPTOR 0x07u
#define NYAUSB_REQ_GET_CONFIGURATION 0x08u
#define NYAUSB_REQ_SET_CONFIGURATION 0x09u
#define NYAUSB_REQ_GET_INTERFACE 0x0Au
#define NYAUSB_REQ_SET_INTERFACE 0x0Bu
#define NYAUSB_REQ_SYNCH_FRAME 0x0Cu

/* Standard descriptor types. */
#define NYAUSB_DESC_DEVICE 0x01u
#define NYAUSB_DESC_CONFIGURATION 0x02u
#define NYAUSB_DESC_STRING 0x03u
#define NYAUSB_DESC_INTERFACE 0x04u
#define NYAUSB_DESC_ENDPOINT 0x05u
#define NYAUSB_DESC_DEVICE_QUALIFIER 0x06u
#define NYAUSB_DESC_OTHER_SPEED_CONFIG 0x07u
#define NYAUSB_DESC_BOS 0x0Fu

/* Standard feature selectors. */
#define NYAUSB_FEATURE_ENDPOINT_HALT 0x00u
#define NYAUSB_FEATURE_DEVICE_REMOTE_WAKEUP 0x01u
#define NYAUSB_FEATURE_TEST_MODE 0x02u

/* Language ID supported in the MVP. */
#define NYAUSB_LANGID_EN_US 0x0409u

struct nyausb_function;

typedef struct nyausb_setup {
    uint8_t bmRequestType;
    uint8_t bRequest;
    uint16_t wValue;
    uint16_t wIndex;
    uint16_t wLength;
} nyausb_setup_t;

/*
 * Control transfer context passed to function->ops->control and
 * function->ops->control_data.
 *
 * Only setup is public. The fields after the "internal" comment are owned by
 * the core and must not be accessed by functions directly.
 */
typedef struct nyausb_control {
    nyausb_setup_t setup;

    /* internal */
    struct nyausb_function *function;
    uint8_t action;
    nyausb_rom_t source;
    uint16_t source_len;
    uint8_t *out_buf;
    uint16_t out_capacity;
} nyausb_control_t;

/* Internal action codes (stored in nyausb_control_t::action). */
enum {
    NYAUSB_CTL_ACTION_NONE = 0,
    NYAUSB_CTL_ACTION_REPLY = 1,
    NYAUSB_CTL_ACTION_RECEIVE = 2
};

static inline bool nyausb_ctl_is_in(const nyausb_control_t *ctl)
{
    return (ctl->setup.bmRequestType & NYAUSB_REQ_DIR_MASK) != 0u;
}

/*
 * Reply to a control IN request with data from a ROM source. The source must
 * remain valid until the transfer completes (normally ROM, or a static/RAM
 * buffer updated only after completion). len is clamped to wLength by the core.
 */
nyausb_status_t nyausb_ctl_reply_rom(nyausb_control_t *ctl,
                                     const nyausb_rom_t *source, uint16_t len);

/* Convenience wrapper for linearly addressable data (RAM or mapped flash). */
nyausb_status_t nyausb_ctl_reply_ram(nyausb_control_t *ctl,
                                     const void *data, uint16_t len);

/*
 * Accept a control OUT data stage into buf. capacity must be >= wLength: the
 * MVP buffers the whole data stage. The buffer must remain valid until
 * control_data is called.
 */
nyausb_status_t nyausb_ctl_receive(nyausb_control_t *ctl,
                                   void *buf, uint16_t capacity);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_CONTROL_H */
