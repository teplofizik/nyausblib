/*
 * Configurable vendor-class test function used by host tests.
 */
#include <string.h>

#include "test_function.h"

static const uint8_t test_class_desc[6] = {
    6u, 0x24u, 0x01u, 0x02u, 0x03u, 0x04u
};

static nyausb_status_t tf_declare(nyausb_function_t *fn,
                                  nyausb_desc_builder_t *builder)
{
    test_function_ctx_t *ctx = (test_function_ctx_t *)fn->ctx;
    nyausb_iad_t iad;
    const nyausb_iad_t *iad_ptr = NULL;
    nyausb_status_t status;

    if (ctx->interface_count != 1u && ctx->interface_count != 2u) {
        return NYAUSB_ERR_INVALID;
    }
    if (ctx->use_iad != 0u) {
        iad.function_class = ctx->iad_class;
        iad.function_subclass = ctx->iad_subclass;
        iad.function_protocol = ctx->iad_protocol;
        iad_ptr = &iad;
    }
    status = nyausb_desc_declare(builder, ctx->interface_count, iad_ptr);
    if (status != NYAUSB_OK) {
        return status;
    }
    ctx->iface_string_index = 0u;
    if (ctx->iface_string.size > 0u) {
        status = nyausb_desc_add_string(builder, &ctx->iface_string,
                                        &ctx->iface_string_index);
    }
    return status;
}

static nyausb_status_t tf_describe(nyausb_function_t *fn,
                                   nyausb_desc_builder_t *builder)
{
    test_function_ctx_t *ctx = (test_function_ctx_t *)fn->ctx;
    uint8_t last_iface;
    nyausb_ep_spec_t spec_in;
    nyausb_ep_spec_t spec_out;
    nyausb_status_t status;

    if (ctx->interface_count == 2u) {
        last_iface = nyausb_function_interface(fn, 1u);
        status = nyausb_desc_interface(builder, nyausb_function_interface(fn, 0u),
                                       0u, ctx->class0, ctx->subclass0,
                                       ctx->protocol0, ctx->iface_string_index);
        if (status != NYAUSB_OK) {
            return status;
        }
        status = nyausb_desc_raw_ram(builder, test_class_desc,
                                     (uint16_t)sizeof(test_class_desc));
        if (status != NYAUSB_OK) {
            return status;
        }
        status = nyausb_desc_interface(builder, last_iface, 0u, ctx->class1,
                                       ctx->subclass1, ctx->protocol1, 0u);
        if (status != NYAUSB_OK) {
            return status;
        }
    } else {
        last_iface = nyausb_function_interface(fn, 0u);
        status = nyausb_desc_interface(builder, last_iface, 0u, ctx->class0,
                                       ctx->subclass0, ctx->protocol0,
                                       ctx->iface_string_index);
        if (status != NYAUSB_OK) {
            return status;
        }
        status = nyausb_desc_raw_ram(builder, test_class_desc,
                                     (uint16_t)sizeof(test_class_desc));
        if (status != NYAUSB_OK) {
            return status;
        }
    }

    spec_in.type = NYAUSB_EP_TYPE_BULK;
    spec_in.direction = NYAUSB_EP_DIR_IN;
    spec_in.max_packet = 64u;
    spec_in.interval = 0u;
    spec_out.type = NYAUSB_EP_TYPE_BULK;
    spec_out.direction = NYAUSB_EP_DIR_OUT;
    spec_out.max_packet = 64u;
    spec_out.interval = 0u;

    ctx->ep_in = NULL;
    ctx->ep_out = NULL;
    status = nyausb_desc_endpoint(builder, &spec_in, &ctx->ep_in);
    if (status != NYAUSB_OK) {
        return status;
    }
    status = nyausb_desc_endpoint(builder, &spec_out, &ctx->ep_out);
    if (status != NYAUSB_OK) {
        return status;
    }
    if (ctx->with_alt != 0u) {
        status = nyausb_desc_interface(builder, last_iface, 1u, ctx->class0,
                                       ctx->subclass0, ctx->protocol0, 0u);
    }
    return status;
}

static nyausb_status_t tf_control(nyausb_function_t *fn,
                                  nyausb_control_t *ctl)
{
    test_function_ctx_t *ctx = (test_function_ctx_t *)fn->ctx;

    if (ctl->setup.bRequest == NYAUSB_REQ_GET_DESCRIPTOR) {
        return nyausb_ctl_reply_ram(ctl, ctx->class_desc,
                                    ctx->class_desc_len);
    }
    switch (ctl->setup.bRequest) {
    case 0x01u:
        return nyausb_ctl_reply_ram(ctl, ctx->ram_reply, ctx->ram_reply_len);
    case 0x02u:
        return nyausb_ctl_receive(ctl, ctx->control_rx,
                                  (uint16_t)sizeof(ctx->control_rx));
    case 0x03u:
        return NYAUSB_ERR_STALL;
    case 0x04u:
        return NYAUSB_OK;
    case 0x05u:
        return nyausb_ctl_reply_ram(ctl, NULL, 0u);
    default:
        return NYAUSB_ERR_STALL;
    }
}

