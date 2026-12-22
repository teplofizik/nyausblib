/* nyausb - portable CDC-ECM (Ethernet Control Model) USB Ethernet function. */
#include <stddef.h>
#include <string.h>

#include "nyausb/ecm.h"

/* CDC class codes. */
#define CDC_CLASS_COMM 0x02u
#define CDC_SUBCLASS_ECM 0x06u
#define CDC_PROTOCOL_NONE 0x00u
#define CDC_CLASS_DATA 0x0Au
#define CDC_DATA_PROTOCOL_NONE 0x00u
#define CDC_CS_INTERFACE 0x24u
#define CDC_SUBTYPE_HEADER 0x00u
#define CDC_SUBTYPE_UNION 0x06u
#define CDC_SUBTYPE_ETHERNET 0x0Fu
#define CDC_BCD_VERSION_110 0x0110u

/* CDC-ECM class-specific requests. */
#define ECM_REQ_SET_ETHERNET_PACKET_FILTER 0x43u

/* CDC notifications (sent on the interrupt IN endpoint). */
#define ECM_NOTIFY_NETWORK_CONNECTION 0x00u
#define ECM_NOTIFY_SPEED_CHANGE 0x2Au

#define ECM_DEFAULT_NOTIFY_INTERVAL 32u
#define ECM_DEFAULT_LINK_BITRATE 100000000u
#define ECM_MAX_PACKET_SIZE 64u
#define ECM_MIN_FRAME_SIZE 14u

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

static nyausb_status_t ecm_declare(nyausb_function_t *fn,
                                   nyausb_desc_builder_t *builder)
{
    nyausb_ecm_t *ecm = (nyausb_ecm_t *)fn->ctx;
    const nyausb_iad_t iad = { CDC_CLASS_COMM, CDC_SUBCLASS_ECM,
                               CDC_PROTOCOL_NONE };
    nyausb_rom_t mac_rom;
    nyausb_status_t status;

    status = nyausb_desc_declare(builder, 2u, &iad);
    if (status != NYAUSB_OK) {
        return status;
    }
    ecm->interface_string_index = 0u;
    if (ecm->config.interface_string.size > 0u) {
        status = nyausb_desc_add_string(builder,
                                        &ecm->config.interface_string,
                                        &ecm->interface_string_index);
        if (status != NYAUSB_OK) {
            return status;
        }
    }
    mac_rom = nyausb_rom_ram(ecm->mac_string, (uint16_t)sizeof(ecm->mac_string));
    return nyausb_desc_add_string(builder, &mac_rom, &ecm->mac_string_index);
}

