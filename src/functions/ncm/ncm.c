/* nyausb - portable CDC-NCM (Network Control Model) USB Ethernet function. */
#include <stddef.h>
#include <string.h>

#include "nyausb/ncm.h"

/* CDC class codes. */
#define CDC_CLASS_COMM 0x02u
#define CDC_SUBCLASS_NCM 0x0Du
#define CDC_PROTOCOL_NONE 0x00u
#define CDC_CLASS_DATA 0x0Au
#define CDC_DATA_PROTOCOL_NTB 0x01u
#define CDC_CS_INTERFACE 0x24u
#define CDC_SUBTYPE_HEADER 0x00u
#define CDC_SUBTYPE_UNION 0x06u
#define CDC_SUBTYPE_ETHERNET 0x0Fu
#define CDC_SUBTYPE_NCM 0x1Au
#define CDC_BCD_VERSION_110 0x0110u
#define CDC_NCM_VERSION_100 0x0100u

/* NCM class-specific requests. */
#define NCM_REQ_SET_ETHERNET_PACKET_FILTER 0x43u
#define NCM_REQ_GET_NTB_PARAMETERS 0x80u
#define NCM_REQ_GET_NTB_INPUT_SIZE 0x85u
#define NCM_REQ_SET_NTB_INPUT_SIZE 0x86u

/* NCM notifications (sent on the interrupt IN endpoint). */
#define NCM_NOTIFY_NETWORK_CONNECTION 0x00u
#define NCM_NOTIFY_SPEED_CHANGE 0x2Au

/* NCM functional descriptor bmNetworkCapabilities. */
#define NCM_CAP_ETH_FILTER 0x01u
#define NCM_CAP_NTB_INPUT_SIZE 0x20u
#define NCM_CAPS (NCM_CAP_ETH_FILTER | NCM_CAP_NTB_INPUT_SIZE)

/* NCM Transfer Block (16-bit) constants. */
#define NTH16_SIGNATURE 0x484D434Eu       /* "NCMH" */
#define NDP16_SIGNATURE_NOCRC 0x304D434Eu /* "NCM0" */
#define NDP16_SIGNATURE_CRC 0x314D434Eu   /* "NCM1" */
#define NCM_NTH16_SIZE 12u
#define NCM_NDP16_HEADER_SIZE 8u
#define NCM_DPE16_SIZE 4u
#define NCM_MIN_NTB_SIZE 28u  /* NTH16 + NDP16 + one entry + terminator */
#define NCM_MIN_FRAME_SIZE 14u
#define NCM_ALIGNMENT 4u
#define NCM_MIN_NTB_INPUT_SIZE 2048u
#define NCM_MAX_NTB_INPUT_SIZE 65535u

#define NCM_DEFAULT_DATAGRAMS 6u
#define NCM_DEFAULT_NOTIFY_INTERVAL 32u
#define NCM_DEFAULT_LINK_BITRATE 100000000u
#define NCM_MAX_PACKET_SIZE 64u

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

/* ------------------------------------------------------------------------- */
/* Descriptors                                                               */
/* ------------------------------------------------------------------------- */

static nyausb_status_t ncm_declare(nyausb_function_t *fn,
                                   nyausb_desc_builder_t *builder)
{
    nyausb_ncm_t *ncm = (nyausb_ncm_t *)fn->ctx;
    const nyausb_iad_t iad = { CDC_CLASS_COMM, CDC_SUBCLASS_NCM,
                               CDC_PROTOCOL_NONE };
    nyausb_rom_t mac_rom;
    nyausb_status_t status;

    status = nyausb_desc_declare(builder, 2u, &iad);
    if (status != NYAUSB_OK) {
        return status;
    }
    ncm->interface_string_index = 0u;
    if (ncm->config.interface_string.size > 0u) {
        status = nyausb_desc_add_string(builder,
                                        &ncm->config.interface_string,
                                        &ncm->interface_string_index);
        if (status != NYAUSB_OK) {
            return status;
        }
    }
    mac_rom = nyausb_rom_ram(ncm->mac_string, (uint16_t)sizeof(ncm->mac_string));
    return nyausb_desc_add_string(builder, &mac_rom, &ncm->mac_string_index);
}

