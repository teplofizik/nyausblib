/* nyausb - portable RNDIS (Remote NDIS over USB) function. */
#include <stddef.h>
#include <string.h>

#include "nyausb/rndis.h"

#define CDC_CLASS_COMM 0x02u
#define CDC_SUBCLASS_ACM 0x02u
#define CDC_PROTOCOL_VENDOR 0xFFu
#define CDC_CLASS_DATA 0x0Au
#define CDC_CS_INTERFACE 0x24u
#define CDC_REQ_SEND_ENCAPSULATED 0x00u
#define CDC_REQ_GET_ENCAPSULATED 0x01u

/* RNDIS message types. */
#define RNDIS_MSG_PACKET 0x00000001u
#define RNDIS_MSG_INITIALIZE 0x00000002u
#define RNDIS_MSG_HALT 0x00000003u
#define RNDIS_MSG_QUERY 0x00000004u
#define RNDIS_MSG_SET 0x00000005u
#define RNDIS_MSG_RESET 0x00000006u
#define RNDIS_MSG_INDICATE 0x00000007u
#define RNDIS_MSG_KEEPALIVE 0x00000008u
#define RNDIS_MSG_COMPLETION 0x80000000u
#define RNDIS_RESPONSE_AVAILABLE 0x00000000u

/* RNDIS/OID constants. */
#define RNDIS_STATUS_SUCCESS 0x00000000u
#define RNDIS_STATUS_NOT_SUPPORTED 0xC00000BBu

#define OID_GEN_SUPPORTED_LIST 0x00010101u
#define OID_GEN_HARDWARE_STATUS 0x00010102u
#define OID_GEN_MEDIA_SUPPORTED 0x00010103u
#define OID_GEN_MEDIA_IN_USE 0x00010104u
#define OID_GEN_MAXIMUM_LOOKAHEAD 0x00010105u
#define OID_GEN_MAXIMUM_FRAME_SIZE 0x00010106u
#define OID_GEN_LINK_SPEED 0x00010107u
#define OID_GEN_TRANSMIT_BLOCK_SIZE 0x0001010Au
#define OID_GEN_RECEIVE_BLOCK_SIZE 0x0001010Bu
#define OID_GEN_VENDOR_ID 0x0001010Cu
#define OID_GEN_VENDOR_DESCRIPTION 0x0001010Du
#define OID_GEN_VENDOR_DRIVER_VERSION 0x0001010Eu
#define OID_GEN_CURRENT_PACKET_FILTER 0x0001010Fu
#define OID_GEN_CURRENT_LOOKAHEAD 0x00010110u
#define OID_GEN_DRIVER_VERSION 0x00010111u
#define OID_GEN_MAXIMUM_TOTAL_SIZE 0x00010112u
#define OID_GEN_MAC_OPTIONS 0x00010114u
#define OID_GEN_MEDIA_CONNECT_STATUS 0x00010115u
#define OID_GEN_PHYSICAL_MEDIUM 0x00010202u
#define OID_802_3_PERMANENT_ADDRESS 0x01010101u
#define OID_802_3_CURRENT_ADDRESS 0x01010102u
#define OID_802_3_MULTICAST_LIST 0x01010103u
#define OID_802_3_MAXIMUM_LIST_SIZE 0x01010104u
#define OID_802_3_MAC_OPTIONS 0x01010105u

static const uint32_t rndis_supported_oids[] = {
    OID_GEN_SUPPORTED_LIST,
    OID_GEN_HARDWARE_STATUS,
    OID_GEN_MEDIA_SUPPORTED,
    OID_GEN_MEDIA_IN_USE,
    OID_GEN_MAXIMUM_LOOKAHEAD,
    OID_GEN_MAXIMUM_FRAME_SIZE,
    OID_GEN_LINK_SPEED,
    OID_GEN_TRANSMIT_BLOCK_SIZE,
    OID_GEN_RECEIVE_BLOCK_SIZE,
    OID_GEN_VENDOR_ID,
    OID_GEN_VENDOR_DESCRIPTION,
    OID_GEN_VENDOR_DRIVER_VERSION,
    OID_GEN_CURRENT_PACKET_FILTER,
    OID_GEN_CURRENT_LOOKAHEAD,
    OID_GEN_DRIVER_VERSION,
    OID_GEN_MAXIMUM_TOTAL_SIZE,
    OID_GEN_MAC_OPTIONS,
    OID_GEN_MEDIA_CONNECT_STATUS,
    OID_GEN_PHYSICAL_MEDIUM,
    OID_802_3_PERMANENT_ADDRESS,
    OID_802_3_CURRENT_ADDRESS,
    OID_802_3_MULTICAST_LIST,
    OID_802_3_MAXIMUM_LIST_SIZE,
    OID_802_3_MAC_OPTIONS
};

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

