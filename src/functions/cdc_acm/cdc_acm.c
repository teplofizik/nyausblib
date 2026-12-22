/*
 * nyausb - CDC-ACM function (Abstract Control Model virtual serial port).
 *
 * Portable function: uses only the public nyausb core API.
 */
#include <string.h>

#include "nyausb/cdc_acm.h"

#if NYAUSB_CDC_ACM_RX_BUFFER_SIZE > 65535
#error "NYAUSB_CDC_ACM_RX_BUFFER_SIZE does not fit in uint16_t"
#endif
#if NYAUSB_CDC_ACM_TX_BUFFER_SIZE > 65535
#error "NYAUSB_CDC_ACM_TX_BUFFER_SIZE does not fit in uint16_t"
#endif

#define CDC_RX_SIZE ((uint16_t)NYAUSB_CDC_ACM_RX_BUFFER_SIZE)
#define CDC_TX_SIZE ((uint16_t)NYAUSB_CDC_ACM_TX_BUFFER_SIZE)
#define CDC_BULK_PACKET ((uint16_t)NYAUSB_CDC_ACM_DATA_PACKET_SIZE)

/* CDC class requests. */
#define CDC_REQ_SET_LINE_CODING 0x20u
#define CDC_REQ_GET_LINE_CODING 0x21u
#define CDC_REQ_SET_CONTROL_LINE_STATE 0x22u

/* CDC notification: SERIAL_STATE. */
#define CDC_NOTIF_SERIAL_STATE 0x20u

/* CDC class/subclass/protocol codes. */
#define CDC_CLASS_COMM 0x02u
#define CDC_CLASS_DATA 0x0Au
#define CDC_SUBCLASS_ACM 0x02u
#define CDC_PROTOCOL_AT 0x01u
#define CDC_CS_INTERFACE 0x24u

/* ------------------------------------------------------------------------- */
/* Small helpers                                                             */
/* ------------------------------------------------------------------------- */

static void set_default_line_coding(nyausb_cdc_acm_t *cdc)
{
    /* 115200 baud, 1 stop bit, no parity, 8 data bits. */
    cdc->line_coding[0] = 0x00u;
    cdc->line_coding[1] = 0xC2u;
    cdc->line_coding[2] = 0x01u;
    cdc->line_coding[3] = 0x00u;
    cdc->line_coding[4] = NYAUSB_CDC_STOP_BITS_1;
    cdc->line_coding[5] = NYAUSB_CDC_PARITY_NONE;
    cdc->line_coding[6] = 8u;
}

static void decode_line_coding(const uint8_t raw[7],
                               nyausb_cdc_line_coding_t *out)
{
    out->bit_rate = (uint32_t)raw[0] |
                    ((uint32_t)raw[1] << 8) |
                    ((uint32_t)raw[2] << 16) |
                    ((uint32_t)raw[3] << 24);
    out->stop_bits = raw[4];
    out->parity = raw[5];
    out->data_bits = raw[6];
}

static bool line_coding_valid(const uint8_t raw[7])
{
    if (raw[4] > NYAUSB_CDC_STOP_BITS_2) {
        return false;
    }
    if (raw[5] > NYAUSB_CDC_PARITY_SPACE) {
        return false;
    }
    switch (raw[6]) {
    case 5u:
    case 6u:
    case 7u:
    case 8u:
    case 16u:
        return true;
    default:
        return false;
    }
}

/* ------------------------------------------------------------------------- */
/* Ring buffers and endpoint pumping                                         */
/* ------------------------------------------------------------------------- */

static void rx_push(nyausb_cdc_acm_t *cdc, const uint8_t *data, uint16_t len)
{
    uint16_t i;

    for (i = 0u; i < len; i++) {
        cdc->rx_buf[cdc->rx_head] = data[i];
        cdc->rx_head++;
        if (cdc->rx_head >= CDC_RX_SIZE) {
            cdc->rx_head = 0u;
        }
        cdc->rx_count++;
    }
}

static uint16_t rx_pop(nyausb_cdc_acm_t *cdc, uint8_t *out, uint16_t max_len)
{
    uint16_t n = 0u;

    while (n < max_len && cdc->rx_count > 0u) {
        out[n] = cdc->rx_buf[cdc->rx_tail];
        cdc->rx_tail++;
        if (cdc->rx_tail >= CDC_RX_SIZE) {
            cdc->rx_tail = 0u;
        }
        cdc->rx_count--;
        n++;
    }
    return n;
}