static nyausb_status_t ncm_describe(nyausb_function_t *fn,
                                    nyausb_desc_builder_t *builder)
{
    nyausb_ncm_t *ncm = (nyausb_ncm_t *)fn->ctx;
    uint8_t comm;
    uint8_t data;
    uint8_t ncm_func[6];
    uint8_t ethe_func[13];
    uint8_t cs[10]; /* header (5) + union (5) functional descriptors */
    uint8_t interval;
    nyausb_ep_spec_t spec;
    nyausb_status_t status;

    comm = nyausb_function_interface(fn, 0u);
    data = nyausb_function_interface(fn, 1u);
    if (comm == 0xFFu || data == 0xFFu) {
        return NYAUSB_ERR_INVALID;
    }
    ncm->comm_interface = comm;
    ncm->data_interface = data;
    ncm->ep_notify = NULL;
    ncm->ep_in = NULL;
    ncm->ep_out = NULL;

    status = nyausb_desc_interface(builder, comm, 0u, CDC_CLASS_COMM,
                                   CDC_SUBCLASS_NCM, CDC_PROTOCOL_NONE,
                                   ncm->interface_string_index);
    if (status != NYAUSB_OK) {
        return status;
    }

    /* Header functional descriptor (bcdCDC 1.10). */
    cs[0] = 5u;
    cs[1] = CDC_CS_INTERFACE;
    cs[2] = CDC_SUBTYPE_HEADER;
    cs[3] = (uint8_t)(CDC_BCD_VERSION_110 & 0xFFu);
    cs[4] = (uint8_t)(CDC_BCD_VERSION_110 >> 8);
    /* Union functional descriptor: master comm interface, slave data. */
    cs[5] = 5u;
    cs[6] = CDC_CS_INTERFACE;
    cs[7] = CDC_SUBTYPE_UNION;
    cs[8] = comm;
    cs[9] = data;
    /* Ethernet networking functional descriptor (wMaxSegmentSize 1514). */
    memset(ethe_func, 0, sizeof(ethe_func));
    ethe_func[0] = 13u;
    ethe_func[1] = CDC_CS_INTERFACE;
    ethe_func[2] = CDC_SUBTYPE_ETHERNET;
    ethe_func[3] = ncm->mac_string_index;
    ethe_func[8] = 0xEAu;
    ethe_func[9] = 0x05u;
    /* NCM functional descriptor (bcdNcmVersion 1.00, capabilities). */
    ncm_func[0] = 6u;
    ncm_func[1] = CDC_CS_INTERFACE;
    ncm_func[2] = CDC_SUBTYPE_NCM;
    ncm_func[3] = (uint8_t)(CDC_NCM_VERSION_100 & 0xFFu);
    ncm_func[4] = (uint8_t)(CDC_NCM_VERSION_100 >> 8);
    ncm_func[5] = NCM_CAPS;

    status = nyausb_desc_raw_ram(builder, cs, (uint16_t)sizeof(cs));
    if (status == NYAUSB_OK) {
        status = nyausb_desc_raw_ram(builder, ethe_func,
                                     (uint16_t)sizeof(ethe_func));
    }
    if (status == NYAUSB_OK) {
        status = nyausb_desc_raw_ram(builder, ncm_func,
                                     (uint16_t)sizeof(ncm_func));
    }
    if (status != NYAUSB_OK) {
        return status;
    }

    interval = ncm->config.notify_interval;
    if (interval == 0u) {
        interval = NCM_DEFAULT_NOTIFY_INTERVAL;
    }
    memset(&spec, 0, sizeof(spec));
    spec.type = NYAUSB_EP_TYPE_INTERRUPT;
    spec.direction = NYAUSB_EP_DIR_IN;
    spec.max_packet = (uint16_t)NYAUSB_NCM_NOTIFY_SIZE;
    spec.interval = interval;
    status = nyausb_desc_endpoint(builder, &spec, &ncm->ep_notify);
    if (status != NYAUSB_OK) {
        return status;
    }

    /* Data interface alternate setting 0: no endpoints (idle). */
    status = nyausb_desc_interface(builder, data, 0u, CDC_CLASS_DATA, 0x00u,
                                   CDC_DATA_PROTOCOL_NTB,
                                   ncm->interface_string_index);
    if (status != NYAUSB_OK) {
        return status;
    }
    /* Data interface alternate setting 1: bulk IN/OUT. */
    status = nyausb_desc_interface(builder, data, 1u, CDC_CLASS_DATA, 0x00u,
                                   CDC_DATA_PROTOCOL_NTB,
                                   ncm->interface_string_index);
    if (status != NYAUSB_OK) {
        return status;
    }
    memset(&spec, 0, sizeof(spec));
    spec.type = NYAUSB_EP_TYPE_BULK;
    spec.direction = NYAUSB_EP_DIR_IN;
    spec.max_packet = NCM_MAX_PACKET_SIZE;
    status = nyausb_desc_endpoint(builder, &spec, &ncm->ep_in);
    if (status != NYAUSB_OK) {
        return status;
    }
    spec.direction = NYAUSB_EP_DIR_OUT;
    return nyausb_desc_endpoint(builder, &spec, &ncm->ep_out);
}