static nyausb_status_t ecm_describe(nyausb_function_t *fn,
                                    nyausb_desc_builder_t *builder)
{
    nyausb_ecm_t *ecm = (nyausb_ecm_t *)fn->ctx;
    uint8_t comm;
    uint8_t data;
    uint8_t func_desc[10]; /* header (5) + union (5) */
    uint8_t ethe_func[13];
    uint8_t interval;
    nyausb_ep_spec_t spec;
    nyausb_status_t status;

    comm = nyausb_function_interface(fn, 0u);
    data = nyausb_function_interface(fn, 1u);
    if (comm == 0xFFu || data == 0xFFu) {
        return NYAUSB_ERR_INVALID;
    }
    ecm->comm_interface = comm;
    ecm->data_interface = data;
    ecm->ep_notify = NULL;
    ecm->ep_in = NULL;
    ecm->ep_out = NULL;

    status = nyausb_desc_interface(builder, comm, 0u, CDC_CLASS_COMM,
                                   CDC_SUBCLASS_ECM, CDC_PROTOCOL_NONE,
                                   ecm->interface_string_index);
    if (status != NYAUSB_OK) {
        return status;
    }

    /* Header functional descriptor (bcdCDC 1.10). */
    func_desc[0] = 5u;
    func_desc[1] = CDC_CS_INTERFACE;
    func_desc[2] = CDC_SUBTYPE_HEADER;
    func_desc[3] = (uint8_t)(CDC_BCD_VERSION_110 & 0xFFu);
    func_desc[4] = (uint8_t)(CDC_BCD_VERSION_110 >> 8);
    /* Union functional descriptor: master comm interface, slave data. */
    func_desc[5] = 5u;
    func_desc[6] = CDC_CS_INTERFACE;
    func_desc[7] = CDC_SUBTYPE_UNION;
    func_desc[8] = comm;
    func_desc[9] = data;

    /* Ethernet networking functional descriptor (wMaxSegmentSize 1514). */
    memset(ethe_func, 0, sizeof(ethe_func));
    ethe_func[0] = 13u;
    ethe_func[1] = CDC_CS_INTERFACE;
    ethe_func[2] = CDC_SUBTYPE_ETHERNET;
    ethe_func[3] = ecm->mac_string_index;
    ethe_func[8] = 0xEAu;
    ethe_func[9] = 0x05u;

    status = nyausb_desc_raw_ram(builder, func_desc,
                                 (uint16_t)sizeof(func_desc));
    if (status == NYAUSB_OK) {
        status = nyausb_desc_raw_ram(builder, ethe_func,
                                     (uint16_t)sizeof(ethe_func));
    }
    if (status != NYAUSB_OK) {
        return status;
    }

    interval = ecm->config.notify_interval;
    if (interval == 0u) {
        interval = (uint8_t)ECM_DEFAULT_NOTIFY_INTERVAL;
    }
    memset(&spec, 0, sizeof(spec));
    spec.type = NYAUSB_EP_TYPE_INTERRUPT;
    spec.direction = NYAUSB_EP_DIR_IN;
    spec.max_packet = (uint16_t)NYAUSB_ECM_NOTIFY_SIZE;
    spec.interval = interval;
    status = nyausb_desc_endpoint(builder, &spec, &ecm->ep_notify);
    if (status != NYAUSB_OK) {
        return status;
    }

    /* Data interface alternate setting 0: no endpoints (idle). */
    status = nyausb_desc_interface(builder, data, 0u, CDC_CLASS_DATA, 0x00u,
                                   CDC_DATA_PROTOCOL_NONE,
                                   ecm->interface_string_index);
    if (status != NYAUSB_OK) {
        return status;
    }
    /* Data interface alternate setting 1: bulk IN/OUT. */
    status = nyausb_desc_interface(builder, data, 1u, CDC_CLASS_DATA, 0x00u,
                                   CDC_DATA_PROTOCOL_NONE,
                                   ecm->interface_string_index);
    if (status != NYAUSB_OK) {
        return status;
    }
    memset(&spec, 0, sizeof(spec));
    spec.type = NYAUSB_EP_TYPE_BULK;
    spec.direction = NYAUSB_EP_DIR_IN;
    spec.max_packet = (uint16_t)ECM_MAX_PACKET_SIZE;
    status = nyausb_desc_endpoint(builder, &spec, &ecm->ep_in);
    if (status != NYAUSB_OK) {
        return status;
    }
    spec.direction = NYAUSB_EP_DIR_OUT;
    return nyausb_desc_endpoint(builder, &spec, &ecm->ep_out);
}

/* ------------------------------------------------------------------------- */
/* Notifications (interrupt IN)                                              */
/* ------------------------------------------------------------------------- */