static nyausb_status_t tf_control_data(nyausb_function_t *fn,
                                       nyausb_control_t *ctl,
                                       const uint8_t *data, uint16_t len)
{
    test_function_ctx_t *ctx = (test_function_ctx_t *)fn->ctx;

    (void)ctl;
    ctx->control_rx_count++;
    ctx->control_rx_len = len;
    if (len > 0u && data != NULL) {
        memmove(ctx->control_rx, data, len);
    }
    if (ctx->stall_control_data != 0u) {
        return NYAUSB_ERR_STALL;
    }
    return NYAUSB_OK;
}

static nyausb_status_t tf_configured(nyausb_function_t *fn, bool configured)
{
    test_function_ctx_t *ctx = (test_function_ctx_t *)fn->ctx;

    if (configured) {
        nyausb_status_t status;
        ctx->configured_calls++;
        if (ctx->fail_configured != 0u) {
            return NYAUSB_ERR_IO;
        }
        ctx->configured = 1u;
        ctx->ep_out_len = 0u;
        if (ctx->ep_out == NULL) {
            return NYAUSB_ERR_INVALID;
        }
        status = nyausb_ep_read(ctx->ep_out, ctx->ep_out_buf,
                                (uint16_t)sizeof(ctx->ep_out_buf), 0u);
        if (status != NYAUSB_OK) {
            return status;
        }
        return NYAUSB_OK;
    }
    ctx->deconfigured_calls++;
    ctx->configured = 0u;
    return NYAUSB_OK;
}

static nyausb_status_t tf_set_interface(nyausb_function_t *fn,
                                        uint8_t interface, uint8_t alt)
{
    test_function_ctx_t *ctx = (test_function_ctx_t *)fn->ctx;

    ctx->set_interface_calls++;
    ctx->last_set_interface = interface;
    ctx->last_set_alt = alt;
    return (ctx->fail_set_interface != 0u) ? NYAUSB_ERR_IO : NYAUSB_OK;
}

static void tf_ep_complete(nyausb_function_t *fn, nyausb_ep_t *ep,
                           nyausb_status_t status, uint16_t transferred)
{
    test_function_ctx_t *ctx = (test_function_ctx_t *)fn->ctx;

    if (ep == ctx->ep_out) {
        ctx->ep_out_count++;
        ctx->ep_out_last_status = status;
        ctx->ep_out_last_transferred = transferred;
        if (status == NYAUSB_OK) {
            ctx->ep_out_len = transferred;
            if (ctx->auto_rearm_out != 0u) {
                (void)nyausb_ep_read(ep, ctx->ep_out_buf,
                                     (uint16_t)sizeof(ctx->ep_out_buf), 0u);
            }
        }
    } else if (ep == ctx->ep_in) {
        ctx->ep_in_count++;
        ctx->ep_in_last_status = status;
        ctx->ep_in_last_transferred = transferred;
    }
}

static void tf_ep_halt(nyausb_function_t *fn, nyausb_ep_t *ep, bool halted)
{
    test_function_ctx_t *ctx = (test_function_ctx_t *)fn->ctx;

    (void)ep;
    ctx->ep_halt_calls++;
    ctx->last_halt = halted ? 1u : 0u;
}

static void tf_sof(nyausb_function_t *fn, uint16_t frame)
{
    test_function_ctx_t *ctx = (test_function_ctx_t *)fn->ctx;
    ctx->sof_count++;
    ctx->last_sof_frame = frame;
}

static void tf_suspend(nyausb_function_t *fn)
{
    test_function_ctx_t *ctx = (test_function_ctx_t *)fn->ctx;
    ctx->suspend_count++;
}

static void tf_resume(nyausb_function_t *fn)
{
    test_function_ctx_t *ctx = (test_function_ctx_t *)fn->ctx;
    ctx->resume_count++;
}

static const nyausb_function_ops_t test_function_ops = {
    tf_declare,
    tf_describe,
    tf_control,
    tf_control_data,
    tf_configured,
    tf_set_interface,
    tf_ep_complete,
    tf_ep_halt,
    tf_sof,
    tf_suspend,
    tf_resume
};

void test_function_setup(test_function_ctx_t *ctx, nyausb_function_t *fn)
{
    memset(ctx, 0, sizeof(*ctx));
    memset(fn, 0, sizeof(*fn));

    ctx->interface_count = 1u;
    ctx->class0 = 0xFFu;
    ctx->subclass0 = 0xFFu;
    ctx->protocol0 = 0xFFu;
    ctx->class1 = 0xFFu;
    ctx->subclass1 = 0x00u;
    ctx->protocol1 = 0x00u;
    ctx->iad_class = 0x02u;
    ctx->iad_subclass = 0x02u;
    ctx->iad_protocol = 0x01u;
    ctx->iface_string = nyausb_rom_empty();
    ctx->auto_rearm_out = 1u;

    fn->ops = &test_function_ops;
    fn->ctx = ctx;
}

nyausb_status_t test_function_send_in(test_function_ctx_t *ctx,
                                      const void *data, uint16_t len,
                                      uint32_t flags)
{
    if (ctx == NULL || ctx->ep_in == NULL) {
        return NYAUSB_ERR_STATE;
    }
    return nyausb_ep_write(ctx->ep_in, data, len, flags);
}

nyausb_status_t test_function_rearm_out(test_function_ctx_t *ctx)
{
    if (ctx == NULL || ctx->ep_out == NULL) {
        return NYAUSB_ERR_STATE;
    }
    return nyausb_ep_read(ctx->ep_out, ctx->ep_out_buf,
                          (uint16_t)sizeof(ctx->ep_out_buf), 0u);
}