/* ------------------------------------------------------------------------- */
/* Notifications (interrupt IN)                                              */
/* ------------------------------------------------------------------------- */

static void ncm_kick_notify(nyausb_ncm_t *ncm)
{
    nyausb_status_t status;
    uint32_t bitrate;

    if (ncm->active == 0u || ncm->data_active == 0u ||
        ncm->ep_notify == NULL || ncm->notify_busy != 0u) {
        return;
    }
    if (ncm->notify_speed_pending != 0u) {
        bitrate = (ncm->config.link_bitrate != 0u) ? ncm->config.link_bitrate
                                                    : NCM_DEFAULT_LINK_BITRATE;
        memset(ncm->notify_buf, 0, NYAUSB_NCM_NOTIFY_SIZE);
        ncm->notify_buf[0] = 0xA1u; /* class, interface, IN */
        ncm->notify_buf[1] = NCM_NOTIFY_SPEED_CHANGE;
        ncm->notify_buf[4] = ncm->comm_interface;
        ncm->notify_buf[6] = 8u;    /* wLength: downlink + uplink */
        wr32(&ncm->notify_buf[8], bitrate);
        wr32(&ncm->notify_buf[12], bitrate);
        status = nyausb_ep_write(ncm->ep_notify, ncm->notify_buf,
                                 (uint16_t)NYAUSB_NCM_NOTIFY_SIZE, 0u);
        if (status == NYAUSB_OK) {
            ncm->notify_busy = 1u;
            ncm->notify_speed_pending = 0u;
        }
        return;
    }
    if (ncm->notify_link_pending != 0u) {
        memset(ncm->notify_buf, 0, 8u);
        ncm->notify_buf[0] = 0xA1u;
        ncm->notify_buf[1] = NCM_NOTIFY_NETWORK_CONNECTION;
        ncm->notify_buf[2] = (ncm->notify_link_value != 0u) ? 1u : 0u;
        ncm->notify_buf[4] = ncm->comm_interface;
        status = nyausb_ep_write(ncm->ep_notify, ncm->notify_buf, 8u, 0u);
        if (status == NYAUSB_OK) {
            ncm->notify_busy = 1u;
            ncm->notify_link_pending = 0u;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Receive path: host -> device NTB16 -> Ethernet frames                     */
/* ------------------------------------------------------------------------- */

static void ncm_arm_rx(nyausb_ncm_t *ncm)
{
    if (ncm->active == 0u || ncm->data_active == 0u ||
        ncm->ep_out == NULL || ncm->rx_armed != 0u) {
        return;
    }
    if (nyausb_ep_read(ncm->ep_out, ncm->rx_buf,
                       (uint16_t)NYAUSB_NCM_OUT_NTB_MAX, 0u) == NYAUSB_OK) {
        ncm->rx_armed = 1u;
    }
}

static void ncm_process_rx(nyausb_ncm_t *ncm, uint16_t len)
{
    const uint8_t *b = ncm->rx_buf;
    uint32_t block_len;
    uint32_t ntb_len;
    uint32_t ndp_index;
    uint32_t ndp_len;
    uint32_t ndp_end;
    uint32_t entries;
    uint32_t count = 0u;
    uint32_t i;
    bool terminated = false;

    if (len < NCM_MIN_NTB_SIZE || rd32(b) != NTH16_SIGNATURE ||
        rd16(&b[4]) != NCM_NTH16_SIZE) {
        ncm->rx_ntb_errors++;
        return;
    }
    block_len = rd16(&b[8]);
    ntb_len = (block_len != 0u) ? block_len : (uint32_t)len;
    if (ntb_len < NCM_MIN_NTB_SIZE || ntb_len > (uint32_t)len ||
        ntb_len > (uint32_t)NYAUSB_NCM_OUT_NTB_MAX) {
        ncm->rx_ntb_errors++;
        return;
    }
    ndp_index = rd16(&b[10]);
    if (ndp_index < NCM_NTH16_SIZE ||
        ndp_index > ntb_len - (NCM_NDP16_HEADER_SIZE + 2u * NCM_DPE16_SIZE)) {
        ncm->rx_ntb_errors++;
        return;
    }
    {
        uint32_t sig = rd32(&b[ndp_index]);
        if (sig != NDP16_SIGNATURE_NOCRC && sig != NDP16_SIGNATURE_CRC) {
            ncm->rx_ntb_errors++;
            return;
        }
    }
    ndp_len = rd16(&b[ndp_index + 4u]);
    if (rd16(&b[ndp_index + 6u]) != 0u || ndp_len < 16u ||
        ((ndp_len - NCM_NDP16_HEADER_SIZE) % NCM_DPE16_SIZE) != 0u ||
        ndp_index + ndp_len > ntb_len) {
        ncm->rx_ntb_errors++;
        return;
    }
    ndp_end = ndp_index + ndp_len;
    entries = (ndp_len - NCM_NDP16_HEADER_SIZE) / NCM_DPE16_SIZE;
    if (entries < 2u) {
        ncm->rx_ntb_errors++;
        return;
    }

    /* Validate all datagram descriptors (including the terminator). */
    for (i = 0u; i < entries; i++) {
        uint32_t e = ndp_index + NCM_NDP16_HEADER_SIZE + i * NCM_DPE16_SIZE;
        uint32_t di = rd16(&b[e]);
        uint32_t dl = rd16(&b[e + 2u]);

        if (di == 0u && dl == 0u) {
            terminated = true;
            break;
        }
        if (di == 0u || dl == 0u || i == entries - 1u) {
            ncm->rx_ntb_errors++;
            return;
        }
        if (dl < NCM_MIN_FRAME_SIZE || dl > (uint32_t)NYAUSB_NCM_FRAME_MAX ||
            di < NCM_NTH16_SIZE || di + dl > ntb_len) {
            ncm->rx_ntb_errors++;
            return;
        }
        /* Datagram must not overlap the NDP area. */
        if (!(di + dl <= ndp_index || di >= ndp_end)) {
            ncm->rx_ntb_errors++;
            return;
        }
        count++;
    }
    if (!terminated || count == 0u) {
        ncm->rx_ntb_errors++;
        return;
    }
    if (ncm->callbacks.frame_rx == NULL) {
        return;
    }
    for (i = 0u; i < count; i++) {
        uint32_t e = ndp_index + NCM_NDP16_HEADER_SIZE + i * NCM_DPE16_SIZE;
        uint32_t di = rd16(&b[e]);
        uint32_t dl = rd16(&b[e + 2u]);
        ncm->rx_frames++;
        ncm->callbacks.frame_rx(ncm, ncm->user, &b[di], (uint16_t)dl);
    }
}

/* ------------------------------------------------------------------------- */
/* Control requests                                                          */
/* ------------------------------------------------------------------------- */

static void ncm_fill_ntb_parameters(nyausb_ncm_t *ncm)
{
    uint8_t *r = ncm->reply_buf;

    memset(r, 0, NYAUSB_NCM_REPLY_SIZE);
    wr16(&r[0], 28u);                 /* wLength */
    wr16(&r[2], 0x0001u);             /* bmNtbFormatsSupported: NTB16 */
    wr32(&r[4], (uint32_t)NYAUSB_NCM_IN_NTB_MAX);
    wr16(&r[8], 4u);                  /* wNdpInDivisor */
    wr16(&r[10], 2u);                 /* wNdpInPayloadRemainder */
    wr16(&r[12], NCM_ALIGNMENT);      /* wNdpInAlignment */
    wr16(&r[14], 0u);                 /* wReserved */
    wr32(&r[16], (uint32_t)NYAUSB_NCM_OUT_NTB_MAX);
    wr16(&r[20], 4u);                 /* wNdpOutDivisor */
    wr16(&r[22], 0u);                 /* wNdpOutPayloadRemainder */
    wr16(&r[24], NCM_ALIGNMENT);      /* wNdpOutAlignment */
    wr16(&r[26], ncm->max_datagrams); /* wNtbOutMaxDatagrams */
}

static nyausb_status_t ncm_process_control(nyausb_ncm_t *ncm,
                                           nyausb_control_t *ctl)
{
    const nyausb_setup_t *s = &ctl->setup;
    bool is_in = nyausb_ctl_is_in(ctl);

    if ((s->bmRequestType & NYAUSB_REQ_TYPE_MASK) != NYAUSB_REQ_TYPE_CLASS ||
        (s->bmRequestType & NYAUSB_REQ_RECIP_MASK) !=
            NYAUSB_REQ_RECIP_INTERFACE ||
        (s->wIndex & 0xFF00u) != 0u ||
        (uint8_t)(s->wIndex & 0xFFu) != ncm->comm_interface) {
        return NYAUSB_ERR_INVALID;
    }
    switch (s->bRequest) {
    case NCM_REQ_GET_NTB_PARAMETERS:
        if (!is_in) {
            return NYAUSB_ERR_INVALID;
        }
        ncm_fill_ntb_parameters(ncm);
        return nyausb_ctl_reply_ram(ctl, ncm->reply_buf, 28u);
    case NCM_REQ_GET_NTB_INPUT_SIZE:
        if (!is_in || s->wLength < 4u) {
            return NYAUSB_ERR_INVALID;
        }
        {
            uint16_t reply_len = 4u;
            if (s->wLength >= 8u &&
                (NCM_CAPS & NCM_CAP_NTB_INPUT_SIZE) != 0u) {
                reply_len = 8u;
            }
            memset(ncm->reply_buf, 0, 8u);
            wr32(&ncm->reply_buf[0], (uint32_t)ncm->xmit_max_ntb_size);
            wr16(&ncm->reply_buf[4], ncm->xmit_max_datagrams);
            return nyausb_ctl_reply_ram(ctl, ncm->reply_buf, reply_len);
        }
    case NCM_REQ_SET_NTB_INPUT_SIZE:
        if (is_in || (s->wLength != 4u && s->wLength != 8u) ||
            s->wLength > (uint16_t)sizeof(ncm->ctrl_buf)) {
            return NYAUSB_ERR_INVALID;
        }
        ncm->ctrl_pending = 1u;
        return nyausb_ctl_receive(ctl, ncm->ctrl_buf,
                                  (uint16_t)sizeof(ncm->ctrl_buf));
    case NCM_REQ_SET_ETHERNET_PACKET_FILTER:
        if (is_in || s->wLength != 0u) {
            return NYAUSB_ERR_INVALID;
        }
        ncm->packet_filter = s->wValue;
        return NYAUSB_OK;
    default:
        return NYAUSB_ERR_INVALID;
    }
}

static nyausb_status_t ncm_control(nyausb_function_t *fn,
                                   nyausb_control_t *ctl)
{
    return ncm_process_control((nyausb_ncm_t *)fn->ctx, ctl);
}

static nyausb_status_t ncm_control_data(nyausb_function_t *fn,
                                        nyausb_control_t *ctl,
                                        const uint8_t *data, uint16_t len)
{
    nyausb_ncm_t *ncm = (nyausb_ncm_t *)fn->ctx;
    uint16_t expected = ctl->setup.wLength;
    uint32_t requested;

    if (ncm->ctrl_pending == 0u || data == NULL ||
        (expected != 4u && expected != 8u) || len != expected ||
        len > (uint16_t)sizeof(ncm->ctrl_buf)) {
        ncm->ctrl_pending = 0u;
        return NYAUSB_ERR_INVALID;
    }
    ncm->ctrl_pending = 0u;
    if (data != ncm->ctrl_buf) {
        memcpy(ncm->ctrl_buf, data, len);
    }
    requested = rd32(ncm->ctrl_buf);
    if (requested < NCM_MIN_NTB_INPUT_SIZE ||
        requested > NCM_MAX_NTB_INPUT_SIZE) {
        return NYAUSB_ERR_INVALID;
    }
    ncm->xmit_max_ntb_size = (uint16_t)((requested > (uint32_t)NYAUSB_NCM_IN_NTB_MAX)
                                            ? (uint32_t)NYAUSB_NCM_IN_NTB_MAX
                                            : requested);
    if (len >= 8u) {
        uint16_t datagrams = rd16(&ncm->ctrl_buf[4]);
        if (datagrams == 0u || datagrams > ncm->max_datagrams) {
            datagrams = ncm->max_datagrams;
        }
        ncm->xmit_max_datagrams = datagrams;
    } else {
        ncm->xmit_max_datagrams = ncm->max_datagrams;
    }
    return NYAUSB_OK;
}

/* ------------------------------------------------------------------------- */
/* Function lifecycle                                                        */
/* ------------------------------------------------------------------------- */

static nyausb_status_t ncm_configured(nyausb_function_t *fn, bool configured)
{
    nyausb_ncm_t *ncm = (nyausb_ncm_t *)fn->ctx;

    ncm->active = configured ? 1u : 0u;
    ncm->data_active = 0u;
    ncm->ctrl_pending = 0u;
    ncm->rx_armed = 0u;
    ncm->tx_busy = 0u;
    ncm->tx_need_zlp = 0u;
    ncm->tx_zlp_sent = 0u;
    ncm->tx_sending_zlp = 0u;
    ncm->notify_busy = 0u;
    ncm->notify_speed_pending = 0u;
    ncm->notify_link_pending = 0u;
    ncm->xmit_max_ntb_size = (uint16_t)NYAUSB_NCM_IN_NTB_MAX;
    ncm->xmit_max_datagrams = ncm->max_datagrams;
    ncm->tx_sequence = 0u;
    return NYAUSB_OK;
}

static nyausb_status_t ncm_set_interface(nyausb_function_t *fn,
                                         uint8_t iface, uint8_t alt)
{
    nyausb_ncm_t *ncm = (nyausb_ncm_t *)fn->ctx;

    if (iface == ncm->comm_interface) {
        return (alt == 0u) ? NYAUSB_OK : NYAUSB_ERR_INVALID;
    }
    if (iface != ncm->data_interface) {
        return NYAUSB_ERR_INVALID;
    }
    if (alt > 1u) {
        return NYAUSB_ERR_INVALID;
    }
    if (alt == 1u) {
        ncm->data_active = 1u;
        ncm->rx_armed = 0u;
        ncm->tx_busy = 0u;
        ncm->tx_sending_zlp = 0u;
        ncm_arm_rx(ncm);
        ncm->notify_speed_pending = 1u;
        ncm->notify_link_pending = 1u;
        ncm->notify_link_value = (ncm->link_up != 0u) ? 1u : 0u;
        ncm_kick_notify(ncm);
    } else {
        ncm->data_active = 0u;
        ncm->rx_armed = 0u;
        ncm->tx_busy = 0u;
        ncm->tx_sending_zlp = 0u;
        ncm->notify_speed_pending = 0u;
        ncm->notify_link_pending = 0u;
    }
    return NYAUSB_OK;
}

static void ncm_ep_complete(nyausb_function_t *fn, nyausb_ep_t *ep,
                            nyausb_status_t status, uint16_t transferred)
{
    nyausb_ncm_t *ncm = (nyausb_ncm_t *)fn->ctx;

    if (ep == ncm->ep_in) {
        if (ncm->tx_busy == 0u) {
            return;
        }
        if (status != NYAUSB_XFER_OK) {
            ncm->tx_busy = 0u;
            ncm->tx_sending_zlp = 0u;
            return;
        }
        if (ncm->tx_sending_zlp != 0u) {
            ncm->tx_busy = 0u;
            ncm->tx_sending_zlp = 0u;
            return;
        }
        ncm->tx_frames++;
        if (ncm->tx_need_zlp != 0u && ncm->tx_zlp_sent == 0u) {
            ncm->tx_zlp_sent = 1u;
            ncm->tx_sending_zlp = 1u;
            if (nyausb_ep_write(ncm->ep_in, NULL, 0u, 0u) != NYAUSB_OK) {
                ncm->tx_busy = 0u;
                ncm->tx_sending_zlp = 0u;
            }
            return;
        }
        ncm->tx_busy = 0u;
    } else if (ep == ncm->ep_out) {
        ncm->rx_armed = 0u;
        if (status == NYAUSB_XFER_OK && transferred > 0u &&
            ncm->data_active != 0u) {
            ncm_process_rx(ncm, transferred);
        }
        if (ncm->data_active != 0u && status != NYAUSB_XFER_STALL) {
            ncm_arm_rx(ncm);
        }
    } else if (ep == ncm->ep_notify) {
        ncm->notify_busy = 0u;
        if (ncm->data_active != 0u && status != NYAUSB_XFER_STALL) {
            ncm_kick_notify(ncm);
        }
    }
}

static void ncm_ep_halt(nyausb_function_t *fn, nyausb_ep_t *ep, bool halted)
{
    nyausb_ncm_t *ncm = (nyausb_ncm_t *)fn->ctx;

    if (ep == ncm->ep_in) {
        if (halted) {
            ncm->tx_busy = 0u;
            ncm->tx_sending_zlp = 0u;
        }
    } else if (ep == ncm->ep_out) {
        if (halted) {
            ncm->rx_armed = 0u;
        } else if (ncm->data_active != 0u) {
            ncm_arm_rx(ncm);
        }
    } else if (ep == ncm->ep_notify) {
        if (halted) {
            ncm->notify_busy = 0u;
        } else if (ncm->data_active != 0u) {
            ncm_kick_notify(ncm);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Microsoft OS 1.0 descriptors: Compatible ID "WINNCM" binds the Windows    */
/* inbox UsbNcm.sys driver (USB\MS_COMP_WINNCM in usbncm.inf).               */
/* ------------------------------------------------------------------------- */

#define NCM_MS_OS_VENDOR_CODE 0x01u

static const uint8_t ncm_os_string[] = {
    18u, 0x03u,
    'M', 0u, 'S', 0u, 'F', 0u, 'T', 0u, '1', 0u, '0', 0u, '0', 0u,
    NCM_MS_OS_VENDOR_CODE, 0x00u
};

static const uint8_t ncm_ext_props[] = {
    10u, 0x00u, 0x00u, 0x00u, /* dwLength */
    0x00u, 0x01u,             /* bcdVersion 1.00 */
    0x05u, 0x00u,             /* wIndex = extended properties */
    0x00u, 0x00u              /* wCount = 0 */
};

static nyausb_status_t ncm_get_os_string(nyausb_function_t *fn,
                                         nyausb_control_t *ctl)
{
    (void)fn;
    return nyausb_ctl_reply_ram(ctl, ncm_os_string,
                                (uint16_t)sizeof(ncm_os_string));
}

static nyausb_status_t ncm_os_control(nyausb_function_t *fn,
                                      nyausb_control_t *ctl)
{
    nyausb_ncm_t *ncm = (nyausb_ncm_t *)fn->ctx;
    const nyausb_setup_t *s = &ctl->setup;
    uint8_t recip = (uint8_t)(s->bmRequestType & NYAUSB_REQ_RECIP_MASK);

    if ((s->bmRequestType & NYAUSB_REQ_TYPE_MASK) !=
            NYAUSB_REQ_TYPE_VENDOR ||
        !nyausb_ctl_is_in(ctl) || s->bRequest != NCM_MS_OS_VENDOR_CODE ||
        (s->wValue & 0xFF00u) != 0u) {
        return NYAUSB_ERR_INVALID;
    }
    if (recip == NYAUSB_REQ_RECIP_DEVICE && s->wIndex == 0x0004u) {
        uint8_t *desc = ncm->os_compat_buf;
        memset(desc, 0, sizeof(ncm->os_compat_buf));
        wr32(&desc[0], 40u);      /* dwLength */
        desc[4] = 0x00u;          /* bcdVersion 1.00 */
        desc[5] = 0x01u;
        desc[6] = 0x04u;          /* bDescriptorIndex = extended compat ID */
        desc[8] = 0x01u;          /* bCount */
        desc[16] = ncm->comm_interface;
        desc[17] = 0x01u;         /* bReserved1 */
        memcpy(&desc[18], "WINNCM", 6u);
        /* SubCompatibleID stays zero. */
        return nyausb_ctl_reply_ram(ctl, desc,
                                    (uint16_t)sizeof(ncm->os_compat_buf));
    }
    if (recip == NYAUSB_REQ_RECIP_INTERFACE && s->wIndex == 0x0005u &&
        (uint8_t)(s->wValue & 0xFFu) == ncm->comm_interface) {
        return nyausb_ctl_reply_ram(ctl, ncm_ext_props,
                                    (uint16_t)sizeof(ncm_ext_props));
    }
    return NYAUSB_ERR_INVALID;
}

static const nyausb_function_ops_t ncm_ops = {
    ncm_declare, ncm_describe, ncm_control, ncm_control_data,
    ncm_configured, ncm_set_interface, ncm_ep_complete, ncm_ep_halt,
    NULL, NULL, NULL,
    NCM_MS_OS_VENDOR_CODE, ncm_get_os_string, ncm_os_control
};

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

void nyausb_ncm_config_defaults(nyausb_ncm_config_t *config)
{
    if (config == NULL) {
        return;
    }
    memset(config, 0, sizeof(*config));
    config->notify_interval = (uint8_t)NCM_DEFAULT_NOTIFY_INTERVAL;
    config->max_datagrams = (uint16_t)NCM_DEFAULT_DATAGRAMS;
    config->link_bitrate = NCM_DEFAULT_LINK_BITRATE;
}

void nyausb_ncm_init(nyausb_ncm_t *ncm, void *user,
                     const nyausb_ncm_config_t *config,
                     const nyausb_ncm_callbacks_t *callbacks)
{
    static const char hex[] = "0123456789ABCDEF";
    uint8_t i;
    uint16_t dg;

    if (ncm == NULL) {
        return;
    }
    memset(ncm, 0, sizeof(*ncm));
    ncm->function.ops = &ncm_ops;
    ncm->function.ctx = ncm;
    ncm->user = user;
    if (config != NULL) {
        ncm->config = *config;
    } else {
        nyausb_ncm_config_defaults(&ncm->config);
    }
    if (callbacks != NULL) {
        ncm->callbacks = *callbacks;
    }
    dg = ncm->config.max_datagrams;
    if (dg == 0u) {
        dg = (uint16_t)NCM_DEFAULT_DATAGRAMS;
    }
    if (dg > (uint16_t)NYAUSB_NCM_MAX_DATAGRAMS) {
        dg = (uint16_t)NYAUSB_NCM_MAX_DATAGRAMS;
    }
    ncm->max_datagrams = dg;
    ncm->xmit_max_ntb_size = (uint16_t)NYAUSB_NCM_IN_NTB_MAX;
    ncm->xmit_max_datagrams = dg;
    ncm->link_up = 1u;
    ncm->comm_interface = 0xFFu;
    ncm->data_interface = 0xFFu;
    for (i = 0u; i < 6u; i++) {
        uint8_t v = ncm->config.mac[i];
        ncm->mac_string[i * 2u] = (uint8_t)hex[(v >> 4) & 0x0Fu];
        ncm->mac_string[i * 2u + 1u] = (uint8_t)hex[v & 0x0Fu];
    }
}

nyausb_status_t nyausb_ncm_send(nyausb_ncm_t *ncm,
                                const void *frame, uint16_t len)
{
    uint32_t pad;
    uint32_t total;
    uint8_t *t;
    nyausb_status_t status;

    if (ncm == NULL || frame == NULL || len < NCM_MIN_FRAME_SIZE ||
        len > (uint16_t)NYAUSB_NCM_FRAME_MAX) {
        return NYAUSB_ERR_INVALID;
    }
    if (ncm->active == 0u || ncm->data_active == 0u || ncm->ep_in == NULL) {
        return NYAUSB_ERR_STATE;
    }
    if (ncm->tx_busy != 0u) {
        return NYAUSB_ERR_BUSY;
    }
    pad = ((uint32_t)NCM_ALIGNMENT - ((uint32_t)len % NCM_ALIGNMENT)) %
          (uint32_t)NCM_ALIGNMENT;
    total = (uint32_t)NCM_MIN_NTB_SIZE + (uint32_t)len + pad;
    if (total > (uint32_t)NYAUSB_NCM_IN_NTB_MAX ||
        total > (uint32_t)ncm->xmit_max_ntb_size) {
        return NYAUSB_ERR_INVALID;
    }

    t = ncm->tx_buf;
    /* NTH16. */
    wr32(&t[0], NTH16_SIGNATURE);
    wr16(&t[4], (uint16_t)NCM_NTH16_SIZE);
    wr16(&t[6], ncm->tx_sequence);
    wr16(&t[8], (uint16_t)total);
    wr16(&t[10], (uint16_t)NCM_NTH16_SIZE);
    /* NDP16 with one datagram entry plus terminator. */
    wr32(&t[12], NDP16_SIGNATURE_NOCRC);
    wr16(&t[16], 16u);
    wr16(&t[18], 0u);
    wr16(&t[20], (uint16_t)NCM_MIN_NTB_SIZE);
    wr16(&t[22], len);
    wr16(&t[24], 0u);
    wr16(&t[26], 0u);
    memcpy(&t[NCM_MIN_NTB_SIZE], frame, len);
    if (pad != 0u) {
        memset(&t[NCM_MIN_NTB_SIZE + len], 0, pad);
    }

    ncm->tx_sequence++;
    ncm->tx_need_zlp = ((total % NCM_MAX_PACKET_SIZE) == 0u) ? 1u : 0u;
    ncm->tx_zlp_sent = 0u;
    ncm->tx_sending_zlp = 0u;
    ncm->tx_busy = 1u;
    status = nyausb_ep_write(ncm->ep_in, ncm->tx_buf, (uint16_t)total, 0u);
    if (status != NYAUSB_OK) {
        ncm->tx_busy = 0u;
    }
    return status;
}

bool nyausb_ncm_is_configured(const nyausb_ncm_t *ncm)
{
    return ncm != NULL && ncm->active != 0u;
}

bool nyausb_ncm_tx_busy(const nyausb_ncm_t *ncm)
{
    return ncm != NULL && ncm->tx_busy != 0u;
}

void nyausb_ncm_set_link(nyausb_ncm_t *ncm, bool up)
{
    if (ncm == NULL) {
        return;
    }
    ncm->link_up = up ? 1u : 0u;
    if (ncm->active != 0u && ncm->data_active != 0u &&
        ncm->ep_notify != NULL) {
        ncm->notify_link_pending = 1u;
        ncm->notify_link_value = ncm->link_up;
        ncm_kick_notify(ncm);
    }
}
