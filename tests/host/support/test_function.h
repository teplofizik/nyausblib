/*
 * Configurable vendor-class test function used by host tests.
 *
 * Request codes (vendor, interface recipient unless noted):
 *   0x01 IN  - reply with ctx->ram_reply[0..ram_reply_len)
 *   0x02 OUT - receive into ctx->control_rx; reject in control_data if
 *              ctx->stall_control_data
 *   0x03     - stall
 *   0x04     - accept no-data request
 *   0x05 IN  - zero-length data stage (ZLP data packet if wLength > 0)
 * Standard GET_DESCRIPTOR (interface recipient or class-specific device
 * recipient) replies with ctx->class_desc.
 */
#ifndef TEST_FUNCTION_H
#define TEST_FUNCTION_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/nyausb.h"

typedef struct test_function_ctx {
    /* Configuration. */
    uint8_t interface_count; /* 1 or 2 */
    uint8_t with_alt;        /* add alt setting 1 (no endpoints) for last iface */
    uint8_t use_iad;
    uint8_t iad_class;
    uint8_t iad_subclass;
    uint8_t iad_protocol;
    uint8_t class0;
    uint8_t subclass0;
    uint8_t protocol0;
    uint8_t class1;
    uint8_t subclass1;
    uint8_t protocol1;
    nyausb_rom_t iface_string;
    uint8_t iface_string_index;

    /* Endpoint handles assigned during describe(). */
    nyausb_ep_t *ep_in;
    nyausb_ep_t *ep_out;

    /* Control behavior and captures. */
    uint8_t ram_reply[128];
    uint16_t ram_reply_len;
    const uint8_t *class_desc;
    uint16_t class_desc_len;
    uint8_t control_rx[128];
    uint16_t control_rx_len;
    uint32_t control_rx_count;
    uint8_t stall_control_data;
    uint8_t fail_configured;

    /* Callback state. */
    uint32_t configured_calls;
    uint32_t deconfigured_calls;
    uint8_t configured;
    uint32_t set_interface_calls;
    uint8_t last_set_interface;
    uint8_t last_set_alt;
    uint32_t ep_halt_calls;
    uint8_t last_halt;
    uint32_t sof_count;
    uint16_t last_sof_frame;
    uint32_t suspend_count;
    uint32_t resume_count;
    uint8_t fail_set_interface;

    /* Endpoint state. */
    uint8_t ep_out_buf[64];
    uint16_t ep_out_len;
    uint16_t ep_out_last_transferred;
    nyausb_status_t ep_out_last_status;
    uint32_t ep_out_count;
    uint8_t auto_rearm_out;

    uint16_t ep_in_last_transferred;
    nyausb_status_t ep_in_last_status;
    uint32_t ep_in_count;
} test_function_ctx_t;

/* Initialize ctx/fn with defaults (1 vendor interface, auto re-arm OUT). */
void test_function_setup(test_function_ctx_t *ctx, nyausb_function_t *fn);

/* Start an IN transfer on the function's IN endpoint. */
nyausb_status_t test_function_send_in(test_function_ctx_t *ctx,
                                      const void *data, uint16_t len,
                                      uint32_t flags);

/* Re-arm the function's OUT endpoint read. */
nyausb_status_t test_function_rearm_out(test_function_ctx_t *ctx);

#endif /* TEST_FUNCTION_H */
