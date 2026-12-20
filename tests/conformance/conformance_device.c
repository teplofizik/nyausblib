/*
 * nyausb - backend conformance test device (vendor class, loopback echo).
 *
 * Uses only the public nyausb API.
 */
#include <string.h>

#include "conformance_device.h"

#define CONF_RX_SIZE ((uint16_t)NYAUSB_CONFORMANCE_RX_BUFFER_SIZE)
#define CONF_BULK_PACKET ((uint16_t)NYAUSB_CONFORMANCE_BULK_PACKET_SIZE)

static const uint8_t conf_signature[NYAUSB_CONFORMANCE_SIGNATURE_SIZE] = {
    'N', 'Y', 'A', 'U', 'S', 'B', '-', 'C',
    'O', 'N', 'F', '-', '0', '0', '0', '1'
};

/* ------------------------------------------------------------------------- */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------- */

static void put_le16(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)(value & 0xFFu);
    dst[1] = (uint8_t)(value >> 8);
}

static void put_le32(uint8_t *dst, uint32_t value)
{
    dst[0] = (uint8_t)(value & 0xFFu);
    dst[1] = (uint8_t)((value >> 8) & 0xFFu);
    dst[2] = (uint8_t)((value >> 16) & 0xFFu);
    dst[3] = (uint8_t)((value >> 24) & 0xFFu);
}

static void conf_rx_reset(nyausb_conformance_t *conf)
{
    conf->rx_head = 0u;
    conf->rx_tail = 0u;
    conf->rx_count = 0u;
}

static void conf_rx_push(nyausb_conformance_t *conf, const uint8_t *data,
                         uint16_t len)
{
    uint16_t i;

    for (i = 0u; i < len; i++) {
        conf->rx_buf[conf->rx_head] = data[i];
        conf->rx_head++;
        if (conf->rx_head >= CONF_RX_SIZE) {
            conf->rx_head = 0u;
        }
        conf->rx_count++;
    }
}

static void conf_arm_out(nyausb_conformance_t *conf)
{
    uint16_t free_space;

    if (conf->active == 0u || conf->out_busy != 0u || conf->ep_out == NULL) {
        return;
    }
    free_space = (uint16_t)(CONF_RX_SIZE - conf->rx_count);
    if (free_space < CONF_BULK_PACKET) {
        return; /* backpressure: host gets NAK */
    }
    if (nyausb_ep_read(conf->ep_out, conf->out_stage,
                       (uint16_t)sizeof(conf->out_stage), 0u) == NYAUSB_OK) {
        conf->out_busy = 1u;
    }
}

static void conf_send_pending(nyausb_conformance_t *conf)
{
    uint16_t n;
    uint16_t idx;
    uint16_t i;
    uint32_t flags = 0u;
    nyausb_status_t status;

    if (conf->active == 0u || conf->in_busy != 0u || conf->rx_count == 0u ||
        conf->ep_in == NULL) {
        return;
    }
    n = (conf->rx_count > CONF_BULK_PACKET) ? CONF_BULK_PACKET
                                            : conf->rx_count;
    idx = conf->rx_tail;
    for (i = 0u; i < n; i++) {
        conf->in_stage[i] = conf->rx_buf[idx];
        idx++;
        if (idx >= CONF_RX_SIZE) {
            idx = 0u;
        }
    }
    if (n == conf->rx_count && n == CONF_BULK_PACKET) {
        flags = NYAUSB_XFER_ZLP;
    }
    status = nyausb_ep_write(conf->ep_in, conf->in_stage, n, flags);
    if (status == NYAUSB_OK) {
        conf->rx_tail = idx;
        conf->rx_count = (uint16_t)(conf->rx_count - n);
        conf->in_busy = 1u;
    }
}

static uint16_t pattern_read(const void *ctx, uint16_t offset,
                             void *dst, uint16_t len)
{
    uint8_t *out = (uint8_t *)dst;
    uint16_t i;

    (void)ctx;
    for (i = 0u; i < len; i++) {
        out[i] = nyausb_conformance_pattern((uint16_t)(offset + i));
    }
    return len;
}

/* ------------------------------------------------------------------------- */
/* Function callbacks                                                        */
/* ------------------------------------------------------------------------- */

static nyausb_status_t conf_declare(nyausb_function_t *fn,
                                    nyausb_desc_builder_t *builder)
{
    (void)fn;
    return nyausb_desc_declare(builder, 1u, NULL);
}