/* ------------------------------------------------------------------------- */
/* Descriptors                                                               */
/* ------------------------------------------------------------------------- */

static nyausb_status_t rndis_declare(nyausb_function_t *fn,
                                     nyausb_desc_builder_t *builder)
{
    nyausb_rndis_t *rndis = (nyausb_rndis_t *)fn->ctx;
    const nyausb_iad_t iad = { CDC_CLASS_COMM, CDC_SUBCLASS_ACM,
                               CDC_PROTOCOL_VENDOR };
    nyausb_status_t status;

    status = nyausb_desc_declare(builder, 2u, &iad);
    if (status != NYAUSB_OK) {
        return status;
    }
    rndis->interface_string_index = 0u;
    if (rndis->config.interface_string.size > 0u) {
        status = nyausb_desc_add_string(builder, &rndis->config.interface_string,
                                        &rndis->interface_string_index);
    }
    return status;
}

static nyausb_status_t rndis_describe(nyausb_function_t *fn,
                                      nyausb_desc_builder_t *builder)
{
    nyausb_rndis_t *rndis = (nyausb_rndis_t *)fn->ctx;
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
    rndis->comm_interface = comm;
    rndis->data_interface = data;
    rndis->ep_notify = NULL;
    rndis->ep_in = NULL;
    rndis->ep_out = NULL;

    status = nyausb_desc_interface(builder, comm, 0u, CDC_CLASS_COMM,
                                   CDC_SUBCLASS_ACM, CDC_PROTOCOL_VENDOR,
                                   rndis->interface_string_index);
    if (status != NYAUSB_OK) {
        return status;
    }

    /* Header, Call Management, ACM, Union functional descriptors. */
    func_desc[0] = 5u;
    func_desc[1] = CDC_CS_INTERFACE;
    func_desc[2] = 0x00u;
    func_desc[3] = 0x10u;
    func_desc[4] = 0x01u;

    func_desc[5] = 5u;
    func_desc[6] = CDC_CS_INTERFACE;
    func_desc[7] = 0x01u;
    func_desc[8] = 0x00u;
    func_desc[9] = data;

    func_desc[10] = 4u;
    func_desc[11] = CDC_CS_INTERFACE;
    func_desc[12] = 0x02u;
    func_desc[13] = 0x00u;

    func_desc[14] = 5u;
    func_desc[15] = CDC_CS_INTERFACE;
    func_desc[16] = 0x06u;
    func_desc[17] = comm;
    func_desc[18] = data;

    status = nyausb_desc_raw_ram(builder, func_desc,
                                 (uint16_t)sizeof(func_desc));
    if (status != NYAUSB_OK) {
        return status;
    }

    memset(&spec, 0, sizeof(spec));
    spec.type = NYAUSB_EP_TYPE_INTERRUPT;
    spec.direction = NYAUSB_EP_DIR_IN;
    spec.max_packet = (uint16_t)NYAUSB_RNDIS_NOTIFY_SIZE;
    spec.interval = (rndis->config.notify_interval != 0u) ?
                    rndis->config.notify_interval : 9u;
    status = nyausb_desc_endpoint(builder, &spec, &rndis->ep_notify);
    if (status != NYAUSB_OK) {
        return status;
    }

    status = nyausb_desc_interface(builder, data, 0u, CDC_CLASS_DATA,
                                   0x00u, 0x00u,
                                   rndis->interface_string_index);
    if (status != NYAUSB_OK) {
        return status;
    }

    memset(&spec, 0, sizeof(spec));
    spec.type = NYAUSB_EP_TYPE_BULK;
    spec.direction = NYAUSB_EP_DIR_IN;
    spec.max_packet = (uint16_t)NYAUSB_RNDIS_PACKET_SIZE;
    spec.interval = 0u;
    status = nyausb_desc_endpoint(builder, &spec, &rndis->ep_in);
    if (status != NYAUSB_OK) {
        return status;
    }
    spec.direction = NYAUSB_EP_DIR_OUT;
    return nyausb_desc_endpoint(builder, &spec, &rndis->ep_out);
}