static void cdc_rx_arm(nyausb_cdc_acm_t *cdc)
{
    uint16_t free_space;

    if (cdc->active == 0u || cdc->rx_busy != 0u || cdc->ep_out == NULL) {
        return;
    }
    free_space = (uint16_t)(CDC_RX_SIZE - cdc->rx_count);
    if (free_space < CDC_BULK_PACKET) {
        return; /* backpressure: host is NAKed until the application reads */
    }
    if (nyausb_ep_read(cdc->ep_out, cdc->rx_ep_buf,
                       (uint16_t)sizeof(cdc->rx_ep_buf), 0u) == NYAUSB_OK) {
        cdc->rx_busy = 1u;
    }
}

static nyausb_status_t cdc_tx_start(nyausb_cdc_acm_t *cdc)
{
    uint16_t n;
    uint16_t idx;
    uint16_t i;
    nyausb_status_t status;

    if (cdc->active == 0u || cdc->tx_busy != 0u || cdc->tx_count == 0u) {
        return (cdc->active != 0u) ? NYAUSB_OK : NYAUSB_ERR_STATE;
    }
    if (cdc->ep_in == NULL) {
        return NYAUSB_ERR_STATE;
    }
    n = cdc->tx_count;
    if (n > CDC_BULK_PACKET) {
        n = CDC_BULK_PACKET;
    }
    idx = cdc->tx_tail;
    for (i = 0u; i < n; i++) {
        cdc->tx_ep_buf[i] = cdc->tx_buf[idx];
        idx++;
        if (idx >= CDC_TX_SIZE) {
            idx = 0u;
        }
    }
    /*
     * A ZLP is decided at completion time, not here: if the application
     * queues more data while this packet is in flight, no ZLP is needed.
     */
    status = nyausb_ep_write(cdc->ep_in, cdc->tx_ep_buf, n, 0u);
    if (status == NYAUSB_OK) {
        cdc->tx_tail = idx;
        cdc->tx_count = (uint16_t)(cdc->tx_count - n);
        cdc->tx_busy = 1u;
    }
    return status;
}

/* ------------------------------------------------------------------------- */
/* Function callbacks                                                        */
/* ------------------------------------------------------------------------- */

static nyausb_status_t cdc_declare(nyausb_function_t *fn,
                                   nyausb_desc_builder_t *builder)
{
    nyausb_cdc_acm_t *cdc = (nyausb_cdc_acm_t *)fn->ctx;
    const nyausb_iad_t iad = {CDC_CLASS_COMM, CDC_SUBCLASS_ACM, CDC_PROTOCOL_AT};
    nyausb_status_t status;

    status = nyausb_desc_declare(builder, 2u, &iad);
    if (status != NYAUSB_OK) {
        return status;
    }
    cdc->interface_string_index = 0u;
    if (cdc->config.interface_string.size > 0u) {
        status = nyausb_desc_add_string(builder, &cdc->config.interface_string,
                                        &cdc->interface_string_index);
    }
    return status;
}

