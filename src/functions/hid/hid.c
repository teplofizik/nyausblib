/*
 * nyausb - portable HID function (HID 1.11).
 *
 * Portable function: uses only the public nyausb core API.
 */
#include <stddef.h>
#include <string.h>

#include "nyausb/hid.h"

/* HID class requests (HID 1.11, 7.2). */
#define HID_REQ_GET_REPORT 0x01u
#define HID_REQ_GET_IDLE 0x02u
#define HID_REQ_GET_PROTOCOL 0x03u
#define HID_REQ_SET_REPORT 0x09u
#define HID_REQ_SET_IDLE 0x0Au
#define HID_REQ_SET_PROTOCOL 0x0Bu

#define HID_PROTOCOL_BOOT 0x00u
#define HID_PROTOCOL_REPORT 0x01u

static bool report_type_valid(uint8_t type)
{
    return type == NYAUSB_HID_REPORT_INPUT ||
           type == NYAUSB_HID_REPORT_OUTPUT ||
           type == NYAUSB_HID_REPORT_FEATURE;
}

static bool interface_request(const nyausb_control_t *ctl,
                              const nyausb_hid_t *hid)
{
    if ((ctl->setup.bmRequestType & NYAUSB_REQ_RECIP_MASK) !=
        NYAUSB_REQ_RECIP_INTERFACE) {
        return false;
    }
    if ((ctl->setup.wIndex & 0xFF00u) != 0u ||
        (uint8_t)(ctl->setup.wIndex & 0xFFu) != hid->interface) {
        return false;
    }
    return true;
}

static bool class_interface_request(const nyausb_control_t *ctl,
                                    const nyausb_hid_t *hid)
{
    return interface_request(ctl, hid) &&
           (ctl->setup.bmRequestType & NYAUSB_REQ_TYPE_MASK) ==
               NYAUSB_REQ_TYPE_CLASS;
}

/* ------------------------------------------------------------------------- */
/* Function callbacks                                                        */
/* ------------------------------------------------------------------------- */

static nyausb_status_t hid_declare(nyausb_function_t *fn,
                                   nyausb_desc_builder_t *builder)
{
    nyausb_hid_t *hid = (nyausb_hid_t *)fn->ctx;
    nyausb_status_t status;

    status = nyausb_desc_declare(builder, 1u, NULL);
    if (status != NYAUSB_OK) {
        return status;
    }
    hid->interface_string_index = 0u;
    if (hid->config.interface_string.size > 0u) {
        status = nyausb_desc_add_string(builder,
                                        &hid->config.interface_string,
                                        &hid->interface_string_index);
    }
    return status;
}