/* ------------------------------------------------------------------------- */
/* Bulk transport and notifications                                          */
/* ------------------------------------------------------------------------- */

static void rndis_arm_out(nyausb_rndis_t *rndis);
static void rndis_kick_tx(nyausb_rndis_t *rndis);
static void rndis_kick_notify(nyausb_rndis_t *rndis);
static void rndis_process_control(nyausb_rndis_t *rndis, uint16_t len);

static void rndis_arm_out(nyausb_rndis_t *rndis)
{
    uint16_t space;
    uint16_t want;

    if (rndis->active == 0u || rndis->ep_out == NULL ||
        rndis->out_busy != 0u) {
        return;
    }
    if (rndis->rx_len >= (uint16_t)NYAUSB_RNDIS_BUFFER_SIZE) {
        return;
    }
    space = (uint16_t)(NYAUSB_RNDIS_BUFFER_SIZE - rndis->rx_len);
    want = (space < (uint16_t)NYAUSB_RNDIS_PACKET_SIZE) ?
           space : (uint16_t)NYAUSB_RNDIS_PACKET_SIZE;
    if (nyausb_ep_read(rndis->ep_out, rndis->rx_buf + rndis->rx_len,
                       want, 0u) == NYAUSB_OK) {
        rndis->out_busy = 1u;
    }
}

static void rndis_kick_notify(nyausb_rndis_t *rndis)
{
    if (rndis->active == 0u || rndis->ep_notify == NULL ||
        rndis->notify_busy != 0u || rndis->notify_pending == 0u) {
        return;
    }
    wr32(&rndis->notify_buf[0], RNDIS_RESPONSE_AVAILABLE);
    wr32(&rndis->notify_buf[4], (uint32_t)NYAUSB_RNDIS_NOTIFY_SIZE);
    if (nyausb_ep_write(rndis->ep_notify, rndis->notify_buf,
                        (uint16_t)NYAUSB_RNDIS_NOTIFY_SIZE, 0u) == NYAUSB_OK) {
        rndis->notify_busy = 1u;
        rndis->notify_pending = 0u;
    }
}

static void rndis_kick_tx(nyausb_rndis_t *rndis)
{
    nyausb_status_t status;

    if (rndis->active == 0u || rndis->ep_in == NULL || rndis->tx_busy == 0u) {
        return;
    }
    if (rndis->tx_off < rndis->tx_len) {
        uint16_t n = (uint16_t)(rndis->tx_len - rndis->tx_off);
        if (n > (uint16_t)NYAUSB_RNDIS_PACKET_SIZE) {
            n = (uint16_t)NYAUSB_RNDIS_PACKET_SIZE;
        }
        status = nyausb_ep_write(rndis->ep_in,
                                 rndis->tx_buf + rndis->tx_off, n, 0u);
        if (status != NYAUSB_OK) {
            rndis->tx_busy = 0u;
            return;
        }
        rndis->tx_last_len = (uint8_t)n;
        rndis->tx_is_zlp = 0u;
    } else if (rndis->tx_need_zlp != 0u && rndis->tx_zlp_sent == 0u) {
        status = nyausb_ep_write(rndis->ep_in, NULL, 0u, 0u);
        if (status != NYAUSB_OK) {
            rndis->tx_busy = 0u;
            return;
        }
        rndis->tx_zlp_sent = 1u;
        rndis->tx_is_zlp = 1u;
        rndis->tx_last_len = 0u;
    } else {
        rndis->tx_busy = 0u;
    }
}

static void rndis_deliver_packet(nyausb_rndis_t *rndis, uint16_t len)
{
    uint32_t data_off;
    uint32_t data_len;

    if (len < (uint16_t)NYAUSB_RNDIS_HEADER_SIZE ||
        rd32(&rndis->rx_buf[0]) != RNDIS_MSG_PACKET) {
        return;
    }
    data_off = rd32(&rndis->rx_buf[8]);
    data_len = rd32(&rndis->rx_buf[12]);
    if (data_off < (uint32_t)NYAUSB_RNDIS_HEADER_SIZE ||
        data_len > (uint32_t)NYAUSB_RNDIS_FRAME_MAX ||
        data_off > (uint32_t)len ||
        data_len > (uint32_t)len - data_off) {
        return;
    }
    if (data_len > 0u && rndis->callbacks.frame_rx != NULL) {
        rndis->callbacks.frame_rx(rndis, rndis->user,
                                  rndis->rx_buf + data_off,
                                  (uint16_t)data_len);
    }
}