static nyausb_status_t cdc_describe(nyausb_function_t *fn,
                                    nyausb_desc_builder_t *builder)
{
    nyausb_cdc_acm_t *cdc = (nyausb_cdc_acm_t *)fn->ctx;
    uint8_t comm;
    uint8_t data;
    uint8_t func_desc[19];
    nyausb_ep_spec_t spec;
    nyausb_status_t status;

    comm = nyausb_function_interface(fn, 0u);
    data = nyausb_function_interface(fn, 1u);
    if (comm == 0xFFu || data == 0xFFu) {
        return NYAUSB_ERR_INVALID;
    }
    cdc->comm_interface = comm;
    cdc->data_interface = data;
    cdc->ep_notify = NULL;
    cdc->ep_in = NULL;
    cdc->ep_out = NULL;

    status = nyausb_desc_interface(builder, comm, 0u, CDC_CLASS_COMM,
                                   CDC_SUBCLASS_ACM, CDC_PROTOCOL_AT,
                                   cdc->interface_string_index);
    if (status != NYAUSB_OK) {
        return status;
    }

    /* Header, Call Management, ACM, Union functional descriptors. */
    func_desc[0] = 5u;
    func_desc[1] = CDC_CS_INTERFACE;
    func_desc[2] = 0x00u; /* Header */
    func_desc[3] = 0x10u; /* bcdCDC 1.10 */
    func_desc[4] = 0x01u;

    func_desc[5] = 5u;
    func_desc[6] = CDC_CS_INTERFACE;
    func_desc[7] = 0x01u; /* Call Management */
    func_desc[8] = 0x00u; /* no call management over data interface */
    func_desc[9] = data;

    func_desc[10] = 4u;
    func_desc[11] = CDC_CS_INTERFACE;
    func_desc[12] = 0x02u; /* Abstract Control Management */
    func_desc[13] = 0x02u; /* line coding/control + Serial_State notification */

    func_desc[14] = 5u;
    func_desc[15] = CDC_CS_INTERFACE;
    func_desc[16] = 0x06u; /* Union */
    func_desc[17] = comm;
    func_desc[18] = data;

    status = nyausb_desc_raw_ram(builder, func_desc,
                                 (uint16_t)sizeof(func_desc));
    if (status != NYAUSB_OK) {
        return status;
    }

    spec.type = NYAUSB_EP_TYPE_INTERRUPT;
    spec.direction = NYAUSB_EP_DIR_IN;
    spec.max_packet = NYAUSB_CDC_ACM_NOTIFY_PACKET_SIZE;
    spec.interval = NYAUSB_CDC_ACM_NOTIFY_INTERVAL;
    status = nyausb_desc_endpoint(builder, &spec, &cdc->ep_notify);
    if (status != NYAUSB_OK) {
        return status;
    }

    status = nyausb_desc_interface(builder, data, 0u, CDC_CLASS_DATA, 0x00u,
                                   0x00u, cdc->interface_string_index);
    if (status != NYAUSB_OK) {
        return status;
    }

    spec.type = NYAUSB_EP_TYPE_BULK;
    spec.direction = NYAUSB_EP_DIR_IN;
    spec.max_packet = NYAUSB_CDC_ACM_DATA_PACKET_SIZE;
    spec.interval = 0u;
    status = nyausb_desc_endpoint(builder, &spec, &cdc->ep_in);
    if (status != NYAUSB_OK) {
        return status;
    }

    spec.direction = NYAUSB_EP_DIR_OUT;
    status = nyausb_desc_endpoint(builder, &spec, &cdc->ep_out);
    return status;
}

static nyausb_status_t cdc_control(nyausb_function_t *fn,
                                   nyausb_control_t *ctl)
{
    nyausb_cdc_acm_t *cdc = (nyausb_cdc_acm_t *)fn->ctx;

    if ((ctl->setup.bmRequestType & NYAUSB_REQ_TYPE_MASK) !=
            NYAUSB_REQ_TYPE_CLASS ||
        (ctl->setup.bmRequestType & NYAUSB_REQ_RECIP_MASK) !=
            NYAUSB_REQ_RECIP_INTERFACE) {
        return NYAUSB_ERR_STALL;
    }
    if ((ctl->setup.wIndex & 0xFF00u) != 0u ||
        (uint8_t)(ctl->setup.wIndex & 0xFFu) != cdc->comm_interface) {
        return NYAUSB_ERR_STALL;
    }
    switch (ctl->setup.bRequest) {
    case CDC_REQ_SET_LINE_CODING:
        return nyausb_ctl_receive(ctl, cdc->line_coding_rx,
                                  (uint16_t)sizeof(cdc->line_coding_rx));
    case CDC_REQ_GET_LINE_CODING:
        return nyausb_ctl_reply_ram(ctl, cdc->line_coding,
                                    (uint16_t)sizeof(cdc->line_coding));
    case CDC_REQ_SET_CONTROL_LINE_STATE:
        if (ctl->setup.wLength != 0u) {
            return NYAUSB_ERR_STALL;
        }
        cdc->line_state = (uint8_t)(ctl->setup.wValue & 0x03u);
        if (cdc->callbacks.line_state != NULL) {
            cdc->callbacks.line_state(
                cdc, cdc->user,
                (cdc->line_state & NYAUSB_CDC_LINE_STATE_DTR) != 0u,
                (cdc->line_state & NYAUSB_CDC_LINE_STATE_RTS) != 0u);
        }
        return NYAUSB_OK;
    default:
        return NYAUSB_ERR_STALL;
    }
}

static nyausb_status_t cdc_control_data(nyausb_function_t *fn,
                                        nyausb_control_t *ctl,
                                        const uint8_t *data, uint16_t len)
{
    nyausb_cdc_acm_t *cdc = (nyausb_cdc_acm_t *)fn->ctx;
    nyausb_cdc_line_coding_t coding;

    if (ctl->setup.bRequest != CDC_REQ_SET_LINE_CODING || len != 7u ||
        data == NULL || !line_coding_valid(data)) {
        return NYAUSB_ERR_STALL;
    }
    memcpy(cdc->line_coding, data, 7u);
    if (cdc->callbacks.line_coding != NULL) {
        decode_line_coding(cdc->line_coding, &coding);
        cdc->callbacks.line_coding(cdc, cdc->user, &coding);
    }
    return NYAUSB_OK;
}

