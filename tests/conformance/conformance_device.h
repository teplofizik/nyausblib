/*
 * nyausb - backend conformance test device.
 *
 * A small vendor-class function used to verify that a backend (and the
 * hardware below it) behaves according to the contract. It does not depend on
 * HID/CDC/MSC logic and can be driven either by the virtual host on a PC or by
 * a real USB host (see docs/porting.md).
 *
 * Device layout:
 *   - one vendor-specific interface (class 0xFF);
 *   - bulk OUT (64 bytes) / bulk IN (64 bytes): loopback echo;
 *   - interrupt IN (8 bytes, interval 8): optional periodic notifications.
 *
 * Vendor requests (bmRequestType = 0xC1 for IN, 0x41 for OUT,
 * recipient = interface, wIndex = interface number):
 *
 *   0x01 PING         IN      returns 16-byte ASCII signature
 *   0x02 SET_PAYLOAD  OUT     stores up to 256 bytes, copies to GET_PAYLOAD
 *   0x03 GET_PAYLOAD  IN      returns the last accepted payload
 *   0x04 STALL        any     returns STALL immediately
 *   0x06 READ_PATTERN IN      wValue = N, returns N bytes of pattern(i)
 *   0x07 SET_MODE     no data sets mode bits (wValue)
 *   0x08 GET_INFO     IN      returns 16-byte status structure
 *   0x09 REJECT_DATA  OUT     receives data, then STALLs in control_data
 *
 * GET_INFO layout (little-endian):
 *   [0]     version (1)
 *   [1]     reserved (0)
 *   [2..3]  mode
 *   [4..5]  last payload length
 *   [6..7]  echo ring byte count
 *   [8..11] accepted SET_PAYLOAD count
 *   [12..15] successful bulk OUT count
 */
#ifndef NYAUSB_CONFORMANCE_DEVICE_H
#define NYAUSB_CONFORMANCE_DEVICE_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/nyausb.h"

#define NYAUSB_CONFORMANCE_VERSION 1u

#define NYAUSB_CONFORMANCE_RX_BUFFER_SIZE 512u
#define NYAUSB_CONFORMANCE_CTRL_BUFFER_SIZE 256u
#define NYAUSB_CONFORMANCE_BULK_PACKET_SIZE 64u
#define NYAUSB_CONFORMANCE_INT_PACKET_SIZE 8u
#define NYAUSB_CONFORMANCE_INT_INTERVAL 8u

#define NYAUSB_CONFORMANCE_REQ_PING 0x01u
#define NYAUSB_CONFORMANCE_REQ_SET_PAYLOAD 0x02u
#define NYAUSB_CONFORMANCE_REQ_GET_PAYLOAD 0x03u
#define NYAUSB_CONFORMANCE_REQ_STALL 0x04u
#define NYAUSB_CONFORMANCE_REQ_READ_PATTERN 0x06u
#define NYAUSB_CONFORMANCE_REQ_SET_MODE 0x07u
#define NYAUSB_CONFORMANCE_REQ_GET_INFO 0x08u
#define NYAUSB_CONFORMANCE_REQ_REJECT_DATA 0x09u
#define NYAUSB_CONFORMANCE_REQ_BOOTLOADER 0x0Au /* optional hook, no data */

#define NYAUSB_CONFORMANCE_MODE_DISCARD_RX 0x0001u
#define NYAUSB_CONFORMANCE_MODE_PERIODIC_INT 0x0002u
#define NYAUSB_CONFORMANCE_MODE_MASK                                          \
    (NYAUSB_CONFORMANCE_MODE_DISCARD_RX | NYAUSB_CONFORMANCE_MODE_PERIODIC_INT)

#define NYAUSB_CONFORMANCE_SIGNATURE "NYAUSB-CONF-0001"
#define NYAUSB_CONFORMANCE_SIGNATURE_SIZE 16u

/* Pattern byte used by READ_PATTERN and by hosts/tests. */
static inline uint8_t nyausb_conformance_pattern(uint16_t index)
{
    return (uint8_t)(((uint32_t)index * 13u + 0x5Au) & 0xFFu);
}

typedef void (*nyausb_conformance_hook_fn)(void *user);

typedef struct nyausb_conformance {
    /* Function instance passed to nyausb_init(): &conf->function. */
    nyausb_function_t function;

    /*
     * Optional hardware-test hook: called on vendor request 0x0A with no
     * data stage (used by firmware to enter a bootloader). NULL = STALL.
     */
    nyausb_conformance_hook_fn bootloader_hook;
    void *bootloader_user;

    /* internal */
    uint8_t interface;
    uint8_t active;
    uint16_t mode;
    nyausb_ep_t *ep_out;
    nyausb_ep_t *ep_in;
    nyausb_ep_t *ep_int;
    uint8_t out_busy;
    uint8_t in_busy;
    uint8_t int_busy;

    uint8_t rx_buf[NYAUSB_CONFORMANCE_RX_BUFFER_SIZE];
    uint16_t rx_head;
    uint16_t rx_tail;
    uint16_t rx_count;

    uint8_t out_stage[NYAUSB_CONFORMANCE_BULK_PACKET_SIZE];
    uint8_t in_stage[NYAUSB_CONFORMANCE_BULK_PACKET_SIZE];

    uint8_t ctrl_rx[NYAUSB_CONFORMANCE_CTRL_BUFFER_SIZE];
    uint8_t ctrl_data[NYAUSB_CONFORMANCE_CTRL_BUFFER_SIZE];
    uint16_t ctrl_len;
    uint32_t ctrl_accept_count;
    uint32_t out_count;

    uint8_t int_buf[NYAUSB_CONFORMANCE_INT_PACKET_SIZE];
    uint16_t int_counter;

    uint8_t info_buf[16];
} nyausb_conformance_t;

void nyausb_conformance_init(nyausb_conformance_t *conf);

#endif /* NYAUSB_CONFORMANCE_DEVICE_H */