static nyausb_status_t hid_describe(nyausb_function_t *fn,
                                    nyausb_desc_builder_t *builder)
{
    nyausb_hid_t *hid = (nyausb_hid_t *)fn->ctx;
    const nyausb_hid_config_t *cfg = &hid->config;
    nyausb_ep_spec_t spec;
    nyausb_status_t status;
    uint8_t interface;
    uint8_t interval;

    if (cfg->report_desc.size == 0u || cfg->report_desc.read == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (cfg->subclass > NYAUSB_HID_SUBCLASS_BOOT ||
        cfg->protocol > NYAUSB_HID_PROTOCOL_MOUSE) {
        return NYAUSB_ERR_INVALID;
    }
    if (cfg->protocol != NYAUSB_HID_PROTOCOL_NONE &&
        cfg->subclass != NYAUSB_HID_SUBCLASS_BOOT) {
        return NYAUSB_ERR_INVALID;
    }
    if (cfg->in_max_packet == 0u ||
        cfg->in_max_packet > NYAUSB_HID_MAX_PACKET_SIZE ||
        cfg->in_max_packet > (uint8_t)NYAUSB_HID_IN_BUFFER_SIZE) {
        return NYAUSB_ERR_INVALID;
    }
    if (cfg->out_max_packet > NYAUSB_HID_MAX_PACKET_SIZE ||
        cfg->out_max_packet > (uint8_t)NYAUSB_HID_OUT_BUFFER_SIZE) {
        return NYAUSB_ERR_INVALID;
    }

    interface = nyausb_function_interface(fn, 0u);
    if (interface == 0xFFu) {
        return NYAUSB_ERR_INVALID;
    }
    hid->interface = interface;
    hid->ep_in = NULL;
    hid->ep_out = NULL;
    interval = (cfg->interval != 0u) ? cfg->interval
                                     : (uint8_t)NYAUSB_HID_DEFAULT_INTERVAL;

    hid->hid_desc[0] = 9u;
    hid->hid_desc[1] = NYAUSB_HID_DESC_HID;
    hid->hid_desc[2] = 0x11u; /* bcdHID 1.11 */
    hid->hid_desc[3] = 0x01u;
    hid->hid_desc[4] = cfg->country_code;
    hid->hid_desc[5] = 1u; /* one report descriptor */
    hid->hid_desc[6] = NYAUSB_HID_DESC_REPORT;
    hid->hid_desc[7] = (uint8_t)(cfg->report_desc.size & 0xFFu);
    hid->hid_desc[8] = (uint8_t)(cfg->report_desc.size >> 8);

    status = nyausb_desc_interface(builder, interface, 0u,
                                   NYAUSB_HID_CLASS, cfg->subclass,
                                   cfg->protocol, hid->interface_string_index);
    if (status != NYAUSB_OK) {
        return status;
    }
    status = nyausb_desc_raw_ram(builder, hid->hid_desc,
                                 (uint16_t)sizeof(hid->hid_desc));
    if (status != NYAUSB_OK) {
        return status;
    }

    spec.type = NYAUSB_EP_TYPE_INTERRUPT;
    spec.direction = NYAUSB_EP_DIR_IN;
    spec.max_packet = cfg->in_max_packet;
    spec.interval = interval;
    status = nyausb_desc_endpoint(builder, &spec, &hid->ep_in);
    if (status != NYAUSB_OK) {
        return status;
    }

    if (cfg->out_max_packet > 0u) {
        spec.direction = NYAUSB_EP_DIR_OUT;
        spec.max_packet = cfg->out_max_packet;
        status = nyausb_desc_endpoint(builder, &spec, &hid->ep_out);
        if (status != NYAUSB_OK) {
            return status;
        }
    }
    return NYAUSB_OK;
}

static nyausb_status_t hid_control(nyausb_function_t *fn,
                                   nyausb_control_t *ctl)
{
    nyausb_hid_t *hid = (nyausb_hid_t *)fn->ctx;
    uint16_t w_value = ctl->setup.wValue;

    if (!interface_request(ctl, hid)) {
        return NYAUSB_ERR_STALL;
    }

    /*
     * HID 1.11, 7.1.1: the HID and Report descriptors are requested with a
     * standard GET_DESCRIPTOR to the interface (bmRequestType 0x81), not
     * with a class request.
     */
    if (ctl->setup.bRequest == NYAUSB_REQ_GET_DESCRIPTOR) {
        uint8_t dtype = (uint8_t)(w_value >> 8);
        uint8_t index = (uint8_t)(w_value & 0xFFu);

        if ((ctl->setup.bmRequestType & NYAUSB_REQ_TYPE_MASK) !=
                NYAUSB_REQ_TYPE_STANDARD ||
            !nyausb_ctl_is_in(ctl) || index != 0u) {
            return NYAUSB_ERR_STALL;
        }
        if (dtype == NYAUSB_HID_DESC_HID) {
            return nyausb_ctl_reply_ram(ctl, hid->hid_desc,
                                        (uint16_t)sizeof(hid->hid_desc));
        }
        if (dtype == NYAUSB_HID_DESC_REPORT) {
            return nyausb_ctl_reply_rom(ctl, &hid->config.report_desc,
                                        hid->config.report_desc.size);
        }
        return NYAUSB_ERR_STALL;
    }

    if (!class_interface_request(ctl, hid)) {
        return NYAUSB_ERR_STALL;
    }

    switch (ctl->setup.bRequest) {
    case HID_REQ_GET_REPORT: {
        uint8_t report_type = (uint8_t)(w_value >> 8);
        uint8_t report_id = (uint8_t)(w_value & 0xFFu);
        uint16_t max_len = (uint16_t)sizeof(hid->ctrl_buf);
        uint16_t len;

        if (!nyausb_ctl_is_in(ctl) || !report_type_valid(report_type) ||
            hid->callbacks.get_report == NULL) {
            return NYAUSB_ERR_STALL;
        }
        len = hid->callbacks.get_report(hid, hid->user, report_type,
                                        report_id, hid->ctrl_buf, max_len);
        if (len > max_len) {
            return NYAUSB_ERR_STALL;
        }
        return nyausb_ctl_reply_ram(ctl, hid->ctrl_buf, len);
    }
    case HID_REQ_SET_REPORT:
        if (nyausb_ctl_is_in(ctl) ||
            !report_type_valid((uint8_t)(w_value >> 8)) ||
            hid->callbacks.set_report == NULL ||
            ctl->setup.wLength == 0u ||
            ctl->setup.wLength > (uint16_t)sizeof(hid->ctrl_buf)) {
            return NYAUSB_ERR_STALL;
        }
        return nyausb_ctl_receive(ctl, hid->ctrl_buf,
                                  (uint16_t)sizeof(hid->ctrl_buf));
    case HID_REQ_GET_IDLE:
        if (!nyausb_ctl_is_in(ctl)) {
            return NYAUSB_ERR_STALL;
        }
        return nyausb_ctl_reply_ram(ctl, &hid->idle, 1u);
    case HID_REQ_SET_IDLE:
        if (nyausb_ctl_is_in(ctl) || ctl->setup.wLength != 0u) {
            return NYAUSB_ERR_STALL;
        }
        hid->idle = (uint8_t)(w_value >> 8);
        return NYAUSB_OK;
    case HID_REQ_GET_PROTOCOL:
        if (!nyausb_ctl_is_in(ctl) ||
            hid->config.subclass != NYAUSB_HID_SUBCLASS_BOOT) {
            return NYAUSB_ERR_STALL;
        }
        return nyausb_ctl_reply_ram(ctl, &hid->protocol, 1u);
    case HID_REQ_SET_PROTOCOL:
        if (nyausb_ctl_is_in(ctl) || ctl->setup.wLength != 0u ||
            w_value > HID_PROTOCOL_REPORT ||
            hid->config.subclass != NYAUSB_HID_SUBCLASS_BOOT) {
            return NYAUSB_ERR_STALL;
        }
        hid->protocol = (uint8_t)w_value;
        return NYAUSB_OK;
    default:
        return NYAUSB_ERR_STALL;
    }
}

static nyausb_status_t hid_control_data(nyausb_function_t *fn,
                                        nyausb_control_t *ctl,
                                        const uint8_t *data, uint16_t len)
{
    nyausb_hid_t *hid = (nyausb_hid_t *)fn->ctx;
    uint16_t w_value = ctl->setup.wValue;

    if (!class_interface_request(ctl, hid) ||
        ctl->setup.bRequest != HID_REQ_SET_REPORT ||
        hid->callbacks.set_report == NULL ||
        !report_type_valid((uint8_t)(w_value >> 8)) ||
        len != ctl->setup.wLength) {
        return NYAUSB_ERR_STALL;
    }
    hid->callbacks.set_report(hid, hid->user, (uint8_t)(w_value >> 8),
                              (uint8_t)(w_value & 0xFFu), data, len);
    return NYAUSB_OK;
}

static nyausb_status_t hid_configured(nyausb_function_t *fn, bool configured)
{
    nyausb_hid_t *hid = (nyausb_hid_t *)fn->ctx;

    hid->in_busy = 0u;
    hid->out_busy = 0u;
    hid->idle = 0u;
    hid->protocol = HID_PROTOCOL_REPORT;

    if (!configured) {
        hid->active = 0u;
        return NYAUSB_OK;
    }
    if (hid->ep_in == NULL ||
        (hid->config.out_max_packet > 0u && hid->ep_out == NULL)) {
        return NYAUSB_ERR_INVALID;
    }
    hid->active = 1u;
    if (hid->ep_out != NULL) {
        if (nyausb_ep_read(hid->ep_out, hid->out_buf,
                           hid->config.out_max_packet, 0u) == NYAUSB_OK) {
            hid->out_busy = 1u;
        }
    }
    return NYAUSB_OK;
}

static void hid_ep_complete(nyausb_function_t *fn, nyausb_ep_t *ep,
                            nyausb_status_t status, uint16_t transferred)
{
    nyausb_hid_t *hid = (nyausb_hid_t *)fn->ctx;

    if (ep == hid->ep_in) {
        hid->in_busy = 0u;
        if (hid->callbacks.in_done != NULL) {
            hid->callbacks.in_done(hid, hid->user, status, transferred);
        }
    } else if (ep == hid->ep_out) {
        hid->out_busy = 0u;
        if (status == NYAUSB_XFER_OK && transferred > 0u &&
            hid->callbacks.out_ready != NULL) {
            hid->callbacks.out_ready(hid, hid->user, hid->out_buf,
                                     transferred);
        }
        if (status != NYAUSB_XFER_STALL && hid->active != 0u) {
            if (nyausb_ep_read(hid->ep_out, hid->out_buf,
                               hid->config.out_max_packet, 0u) == NYAUSB_OK) {
                hid->out_busy = 1u;
            }
        }
    }
}

static void hid_ep_halt(nyausb_function_t *fn, nyausb_ep_t *ep, bool halted)
{
    nyausb_hid_t *hid = (nyausb_hid_t *)fn->ctx;

    if (halted) {
        if (ep == hid->ep_in) {
            hid->in_busy = 0u;
        } else if (ep == hid->ep_out) {
            hid->out_busy = 0u;
        }
        return;
    }
    if (ep == hid->ep_out && hid->active != 0u) {
        if (nyausb_ep_read(hid->ep_out, hid->out_buf,
                           hid->config.out_max_packet, 0u) == NYAUSB_OK) {
            hid->out_busy = 1u;
        }
    }
}

static const nyausb_function_ops_t hid_ops = {
    hid_declare,
    hid_describe,
    hid_control,
    hid_control_data,
    hid_configured,
    NULL, /* set_interface */
    hid_ep_complete,
    hid_ep_halt,
    NULL, /* sof */
    NULL, /* suspend */
    NULL  /* resume */
};

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

void nyausb_hid_init(nyausb_hid_t *hid, void *user,
                     const nyausb_hid_config_t *config,
                     const nyausb_hid_callbacks_t *callbacks)
{
    if (hid == NULL) {
        return;
    }
    memset(hid, 0, sizeof(*hid));
    hid->function.ops = &hid_ops;
    hid->function.ctx = hid;
    hid->user = user;
    if (config != NULL) {
        hid->config = *config;
    }
    if (callbacks != NULL) {
        hid->callbacks = *callbacks;
    }
    hid->protocol = HID_PROTOCOL_REPORT;
}

nyausb_status_t nyausb_hid_write(nyausb_hid_t *hid, const void *data,
                                 uint16_t len)
{
    nyausb_status_t status;

    if (hid == NULL || (len > 0u && data == NULL)) {
        return NYAUSB_ERR_INVALID;
    }
    if (len > hid->config.in_max_packet ||
        len > (uint16_t)sizeof(hid->in_buf)) {
        return NYAUSB_ERR_INVALID;
    }
    if (hid->active == 0u || hid->ep_in == NULL) {
        return NYAUSB_ERR_STATE;
    }
    if (hid->in_busy != 0u) {
        return NYAUSB_ERR_BUSY;
    }
    if (len > 0u) {
        memcpy(hid->in_buf, data, len);
    }
    status = nyausb_ep_write(hid->ep_in, hid->in_buf, len, 0u);
    if (status == NYAUSB_OK) {
        hid->in_busy = 1u;
    }
    return status;
}

bool nyausb_hid_is_configured(const nyausb_hid_t *hid)
{
    return hid != NULL && hid->active != 0u;
}

bool nyausb_hid_in_busy(const nyausb_hid_t *hid)
{
    return hid != NULL && hid->in_busy != 0u;
}

uint8_t nyausb_hid_idle(const nyausb_hid_t *hid)
{
    return (hid != NULL) ? hid->idle : 0u;
}

uint8_t nyausb_hid_protocol(const nyausb_hid_t *hid)
{
    return (hid != NULL) ? hid->protocol : HID_PROTOCOL_REPORT;
}