static nyausb_status_t cdc_configured(nyausb_function_t *fn, bool configured)
{
    nyausb_cdc_acm_t *cdc = (nyausb_cdc_acm_t *)fn->ctx;

    cdc->rx_head = 0u;
    cdc->rx_tail = 0u;
    cdc->rx_count = 0u;
    cdc->tx_head = 0u;
    cdc->tx_tail = 0u;
    cdc->tx_count = 0u;
    cdc->rx_busy = 0u;
    cdc->tx_busy = 0u;
    cdc->tx_zlp = 0u;
    cdc->notify_busy = 0u;
    cdc->line_state = 0u;
    set_default_line_coding(cdc);

    if (!configured) {
        cdc->active = 0u;
        return NYAUSB_OK;
    }
    if (cdc->ep_in == NULL || cdc->ep_out == NULL || cdc->ep_notify == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    cdc->active = 1u;
    cdc_rx_arm(cdc);
    (void)cdc_tx_start(cdc);
    return NYAUSB_OK;
}

static void cdc_ep_complete(nyausb_function_t *fn, nyausb_ep_t *ep,
                            nyausb_status_t status, uint16_t transferred)
{
    nyausb_cdc_acm_t *cdc = (nyausb_cdc_acm_t *)fn->ctx;

    if (ep == cdc->ep_out) {
        cdc->rx_busy = 0u;
        if (status == NYAUSB_XFER_OK && transferred > 0u) {
            if (transferred <= CDC_BULK_PACKET) {
                rx_push(cdc, cdc->rx_ep_buf, transferred);
                if (cdc->callbacks.rx_ready != NULL) {
                    cdc->callbacks.rx_ready(cdc, cdc->user);
                }
            }
        }
        if (status != NYAUSB_XFER_STALL) {
            cdc_rx_arm(cdc);
        }
    } else if (ep == cdc->ep_in) {
        cdc->tx_busy = 0u;
        if (status != NYAUSB_XFER_OK) {
            cdc->tx_zlp = 0u;
            return;
        }
        if (cdc->tx_zlp != 0u) {
            /* Standalone ZLP completed. */
            cdc->tx_zlp = 0u;
            (void)cdc_tx_start(cdc);
            return;
        }
        if (cdc->callbacks.tx_done != NULL) {
            cdc->callbacks.tx_done(cdc, cdc->user);
        }
        if (cdc->tx_count > 0u) {
            (void)cdc_tx_start(cdc);
            return;
        }
        if (transferred == CDC_BULK_PACKET) {
            /*
             * A transfer ending exactly on a max-packet boundary needs a
             * terminating ZLP if the host expects the end of this chunk. It
             * is sent as a standalone zero-length transfer, so data queued
             * while the previous packet was in flight did not need it.
             */
            if (nyausb_ep_write(cdc->ep_in, NULL, 0u, 0u) == NYAUSB_OK) {
                cdc->tx_busy = 1u;
                cdc->tx_zlp = 1u;
            }
        }
    } else if (ep == cdc->ep_notify) {
        cdc->notify_busy = 0u;
        if (cdc->callbacks.notify_done != NULL) {
            cdc->callbacks.notify_done(cdc, cdc->user, status);
        }
    }
}

static void cdc_ep_halt(nyausb_function_t *fn, nyausb_ep_t *ep, bool halted)
{
    nyausb_cdc_acm_t *cdc = (nyausb_cdc_acm_t *)fn->ctx;

    if (halted) {
        /* Core/backend cancelled a pending transfer on this endpoint. */
        if (ep == cdc->ep_out) {
            cdc->rx_busy = 0u;
        } else if (ep == cdc->ep_in) {
            cdc->tx_busy = 0u;
            cdc->tx_zlp = 0u;
        } else if (ep == cdc->ep_notify) {
            cdc->notify_busy = 0u;
        }
        return;
    }
    if (ep == cdc->ep_out) {
        cdc_rx_arm(cdc);
    } else if (ep == cdc->ep_in) {
        (void)cdc_tx_start(cdc);
    }
}

static const nyausb_function_ops_t cdc_ops = {
    cdc_declare,
    cdc_describe,
    cdc_control,
    cdc_control_data,
    cdc_configured,
    NULL, /* set_interface */
    cdc_ep_complete,
    cdc_ep_halt,
    NULL, /* sof */
    NULL, /* suspend */
    NULL  /* resume */
};

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

void nyausb_cdc_acm_init(nyausb_cdc_acm_t *cdc, void *user,
                         const nyausb_cdc_acm_config_t *config,
                         const nyausb_cdc_acm_callbacks_t *callbacks)
{
    if (cdc == NULL) {
        return;
    }
    memset(cdc, 0, sizeof(*cdc));
    cdc->function.ops = &cdc_ops;
    cdc->function.ctx = cdc;
    cdc->user = user;
    if (config != NULL) {
        cdc->config = *config;
    }
    if (callbacks != NULL) {
        cdc->callbacks = *callbacks;
    }
    set_default_line_coding(cdc);
}

uint16_t nyausb_cdc_acm_write(nyausb_cdc_acm_t *cdc,
                              const void *data, uint16_t len)
{
    const uint8_t *src = (const uint8_t *)data;
    uint16_t free_space;
    uint16_t n;
    uint16_t i;

    if (cdc == NULL || data == NULL || len == 0u || cdc->active == 0u) {
        return 0u;
    }
    free_space = (uint16_t)(CDC_TX_SIZE - cdc->tx_count);
    n = (len < free_space) ? len : free_space;
    for (i = 0u; i < n; i++) {
        cdc->tx_buf[cdc->tx_head] = src[i];
        cdc->tx_head++;
        if (cdc->tx_head >= CDC_TX_SIZE) {
            cdc->tx_head = 0u;
        }
        cdc->tx_count++;
    }
    if (n > 0u) {
        (void)cdc_tx_start(cdc);
    }
    return n;
}

uint16_t nyausb_cdc_acm_read(nyausb_cdc_acm_t *cdc,
                             void *buf, uint16_t max_len)
{
    uint16_t n;

    if (cdc == NULL || buf == NULL || max_len == 0u) {
        return 0u;
    }
    n = rx_pop(cdc, (uint8_t *)buf, max_len);
    if (n > 0u) {
        cdc_rx_arm(cdc);
    }
    return n;
}

uint16_t nyausb_cdc_acm_rx_available(const nyausb_cdc_acm_t *cdc)
{
    return (cdc != NULL) ? cdc->rx_count : 0u;
}

uint16_t nyausb_cdc_acm_tx_available(const nyausb_cdc_acm_t *cdc)
{
    return (cdc != NULL) ? (uint16_t)(CDC_TX_SIZE - cdc->tx_count) : 0u;
}

nyausb_status_t nyausb_cdc_acm_flush(nyausb_cdc_acm_t *cdc)
{
    if (cdc == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    return cdc_tx_start(cdc);
}

nyausb_status_t nyausb_cdc_acm_notify_serial_state(nyausb_cdc_acm_t *cdc,
                                                   uint16_t state)
{
    nyausb_status_t status;

    if (cdc == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (cdc->active == 0u || cdc->ep_notify == NULL) {
        return NYAUSB_ERR_STATE;
    }
    if (cdc->notify_busy != 0u) {
        return NYAUSB_ERR_BUSY;
    }
    cdc->notify_buf[0] = 0xA1u; /* class, interface, IN */
    cdc->notify_buf[1] = CDC_NOTIF_SERIAL_STATE;
    cdc->notify_buf[2] = 0u;
    cdc->notify_buf[3] = 0u;
    cdc->notify_buf[4] = cdc->comm_interface;
    cdc->notify_buf[5] = 0u;
    cdc->notify_buf[6] = 2u;
    cdc->notify_buf[7] = 0u;
    cdc->notify_buf[8] = (uint8_t)(state & 0xFFu);
    cdc->notify_buf[9] = (uint8_t)(state >> 8);

    status = nyausb_ep_write(cdc->ep_notify, cdc->notify_buf,
                             (uint16_t)sizeof(cdc->notify_buf), 0u);
    if (status == NYAUSB_OK) {
        cdc->notify_busy = 1u;
    }
    return status;
}

uint8_t nyausb_cdc_acm_line_state(const nyausb_cdc_acm_t *cdc)
{
    return (cdc != NULL) ? cdc->line_state : 0u;
}

void nyausb_cdc_acm_get_line_coding(const nyausb_cdc_acm_t *cdc,
                                    nyausb_cdc_line_coding_t *out)
{
    if (out == NULL) {
        return;
    }
    if (cdc == NULL) {
        memset(out, 0, sizeof(*out));
        return;
    }
    decode_line_coding(cdc->line_coding, out);
}

bool nyausb_cdc_acm_is_configured(const nyausb_cdc_acm_t *cdc)
{
    return cdc != NULL && cdc->active != 0u;
}