static void rndis_handle_out_packet(nyausb_rndis_t *rndis, uint16_t n)
{
    if (n == 0u) {
        if (rndis->rx_len != 0u) {
            /* Unexpected ZLP in the middle of an RNDIS message. */
            rndis->rx_len = 0u;
            rndis->rx_expected = 0u;
        }
        rndis_arm_out(rndis);
        return;
    }
    if ((uint32_t)rndis->rx_len + (uint32_t)n >
        (uint32_t)NYAUSB_RNDIS_BUFFER_SIZE) {
        rndis->rx_len = 0u;
        rndis->rx_expected = 0u;
        rndis_arm_out(rndis);
        return;
    }
    rndis->rx_len = (uint16_t)(rndis->rx_len + n);
    if (rndis->rx_expected == 0u && rndis->rx_len >= 8u) {
        uint32_t mlen = rd32(&rndis->rx_buf[4]);
        if (mlen < (uint32_t)NYAUSB_RNDIS_HEADER_SIZE ||
            mlen > (uint32_t)NYAUSB_RNDIS_BUFFER_SIZE) {
            rndis->rx_len = 0u;
            rndis_arm_out(rndis);
            return;
        }
        rndis->rx_expected = (uint16_t)mlen;
    }
    if (rndis->rx_expected != 0u && rndis->rx_len >= rndis->rx_expected) {
        uint16_t total = rndis->rx_expected;
        rndis->rx_len = 0u;
        rndis->rx_expected = 0u;
        rndis_deliver_packet(rndis, total);
    }
    rndis_arm_out(rndis);
}