static nyausb_status_t conf_describe(nyausb_function_t *fn,
                                     nyausb_desc_builder_t *builder)
{
    nyausb_conformance_t *conf = (nyausb_conformance_t *)fn->ctx;
    nyausb_ep_spec_t spec;
    nyausb_status_t status;

    conf->interface = nyausb_function_interface(fn, 0u);
    if (conf->interface == 0xFFu) {
        return NYAUSB_ERR_INVALID;
    }
    status = nyausb_desc_interface(builder, conf->interface, 0u, 0xFFu, 0x00u,
                                   0x00u, 0u);
    if (status != NYAUSB_OK) {
        return status;
    }

    conf->ep_out = NULL;
    conf->ep_in = NULL;
    conf->ep_int = NULL;

    spec.type = NYAUSB_EP_TYPE_BULK;
    spec.direction = NYAUSB_EP_DIR_OUT;
    spec.max_packet = NYAUSB_CONFORMANCE_BULK_PACKET_SIZE;
    spec.interval = 0u;
    status = nyausb_desc_endpoint(builder, &spec, &conf->ep_out);
    if (status != NYAUSB_OK) {
        return status;
    }

    spec.direction = NYAUSB_EP_DIR_IN;
    status = nyausb_desc_endpoint(builder, &spec, &conf->ep_in);
    if (status != NYAUSB_OK) {
        return status;
    }

    spec.type = NYAUSB_EP_TYPE_INTERRUPT;
    spec.direction = NYAUSB_EP_DIR_IN;
    spec.max_packet = NYAUSB_CONFORMANCE_INT_PACKET_SIZE;
    spec.interval = NYAUSB_CONFORMANCE_INT_INTERVAL;
    return nyausb_desc_endpoint(builder, &spec, &conf->ep_int);
}

static nyausb_status_t conf_control(nyausb_function_t *fn,
                                    nyausb_control_t *ctl)
{
    nyausb_conformance_t *conf = (nyausb_conformance_t *)fn->ctx;

    if ((ctl->setup.bmRequestType & NYAUSB_REQ_TYPE_MASK) !=
            NYAUSB_REQ_TYPE_VENDOR ||
        (ctl->setup.bmRequestType & NYAUSB_REQ_RECIP_MASK) !=
            NYAUSB_REQ_RECIP_INTERFACE) {
        return NYAUSB_ERR_STALL;
    }
    if ((ctl->setup.wIndex & 0xFF00u) != 0u ||
        (uint8_t)(ctl->setup.wIndex & 0xFFu) != conf->interface) {
        return NYAUSB_ERR_STALL;
    }

    switch (ctl->setup.bRequest) {
    case NYAUSB_CONFORMANCE_REQ_PING:
        return nyausb_ctl_reply_ram(ctl, conf_signature,
                                    (uint16_t)sizeof(conf_signature));
    case NYAUSB_CONFORMANCE_REQ_SET_PAYLOAD:
        return nyausb_ctl_receive(ctl, conf->ctrl_rx,
                                  (uint16_t)sizeof(conf->ctrl_rx));
    case NYAUSB_CONFORMANCE_REQ_GET_PAYLOAD:
        return nyausb_ctl_reply_ram(ctl, conf->ctrl_data, conf->ctrl_len);
    case NYAUSB_CONFORMANCE_REQ_STALL:
        return NYAUSB_ERR_STALL;
    case NYAUSB_CONFORMANCE_REQ_READ_PATTERN: {
        nyausb_rom_t rom;
        uint16_t n = ctl->setup.wValue;
        rom.ctx = conf;
        rom.size = n;
        rom.read = pattern_read;
        return nyausb_ctl_reply_rom(ctl, &rom, n);
    }
    case NYAUSB_CONFORMANCE_REQ_SET_MODE:
        if (ctl->setup.wLength != 0u) {
            return NYAUSB_ERR_STALL;
        }
        conf->mode = (uint16_t)(ctl->setup.wValue &
                                NYAUSB_CONFORMANCE_MODE_MASK);
        return NYAUSB_OK;
    case NYAUSB_CONFORMANCE_REQ_GET_INFO:
        conf->info_buf[0] = NYAUSB_CONFORMANCE_VERSION;
        conf->info_buf[1] = 0u;
        put_le16(&conf->info_buf[2], conf->mode);
        put_le16(&conf->info_buf[4], conf->ctrl_len);
        put_le16(&conf->info_buf[6], conf->rx_count);
        put_le32(&conf->info_buf[8], conf->ctrl_accept_count);
        put_le32(&conf->info_buf[12], conf->out_count);
        return nyausb_ctl_reply_ram(ctl, conf->info_buf,
                                    (uint16_t)sizeof(conf->info_buf));
    case NYAUSB_CONFORMANCE_REQ_REJECT_DATA:
        return nyausb_ctl_receive(ctl, conf->ctrl_rx,
                                  (uint16_t)sizeof(conf->ctrl_rx));
    case NYAUSB_CONFORMANCE_REQ_BOOTLOADER:
        if (ctl->setup.wLength != 0u || conf->bootloader_hook == NULL) {
            return NYAUSB_ERR_STALL;
        }
        conf->bootloader_hook(conf->bootloader_user);
        return NYAUSB_OK;
    default:
        return NYAUSB_ERR_STALL;
    }
}