static void ecm_kick_notify(nyausb_ecm_t *ecm)
{
    nyausb_status_t status;
    uint32_t bitrate;

    if (ecm->active == 0u || ecm->data_active == 0u ||
        ecm->ep_notify == NULL || ecm->notify_busy != 0u) {
        return;
    }
    if (ecm->notify_speed_pending != 0u) {
        bitrate = (ecm->config.link_bitrate != 0u)
                      ? ecm->config.link_bitrate
                      : ECM_DEFAULT_LINK_BITRATE;
        memset(ecm->notify_buf, 0, NYAUSB_ECM_NOTIFY_SIZE);
        ecm->notify_buf[0] = 0xA1u; /* class, interface, IN */
        ecm->notify_buf[1] = ECM_NOTIFY_SPEED_CHANGE;
        ecm->notify_buf[4] = ecm->comm_interface;
        ecm->notify_buf[6] = 8u;    /* wLength: downlink + uplink */
        wr32(&ecm->notify_buf[8], bitrate);
        wr32(&ecm->notify_buf[12], bitrate);
        status = nyausb_ep_write(ecm->ep_notify, ecm->notify_buf,
                                 (uint16_t)NYAUSB_ECM_NOTIFY_SIZE, 0u);
        if (status == NYAUSB_OK) {
            ecm->notify_busy = 1u;
            ecm->notify_speed_pending = 0u;
        }
        return;
    }
    if (ecm->notify_link_pending != 0u) {
        memset(ecm->notify_buf, 0, 8u);
        ecm->notify_buf[0] = 0xA1u;
        ecm->notify_buf[1] = ECM_NOTIFY_NETWORK_CONNECTION;
        ecm->notify_buf[2] = (ecm->notify_link_value != 0u) ? 1u : 0u;
        ecm->notify_buf[4] = ecm->comm_interface;
        status = nyausb_ep_write(ecm->ep_notify, ecm->notify_buf, 8u, 0u);
        if (status == NYAUSB_OK) {
            ecm->notify_busy = 1u;
            ecm->notify_link_pending = 0u;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Data path                                                                 */
/* ------------------------------------------------------------------------- */

static void ecm_arm_rx(nyausb_ecm_t *ecm)
{
    if (ecm->active == 0u || ecm->data_active == 0u ||
        ecm->ep_out == NULL || ecm->rx_armed != 0u) {
        return;
    }
    if (nyausb_ep_read(ecm->ep_out, ecm->rx_buf,
                       (uint16_t)NYAUSB_ECM_FRAME_MAX, 0u) == NYAUSB_OK) {
        ecm->rx_armed = 1u;
    }
}

/* ------------------------------------------------------------------------- */
/* Control requests                                                          */
/* ------------------------------------------------------------------------- */

static nyausb_status_t ecm_control(nyausb_function_t *fn,
                                   nyausb_control_t *ctl)
{
    nyausb_ecm_t *ecm = (nyausb_ecm_t *)fn->ctx;
    const nyausb_setup_t *s = &ctl->setup;

    if ((s->bmRequestType & NYAUSB_REQ_TYPE_MASK) != NYAUSB_REQ_TYPE_CLASS ||
        (s->bmRequestType & NYAUSB_REQ_RECIP_MASK) !=
            NYAUSB_REQ_RECIP_INTERFACE ||
        (s->wIndex & 0xFF00u) != 0u ||
        (uint8_t)(s->wIndex & 0xFFu) != ecm->comm_interface) {
        return NYAUSB_ERR_INVALID;
    }
    if (s->bRequest == ECM_REQ_SET_ETHERNET_PACKET_FILTER &&
        !nyausb_ctl_is_in(ctl) && s->wLength == 0u) {
        ecm->packet_filter = s->wValue;
        if (ecm->active != 0u && ecm->data_active != 0u &&
            ecm->ep_notify != NULL && ecm->link_up != 0u) {
            ecm->notify_link_pending = 1u;
            ecm->notify_link_value = 1u;
            ecm_kick_notify(ecm);
        }
        return NYAUSB_OK;
    }
    return NYAUSB_ERR_INVALID;
}

/* ------------------------------------------------------------------------- */
/* Function lifecycle                                                        */
/* ------------------------------------------------------------------------- */

static nyausb_status_t ecm_configured(nyausb_function_t *fn, bool configured)
{
    nyausb_ecm_t *ecm = (nyausb_ecm_t *)fn->ctx;

    ecm->active = configured ? 1u : 0u;
    ecm->data_active = 0u;
    ecm->rx_armed = 0u;
    ecm->tx_busy = 0u;
    ecm->tx_need_zlp = 0u;
    ecm->tx_zlp_sent = 0u;
    ecm->tx_sending_zlp = 0u;
    ecm->notify_busy = 0u;
    ecm->notify_speed_pending = 0u;
    ecm->notify_link_pending = 0u;
    return NYAUSB_OK;
}

static nyausb_status_t ecm_set_interface(nyausb_function_t *fn,
                                         uint8_t iface, uint8_t alt)
{
    nyausb_ecm_t *ecm = (nyausb_ecm_t *)fn->ctx;

    if (iface == ecm->comm_interface) {
        return (alt == 0u) ? NYAUSB_OK : NYAUSB_ERR_INVALID;
    }
    if (iface != ecm->data_interface || alt > 1u) {
        return NYAUSB_ERR_INVALID;
    }
    if (alt == 1u) {
        ecm->data_active = 1u;
        ecm->rx_armed = 0u;
        ecm->tx_busy = 0u;
        ecm->tx_sending_zlp = 0u;
        ecm_arm_rx(ecm);
        ecm->notify_speed_pending = 1u;
        ecm->notify_link_pending = 1u;
        ecm->notify_link_value = (ecm->link_up != 0u) ? 1u : 0u;
        ecm_kick_notify(ecm);
    } else {
        ecm->data_active = 0u;
        ecm->rx_armed = 0u;
        ecm->tx_busy = 0u;
        ecm->tx_sending_zlp = 0u;
        ecm->notify_speed_pending = 0u;
        ecm->notify_link_pending = 0u;
    }
    return NYAUSB_OK;
}

static void ecm_ep_complete(nyausb_function_t *fn, nyausb_ep_t *ep,
                            nyausb_status_t status, uint16_t transferred)
{
    nyausb_ecm_t *ecm = (nyausb_ecm_t *)fn->ctx;

    if (ep == ecm->ep_in) {
        if (ecm->tx_busy == 0u) {
            return;
        }
        if (status != NYAUSB_XFER_OK) {
            ecm->tx_busy = 0u;
            ecm->tx_sending_zlp = 0u;
            return;
        }
        if (ecm->tx_sending_zlp != 0u) {
            ecm->tx_busy = 0u;
            ecm->tx_sending_zlp = 0u;
            return;
        }
        ecm->tx_frames++;
        if (ecm->tx_need_zlp != 0u && ecm->tx_zlp_sent == 0u) {
            ecm->tx_zlp_sent = 1u;
            ecm->tx_sending_zlp = 1u;
            if (nyausb_ep_write(ecm->ep_in, NULL, 0u, 0u) != NYAUSB_OK) {
                ecm->tx_busy = 0u;
                ecm->tx_sending_zlp = 0u;
            }
            return;
        }
        ecm->tx_busy = 0u;
    } else if (ep == ecm->ep_out) {
        ecm->rx_armed = 0u;
        if (status == NYAUSB_XFER_OK && ecm->data_active != 0u &&
            transferred >= (uint16_t)ECM_MIN_FRAME_SIZE &&
            transferred <= (uint16_t)NYAUSB_ECM_FRAME_MAX) {
            if (ecm->callbacks.frame_rx != NULL) {
                ecm->rx_frames++;
                ecm->callbacks.frame_rx(ecm, ecm->user, ecm->rx_buf,
                                        transferred);
            }
        }
        if (ecm->data_active != 0u && status != NYAUSB_XFER_STALL) {
            ecm_arm_rx(ecm);
        }
    } else if (ep == ecm->ep_notify) {
        ecm->notify_busy = 0u;
        if (ecm->data_active != 0u && status != NYAUSB_XFER_STALL) {
            ecm_kick_notify(ecm);
        }
    }
}

static void ecm_ep_halt(nyausb_function_t *fn, nyausb_ep_t *ep, bool halted)
{
    nyausb_ecm_t *ecm = (nyausb_ecm_t *)fn->ctx;

    if (ep == ecm->ep_in) {
        if (halted) {
            ecm->tx_busy = 0u;
            ecm->tx_sending_zlp = 0u;
        }
    } else if (ep == ecm->ep_out) {
        if (halted) {
            ecm->rx_armed = 0u;
        } else if (ecm->data_active != 0u) {
            ecm_arm_rx(ecm);
        }
    } else if (ep == ecm->ep_notify) {
        if (halted) {
            ecm->notify_busy = 0u;
        } else if (ecm->data_active != 0u) {
            ecm_kick_notify(ecm);
        }
    }
}

static const nyausb_function_ops_t ecm_ops = {
    ecm_declare, ecm_describe, ecm_control, NULL,
    ecm_configured, ecm_set_interface, ecm_ep_complete, ecm_ep_halt,
    NULL, NULL, NULL,
    0u, NULL, NULL
};

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

void nyausb_ecm_config_defaults(nyausb_ecm_config_t *config)
{
    if (config == NULL) {
        return;
    }
    memset(config, 0, sizeof(*config));
    config->notify_interval = (uint8_t)ECM_DEFAULT_NOTIFY_INTERVAL;
    config->link_bitrate = ECM_DEFAULT_LINK_BITRATE;
}

void nyausb_ecm_init(nyausb_ecm_t *ecm, void *user,
                     const nyausb_ecm_config_t *config,
                     const nyausb_ecm_callbacks_t *callbacks)
{
    static const char hex[] = "0123456789ABCDEF";
    uint8_t i;

    if (ecm == NULL) {
        return;
    }
    memset(ecm, 0, sizeof(*ecm));
    ecm->function.ops = &ecm_ops;
    ecm->function.ctx = ecm;
    ecm->user = user;
    if (config != NULL) {
        ecm->config = *config;
    } else {
        nyausb_ecm_config_defaults(&ecm->config);
    }
    if (callbacks != NULL) {
        ecm->callbacks = *callbacks;
    }
    ecm->link_up = 1u;
    ecm->comm_interface = 0xFFu;
    ecm->data_interface = 0xFFu;
    for (i = 0u; i < 6u; i++) {
        uint8_t v = ecm->config.mac[i];
        ecm->mac_string[i * 2u] = (uint8_t)hex[(v >> 4) & 0x0Fu];
        ecm->mac_string[i * 2u + 1u] = (uint8_t)hex[v & 0x0Fu];
    }
}

nyausb_status_t nyausb_ecm_send(nyausb_ecm_t *ecm,
                                const void *frame, uint16_t len)
{
    nyausb_status_t status;

    if (ecm == NULL || frame == NULL || len < (uint16_t)ECM_MIN_FRAME_SIZE ||
        len > (uint16_t)NYAUSB_ECM_FRAME_MAX) {
        return NYAUSB_ERR_INVALID;
    }
    if (ecm->active == 0u || ecm->data_active == 0u || ecm->ep_in == NULL) {
        return NYAUSB_ERR_STATE;
    }
    if (ecm->tx_busy != 0u) {
        return NYAUSB_ERR_BUSY;
    }
    memcpy(ecm->tx_buf, frame, len);
    ecm->tx_need_zlp = ((len % (uint16_t)ECM_MAX_PACKET_SIZE) == 0u) ? 1u : 0u;
    ecm->tx_zlp_sent = 0u;
    ecm->tx_sending_zlp = 0u;
    ecm->tx_busy = 1u;
    status = nyausb_ep_write(ecm->ep_in, ecm->tx_buf, len, 0u);
    if (status != NYAUSB_OK) {
        ecm->tx_busy = 0u;
    }
    return status;
}

bool nyausb_ecm_is_configured(const nyausb_ecm_t *ecm)
{
    return ecm != NULL && ecm->active != 0u;
}

bool nyausb_ecm_tx_busy(const nyausb_ecm_t *ecm)
{
    return ecm != NULL && ecm->tx_busy != 0u;
}

void nyausb_ecm_set_link(nyausb_ecm_t *ecm, bool up)
{
    if (ecm == NULL) {
        return;
    }
    ecm->link_up = up ? 1u : 0u;
    if (ecm->active != 0u && ecm->data_active != 0u &&
        ecm->ep_notify != NULL) {
        ecm->notify_link_pending = 1u;
        ecm->notify_link_value = ecm->link_up;
        ecm_kick_notify(ecm);
    }
}