static nyausb_status_t rndis_configured(nyausb_function_t *fn, bool configured)
{
    nyausb_rndis_t *rndis = (nyausb_rndis_t *)fn->ctx;

    rndis->active = 0u;
    rndis->out_busy = 0u;
    rndis->notify_busy = 0u;
    rndis->notify_pending = 0u;
    rndis->tx_busy = 0u;
    rndis->tx_is_zlp = 0u;
    rndis->tx_zlp_sent = 0u;
    rndis->rx_len = 0u;
    rndis->rx_expected = 0u;
    rndis->ctrl_pending = 0u;
    rndis->response_ready = 0u;
    rndis->resp_len = 0u;
    if (!configured) {
        return NYAUSB_OK;
    }
    if (rndis->ep_in == NULL || rndis->ep_out == NULL ||
        rndis->ep_notify == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    rndis->active = 1u;
    rndis_arm_out(rndis);
    return NYAUSB_OK;
}

static nyausb_status_t rndis_set_interface(nyausb_function_t *fn,
                                           uint8_t iface, uint8_t alt)
{
    nyausb_rndis_t *rndis = (nyausb_rndis_t *)fn->ctx;
    if ((iface == rndis->comm_interface || iface == rndis->data_interface) &&
        alt == 0u) {
        return NYAUSB_OK;
    }
    return NYAUSB_ERR_INVALID;
}

static void rndis_ep_complete(nyausb_function_t *fn, nyausb_ep_t *ep,
                              nyausb_status_t status, uint16_t transferred)
{
    nyausb_rndis_t *rndis = (nyausb_rndis_t *)fn->ctx;

    if (ep == rndis->ep_in) {
        if (rndis->tx_busy == 0u) {
            return;
        }
        if (status != NYAUSB_XFER_OK) {
            rndis->tx_busy = 0u;
            rndis->tx_is_zlp = 0u;
            return;
        }
        if (rndis->tx_is_zlp != 0u) {
            rndis->tx_is_zlp = 0u;
        } else {
            rndis->tx_off = (uint16_t)(rndis->tx_off + rndis->tx_last_len);
        }
        rndis_kick_tx(rndis);
    } else if (ep == rndis->ep_out) {
        rndis->out_busy = 0u;
        if (status == NYAUSB_XFER_OK) {
            rndis_handle_out_packet(rndis, transferred);
        } else if (status != NYAUSB_XFER_STALL) {
            rndis_arm_out(rndis);
        }
    } else if (ep == rndis->ep_notify) {
        rndis->notify_busy = 0u;
        if (status != NYAUSB_XFER_OK) {
            rndis->notify_pending = 0u;
        }
        rndis_kick_notify(rndis);
    }
}

static void rndis_ep_halt(nyausb_function_t *fn, nyausb_ep_t *ep, bool halted)
{
    nyausb_rndis_t *rndis = (nyausb_rndis_t *)fn->ctx;

    if (halted) {
        if (ep == rndis->ep_in) {
            rndis->tx_busy = 0u;
            rndis->tx_is_zlp = 0u;
        } else if (ep == rndis->ep_out) {
            rndis->out_busy = 0u;
            rndis->rx_len = 0u;
            rndis->rx_expected = 0u;
        } else if (ep == rndis->ep_notify) {
            rndis->notify_busy = 0u;
            rndis->notify_pending = 1u;
        }
        return;
    }
    if (ep == rndis->ep_out) {
        rndis_arm_out(rndis);
    } else if (ep == rndis->ep_notify) {
        rndis_kick_notify(rndis);
    }
}

/* ------------------------------------------------------------------------- */
/* RNDIS control messages (EP0 encapsulated commands)                        */
/* ------------------------------------------------------------------------- */

static uint8_t *rndis_resp_begin(nyausb_rndis_t *rndis, uint32_t type,
                                 uint16_t len)
{
    if (len < 8u || len > (uint16_t)sizeof(rndis->resp_buf)) {
        return NULL;
    }
    memset(rndis->resp_buf, 0, len);
    wr32(&rndis->resp_buf[0], type);
    wr32(&rndis->resp_buf[4], (uint32_t)len);
    rndis->resp_len = len;
    rndis->response_ready = 1u;
    rndis->notify_pending = 1u;
    return rndis->resp_buf;
}

static uint16_t rndis_query_data(nyausb_rndis_t *rndis, uint32_t oid,
                                 uint8_t *out, uint16_t max_len)
{
    uint16_t pos = 0u;
    uint16_t i;
    uint32_t v;
    static const char vendor_desc[] = "nyausb RNDIS";

    switch (oid) {
    case OID_GEN_SUPPORTED_LIST:
        for (i = 0u; i < (uint16_t)(sizeof(rndis_supported_oids) /
                                    sizeof(rndis_supported_oids[0])); i++) {
            if ((uint16_t)(pos + 4u) > max_len) {
                return 0u;
            }
            wr32(out + pos, rndis_supported_oids[i]);
            pos = (uint16_t)(pos + 4u);
        }
        return pos;
    case OID_GEN_HARDWARE_STATUS:
    case OID_GEN_MEDIA_SUPPORTED:
    case OID_GEN_MEDIA_IN_USE:
    case OID_GEN_PHYSICAL_MEDIUM:
    case OID_GEN_MAC_OPTIONS:
    case OID_802_3_MAC_OPTIONS:
        v = 0u;
        wr32(out, v);
        return 4u;
    case OID_GEN_MAXIMUM_LOOKAHEAD:
    case OID_GEN_CURRENT_LOOKAHEAD:
    case OID_GEN_MAXIMUM_FRAME_SIZE:
    case OID_GEN_TRANSMIT_BLOCK_SIZE:
    case OID_GEN_RECEIVE_BLOCK_SIZE:
        v = (uint32_t)NYAUSB_RNDIS_FRAME_MAX;
        wr32(out, v);
        return 4u;
    case OID_GEN_LINK_SPEED:
        wr32(out, 100000000u); /* 100 Mbit/s */
        return 4u;
    case OID_GEN_VENDOR_ID:
        wr32(out, 0x00001209u);
        return 4u;
    case OID_GEN_VENDOR_DESCRIPTION:
        if ((uint16_t)sizeof(vendor_desc) > max_len) {
            return 0u;
        }
        memcpy(out, vendor_desc, sizeof(vendor_desc));
        return (uint16_t)sizeof(vendor_desc);
    case OID_GEN_VENDOR_DRIVER_VERSION:
    case OID_GEN_DRIVER_VERSION:
        wr32(out, 0x00010000u);
        return 4u;
    case OID_GEN_CURRENT_PACKET_FILTER:
        wr32(out, rndis->packet_filter);
        return 4u;
    case OID_GEN_MAXIMUM_TOTAL_SIZE:
        wr32(out, (uint32_t)(NYAUSB_RNDIS_HEADER_SIZE +
                             NYAUSB_RNDIS_FRAME_MAX));
        return 4u;
    case OID_GEN_MEDIA_CONNECT_STATUS:
        wr32(out, (rndis->link_up != 0u) ? 0u : 1u);
        return 4u;
    case OID_802_3_PERMANENT_ADDRESS:
    case OID_802_3_CURRENT_ADDRESS:
        memcpy(out, rndis->config.mac, 6u);
        return 6u;
    case OID_802_3_MULTICAST_LIST:
        return 0u;
    case OID_802_3_MAXIMUM_LIST_SIZE:
        wr32(out, 32u);
        return 4u;
    default:
        return 0xFFFFu; /* not supported */
    }
}

static void rndis_handle_initialize(nyausb_rndis_t *rndis,
                                    const uint8_t *msg, uint16_t len)
{
    uint8_t *r;
    uint32_t request_id;

    if (len < 24u) {
        return;
    }
    request_id = rd32(msg + 8);
    r = rndis_resp_begin(rndis, RNDIS_MSG_COMPLETION | RNDIS_MSG_INITIALIZE,
                         52u);
    if (r == NULL) {
        return;
    }
    wr32(r + 8, request_id);
    wr32(r + 12, RNDIS_STATUS_SUCCESS);
    wr32(r + 16, 1u); /* MajorVersion */
    wr32(r + 20, 0u); /* MinorVersion */
    wr32(r + 24, 0x00000001u); /* DeviceFlags: connectionless */
    wr32(r + 28, 0u); /* Medium: 802.3 */
    wr32(r + 32, 1u); /* MaxPacketsPerTransfer */
    wr32(r + 36, rndis->max_transfer_size);
    wr32(r + 40, 0u); /* PacketAlignmentFactor */
    wr32(r + 44, 0u); /* AFListOffset */
    wr32(r + 48, 0u); /* AFListSize */
}

static void rndis_handle_query(nyausb_rndis_t *rndis,
                               const uint8_t *msg, uint16_t len)
{
    uint8_t *r;
    uint32_t request_id;
    uint32_t oid;
    uint16_t data_len;
    uint16_t total;

    if (len < 28u) {
        return;
    }
    request_id = rd32(msg + 8);
    oid = rd32(msg + 12);
    data_len = rndis_query_data(rndis, oid, &rndis->resp_buf[28],
                                (uint16_t)(sizeof(rndis->resp_buf) - 28u));
    if (data_len == 0xFFFFu) {
        total = 28u;
        r = rndis_resp_begin(rndis, RNDIS_MSG_COMPLETION | RNDIS_MSG_QUERY,
                             total);
        if (r == NULL) {
            return;
        }
        wr32(r + 8, request_id);
        wr32(r + 12, RNDIS_STATUS_NOT_SUPPORTED);
        wr32(r + 16, 0u);
        wr32(r + 20, 0u);
        wr32(r + 24, 0u);
        return;
    }
    total = (uint16_t)(28u + data_len);
    /* rndis_resp_begin zeroes the buffer, so preserve query data. */
    {
        uint8_t tmp[NYAUSB_RNDIS_CTRL_BUFFER_SIZE];
        if (data_len > 0u) {
            memcpy(tmp, &rndis->resp_buf[28], data_len);
        }
        r = rndis_resp_begin(rndis, RNDIS_MSG_COMPLETION | RNDIS_MSG_QUERY,
                             total);
        if (r == NULL) {
            return;
        }
        if (data_len > 0u) {
            memcpy(r + 28, tmp, data_len);
        }
    }
    wr32(r + 8, request_id);
    wr32(r + 12, RNDIS_STATUS_SUCCESS);
    wr32(r + 16, (uint32_t)data_len);
    wr32(r + 20, (data_len > 0u) ? 28u : 0u);
    wr32(r + 24, 0u);
}

static void rndis_handle_set(nyausb_rndis_t *rndis,
                             const uint8_t *msg, uint16_t len)
{
    uint8_t *r;
    uint32_t request_id = 0u;
    uint32_t oid;
    uint32_t info_len;
    uint32_t info_off;

    if (len < 28u) {
        return;
    }
    request_id = rd32(msg + 8);
    oid = rd32(msg + 12);
    info_len = rd32(msg + 16);
    info_off = rd32(msg + 20);
    if (info_off <= (uint32_t)len && info_len <= (uint32_t)len - info_off) {
        if (oid == OID_GEN_CURRENT_PACKET_FILTER && info_len >= 4u) {
            rndis->packet_filter = rd32(msg + info_off);
        }
    }
    r = rndis_resp_begin(rndis, RNDIS_MSG_COMPLETION | RNDIS_MSG_SET, 16u);
    if (r == NULL) {
        return;
    }
    wr32(r + 8, request_id);
    wr32(r + 12, RNDIS_STATUS_SUCCESS);
}

static void rndis_process_control(nyausb_rndis_t *rndis, uint16_t len)
{
    const uint8_t *msg = rndis->ctrl_buf;
    uint32_t type;
    uint32_t mlen;

    if (len < 8u) {
        return;
    }
    type = rd32(msg);
    mlen = rd32(msg + 4);
    if (mlen < 8u || mlen > (uint32_t)len) {
        return;
    }
    switch (type) {
    case RNDIS_MSG_INITIALIZE:
        rndis_handle_initialize(rndis, msg, (uint16_t)mlen);
        break;
    case RNDIS_MSG_HALT:
        rndis->packet_filter = 0u;
        break;
    case RNDIS_MSG_QUERY:
        rndis_handle_query(rndis, msg, (uint16_t)mlen);
        break;
    case RNDIS_MSG_SET:
        rndis_handle_set(rndis, msg, (uint16_t)mlen);
        break;
    case RNDIS_MSG_RESET:
        {
            uint8_t *r = rndis_resp_begin(rndis,
                RNDIS_MSG_COMPLETION | RNDIS_MSG_RESET, 24u);
            if (r != NULL) {
                rndis->packet_filter = 0u;
                wr32(r + 8, RNDIS_STATUS_SUCCESS);
                wr32(r + 12, 0u); /* AddressingReset */
                wr32(r + 16, 0u);
                wr32(r + 20, 0u);
            }
        }
        break;
    case RNDIS_MSG_KEEPALIVE:
        if (mlen >= 12u) {
            uint8_t *r = rndis_resp_begin(rndis,
                RNDIS_MSG_COMPLETION | RNDIS_MSG_KEEPALIVE, 16u);
            if (r != NULL) {
                wr32(r + 8, rd32(msg + 8));
                wr32(r + 12, RNDIS_STATUS_SUCCESS);
            }
        }
        break;
    default:
        break;
    }
    rndis_kick_notify(rndis);
}

/* ------------------------------------------------------------------------- */
/* Control requests                                                          */
/* ------------------------------------------------------------------------- */

static nyausb_status_t rndis_control(nyausb_function_t *fn,
                                     nyausb_control_t *ctl)
{
    nyausb_rndis_t *rndis = (nyausb_rndis_t *)fn->ctx;
    const nyausb_setup_t *s = &ctl->setup;

    if ((s->bmRequestType & NYAUSB_REQ_TYPE_MASK) !=
            NYAUSB_REQ_TYPE_CLASS ||
        (s->bmRequestType & NYAUSB_REQ_RECIP_MASK) !=
            NYAUSB_REQ_RECIP_INTERFACE) {
        return NYAUSB_ERR_INVALID;
    }
    if ((s->wIndex & 0xFF00u) != 0u ||
        (uint8_t)(s->wIndex & 0xFFu) != rndis->comm_interface ||
        s->wValue != 0u) {
        return NYAUSB_ERR_INVALID;
    }
    if (s->bRequest == CDC_REQ_SEND_ENCAPSULATED) {
        if (nyausb_ctl_is_in(ctl) || s->wLength == 0u ||
            s->wLength > (uint16_t)sizeof(rndis->ctrl_buf)) {
            return NYAUSB_ERR_INVALID;
        }
        rndis->ctrl_pending = 1u;
        return nyausb_ctl_receive(ctl, rndis->ctrl_buf,
                                  (uint16_t)sizeof(rndis->ctrl_buf));
    }
    if (s->bRequest == CDC_REQ_GET_ENCAPSULATED) {
        if (!nyausb_ctl_is_in(ctl) || rndis->response_ready == 0u ||
            rndis->resp_len == 0u) {
            return NYAUSB_ERR_INVALID;
        }
        rndis->response_ready = 0u;
        return nyausb_ctl_reply_ram(ctl, rndis->resp_buf, rndis->resp_len);
    }
    return NYAUSB_ERR_INVALID;
}

static nyausb_status_t rndis_control_data(nyausb_function_t *fn,
                                          nyausb_control_t *ctl,
                                          const uint8_t *data, uint16_t len)
{
    nyausb_rndis_t *rndis = (nyausb_rndis_t *)fn->ctx;
    (void)ctl;

    if (rndis->ctrl_pending == 0u || data == NULL || len == 0u ||
        len > (uint16_t)sizeof(rndis->ctrl_buf)) {
        rndis->ctrl_pending = 0u;
        return NYAUSB_ERR_INVALID;
    }
    rndis->ctrl_pending = 0u;
    if (data != rndis->ctrl_buf) {
        memcpy(rndis->ctrl_buf, data, len);
    }
    rndis_process_control(rndis, len);
    return NYAUSB_OK;
}

static const nyausb_function_ops_t rndis_ops = {
    rndis_declare, rndis_describe, rndis_control, rndis_control_data,
    rndis_configured, rndis_set_interface, rndis_ep_complete, rndis_ep_halt,
    NULL, NULL, NULL
};

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

void nyausb_rndis_config_defaults(nyausb_rndis_config_t *config)
{
    if (config == NULL) {
        return;
    }
    memset(config, 0, sizeof(*config));
    config->notify_interval = 9u;
    config->max_transfer_size = (uint32_t)NYAUSB_RNDIS_BUFFER_SIZE;
}

void nyausb_rndis_init(nyausb_rndis_t *rndis, void *user,
                       const nyausb_rndis_config_t *config)
{
    if (rndis == NULL) {
        return;
    }
    memset(rndis, 0, sizeof(*rndis));
    rndis->function.ops = &rndis_ops;
    rndis->function.ctx = rndis;
    rndis->user = user;
    if (config != NULL) {
        rndis->config = *config;
    } else {
        nyausb_rndis_config_defaults(&rndis->config);
    }
    rndis->max_transfer_size = (rndis->config.max_transfer_size != 0u) ?
        rndis->config.max_transfer_size : (uint32_t)NYAUSB_RNDIS_BUFFER_SIZE;
    rndis->link_up = 1u;
    rndis->comm_interface = 0xFFu;
    rndis->data_interface = 0xFFu;
}

nyausb_status_t nyausb_rndis_send(nyausb_rndis_t *rndis,
                                   const void *frame, uint16_t len)
{
    uint16_t total;
    const uint8_t *src = (const uint8_t *)frame;

    if (rndis == NULL || frame == NULL || len < 14u ||
        len > (uint16_t)NYAUSB_RNDIS_FRAME_MAX ||
        (uint32_t)len + (uint32_t)NYAUSB_RNDIS_HEADER_SIZE >
            (uint32_t)NYAUSB_RNDIS_BUFFER_SIZE) {
        return NYAUSB_ERR_INVALID;
    }
    if (rndis->active == 0u || rndis->ep_in == NULL) {
        return NYAUSB_ERR_STATE;
    }
    if (rndis->tx_busy != 0u) {
        return NYAUSB_ERR_BUSY;
    }
    total = (uint16_t)((uint16_t)NYAUSB_RNDIS_HEADER_SIZE + len);
    memset(rndis->tx_buf, 0, NYAUSB_RNDIS_HEADER_SIZE);
    wr32(&rndis->tx_buf[0], RNDIS_MSG_PACKET);
    wr32(&rndis->tx_buf[4], (uint32_t)total);
    wr32(&rndis->tx_buf[8], (uint32_t)NYAUSB_RNDIS_HEADER_SIZE);
    wr32(&rndis->tx_buf[12], (uint32_t)len);
    memcpy(&rndis->tx_buf[NYAUSB_RNDIS_HEADER_SIZE], src, len);
    rndis->tx_len = total;
    rndis->tx_off = 0u;
    rndis->tx_last_len = 0u;
    rndis->tx_need_zlp = ((total % (uint16_t)NYAUSB_RNDIS_PACKET_SIZE) == 0u) ?
                         1u : 0u;
    rndis->tx_zlp_sent = 0u;
    rndis->tx_is_zlp = 0u;
    rndis->tx_busy = 1u;
    rndis_kick_tx(rndis);
    if (rndis->tx_busy == 0u) {
        return NYAUSB_ERR_IO;
    }
    return NYAUSB_OK;
}

bool nyausb_rndis_is_configured(const nyausb_rndis_t *rndis)
{
    return rndis != NULL && rndis->active != 0u;
}

bool nyausb_rndis_tx_busy(const nyausb_rndis_t *rndis)
{
    return rndis != NULL && rndis->tx_busy != 0u;
}