static nyausb_status_t conf_control_data(nyausb_function_t *fn,
                                         nyausb_control_t *ctl,
                                         const uint8_t *data, uint16_t len)
{
    nyausb_conformance_t *conf = (nyausb_conformance_t *)fn->ctx;

    if (ctl->setup.bRequest == NYAUSB_CONFORMANCE_REQ_REJECT_DATA) {
        return NYAUSB_ERR_STALL;
    }
    if (ctl->setup.bRequest != NYAUSB_CONFORMANCE_REQ_SET_PAYLOAD ||
        len > (uint16_t)sizeof(conf->ctrl_data)) {
        return NYAUSB_ERR_STALL;
    }
    if (len > 0u && data != NULL) {
        memcpy(conf->ctrl_data, data, len);
    }
    conf->ctrl_len = len;
    conf->ctrl_accept_count++;
    return NYAUSB_OK;
}

static nyausb_status_t conf_configured(nyausb_function_t *fn, bool configured)
{
    nyausb_conformance_t *conf = (nyausb_conformance_t *)fn->ctx;

    conf_rx_reset(conf);
    conf->out_busy = 0u;
    conf->in_busy = 0u;
    conf->int_busy = 0u;
    conf->mode = 0u;
    conf->ctrl_len = 0u;
    conf->ctrl_accept_count = 0u;
    conf->out_count = 0u;
    conf->int_counter = 0u;

    if (!configured) {
        conf->active = 0u;
        return NYAUSB_OK;
    }
    if (conf->ep_out == NULL || conf->ep_in == NULL || conf->ep_int == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    conf->active = 1u;
    conf_arm_out(conf);
    return NYAUSB_OK;
}

static void conf_ep_complete(nyausb_function_t *fn, nyausb_ep_t *ep,
                             nyausb_status_t status, uint16_t transferred)
{
    nyausb_conformance_t *conf = (nyausb_conformance_t *)fn->ctx;

    if (ep == conf->ep_out) {
        conf->out_busy = 0u;
        if (status == NYAUSB_XFER_OK) {
            conf->out_count++;
            if (transferred > 0u && transferred <= CONF_BULK_PACKET &&
                (conf->mode & NYAUSB_CONFORMANCE_MODE_DISCARD_RX) == 0u) {
                conf_rx_push(conf, conf->out_stage, transferred);
                conf_send_pending(conf);
            }
        }
        if (status != NYAUSB_XFER_STALL) {
            conf_arm_out(conf);
        }
    } else if (ep == conf->ep_in) {
        conf->in_busy = 0u;
        if (status == NYAUSB_XFER_OK) {
            conf_send_pending(conf);
            conf_arm_out(conf);
        }
    } else if (ep == conf->ep_int) {
        conf->int_busy = 0u;
    }
}

static void conf_ep_halt(nyausb_function_t *fn, nyausb_ep_t *ep, bool halted)
{
    nyausb_conformance_t *conf = (nyausb_conformance_t *)fn->ctx;

    if (halted) {
        if (ep == conf->ep_out) {
            conf->out_busy = 0u;
        } else if (ep == conf->ep_in) {
            conf->in_busy = 0u;
        } else if (ep == conf->ep_int) {
            conf->int_busy = 0u;
        }
        return;
    }
    if (ep == conf->ep_out) {
        conf_arm_out(conf);
    } else if (ep == conf->ep_in) {
        conf_send_pending(conf);
        conf_arm_out(conf);
    }
}

static void conf_sof(nyausb_function_t *fn, uint16_t frame)
{
    nyausb_conformance_t *conf = (nyausb_conformance_t *)fn->ctx;

    (void)frame;
    if (conf->active == 0u || conf->int_busy != 0u ||
        (conf->mode & NYAUSB_CONFORMANCE_MODE_PERIODIC_INT) == 0u) {
        return;
    }
    conf->int_buf[0] = 0xC0u;
    put_le16(&conf->int_buf[1], conf->int_counter);
    conf->int_buf[3] = 0x0Fu;
    conf->int_buf[4] = 0u;
    conf->int_buf[5] = 0u;
    conf->int_buf[6] = 0u;
    conf->int_buf[7] = 0u;
    if (nyausb_ep_write(conf->ep_int, conf->int_buf,
                        (uint16_t)sizeof(conf->int_buf), 0u) == NYAUSB_OK) {
        conf->int_busy = 1u;
        conf->int_counter++;
    }
}

static const nyausb_function_ops_t conf_ops = {
    conf_declare,
    conf_describe,
    conf_control,
    conf_control_data,
    conf_configured,
    NULL, /* set_interface */
    conf_ep_complete,
    conf_ep_halt,
    conf_sof,
    NULL, /* suspend */
    NULL  /* resume */
};

void nyausb_conformance_init(nyausb_conformance_t *conf)
{
    if (conf == NULL) {
        return;
    }
    memset(conf, 0, sizeof(*conf));
    conf->function.ops = &conf_ops;
    conf->function.ctx = conf;
}
