/*
 * nyausb - portable CMSIS-DAP (HID v1) debug probe function.
 *
 * Portable function: uses only the public nyausb core API. The SWD/JTAG wire
 * operations are delegated to callbacks, so the same function works on any
 * nyausb backend with GPIO (or hardware SWD/JTAG transport).
 */
#include <stddef.h>
#include <string.h>

#include "nyausb/cmsis_dap.h"

/* HID class requests. */
#define HID_REQ_GET_REPORT 0x01u
#define HID_REQ_GET_IDLE 0x02u
#define HID_REQ_GET_PROTOCOL 0x03u
#define HID_REQ_SET_REPORT 0x09u
#define HID_REQ_SET_IDLE 0x0Au
#define HID_REQ_SET_PROTOCOL 0x0Bu

#define HID_PROTOCOL_REPORT 0x01u
#define HID_REPORT_TYPE_INPUT 0x01u
#define HID_REPORT_TYPE_OUTPUT 0x02u
#define HID_REPORT_TYPE_FEATURE 0x03u

/* CMSIS-DAP commands. */
#define DAP_CMD_INFO 0x00u
#define DAP_CMD_HOST_STATUS 0x01u
#define DAP_CMD_CONNECT 0x02u
#define DAP_CMD_DISCONNECT 0x03u
#define DAP_CMD_TRANSFER_CONFIGURE 0x04u
#define DAP_CMD_TRANSFER 0x05u
#define DAP_CMD_TRANSFER_BLOCK 0x06u
#define DAP_CMD_TRANSFER_ABORT 0x07u
#define DAP_CMD_WRITE_ABORT 0x08u
#define DAP_CMD_DELAY 0x09u
#define DAP_CMD_RESET_TARGET 0x0Au
#define DAP_CMD_SWJ_PINS 0x10u
#define DAP_CMD_SWJ_CLOCK 0x11u
#define DAP_CMD_SWJ_SEQUENCE 0x12u
#define DAP_CMD_SWD_CONFIGURE 0x13u
#define DAP_CMD_JTAG_SEQUENCE 0x14u
#define DAP_CMD_JTAG_CONFIGURE 0x15u
#define DAP_CMD_JTAG_IDCODE 0x16u
#define DAP_CMD_INVALID 0xFFu

/* DAP_Info identifiers. */
#define DAP_ID_VENDOR 1u
#define DAP_ID_PRODUCT 2u
#define DAP_ID_SER_NUM 3u
#define DAP_ID_FW_VER 4u
#define DAP_ID_DEVICE_VENDOR 5u
#define DAP_ID_DEVICE_NAME 6u
#define DAP_ID_CAPABILITIES 0xF0u
#define DAP_ID_PACKET_COUNT 0xFEu
#define DAP_ID_PACKET_SIZE 0xFFu

/* Debug Port register addresses and JTAG IR codes. */
#define DP_ABORT 0x00u
#define DP_RDBUFF 0x0Cu
#define JTAG_ABORT 0x08u
#define JTAG_DPACC 0x0Au
#define JTAG_APACC 0x0Bu
#define JTAG_IDCODE 0x0Eu
#define JTAG_SEQUENCE_TCK 0x3Fu
#define JTAG_SEQUENCE_TMS 0x40u
#define JTAG_SEQUENCE_TDO 0x80u

#define DAP_PACKET_SIZE NYAUSB_CMSIS_DAP_PACKET_SIZE

static const uint8_t s_report_desc[] = {
    0x06u, 0x00u, 0xFFu,       /* Usage Page (Vendor Defined 0xFF00) */
    0x09u, 0x01u,              /* Usage (0x01) */
    0xA1u, 0x01u,              /* Collection (Application) */
    0x15u, 0x00u,              /*   Logical Minimum (0) */
    0x26u, 0xFFu, 0x00u,       /*   Logical Maximum (255) */
    0x75u, 0x08u,              /*   Report Size (8) */
    0x95u, DAP_PACKET_SIZE,    /*   Report Count (64) */
    0x09u, 0x01u,              /*   Usage (0x01) */
    0x81u, 0x02u,              /*   Input (Data,Var,Abs) */
    0x95u, DAP_PACKET_SIZE,    /*   Report Count (64) */
    0x09u, 0x01u,              /*   Usage (0x01) */
    0x91u, 0x02u,              /*   Output (Data,Var,Abs) */
    0x95u, 0x01u,              /*   Report Count (1) */
    0x09u, 0x01u,              /*   Usage (0x01) */
    0xB1u, 0x02u,              /*   Feature (Data,Var,Abs) */
    0xC0u                      /* End Collection */
};

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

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

static uint8_t jtag_limit(const nyausb_cmsis_dap_t *dap)
{
    uint8_t n = dap->config.jtag_dev_count;

    if (n == 0u) {
        n = 1u;
    }
    if (n > (uint8_t)NYAUSB_CMSIS_DAP_MAX_JTAG_DEVICES) {
        n = (uint8_t)NYAUSB_CMSIS_DAP_MAX_JTAG_DEVICES;
    }
    return n;
}

static bool interface_request(const nyausb_control_t *ctl,
                              const nyausb_cmsis_dap_t *dap)
{
    if ((ctl->setup.bmRequestType & NYAUSB_REQ_RECIP_MASK) !=
        NYAUSB_REQ_RECIP_INTERFACE) {
        return false;
    }
    if ((ctl->setup.wIndex & 0xFF00u) != 0u ||
        (uint8_t)(ctl->setup.wIndex & 0xFFu) != dap->interface) {
        return false;
    }
    return true;
}

static bool class_interface_request(const nyausb_control_t *ctl,
                                    const nyausb_cmsis_dap_t *dap)
{
    return interface_request(ctl, dap) &&
           (ctl->setup.bmRequestType & NYAUSB_REQ_TYPE_MASK) ==
               NYAUSB_REQ_TYPE_CLASS;
}

/* ------------------------------------------------------------------------- */
/* Function callbacks                                                        */
/* ------------------------------------------------------------------------- */

static nyausb_status_t dap_declare(nyausb_function_t *fn,
                                   nyausb_desc_builder_t *builder)
{
    nyausb_cmsis_dap_t *dap = (nyausb_cmsis_dap_t *)fn->ctx;
    nyausb_status_t status;

    status = nyausb_desc_declare(builder, 1u, NULL);
    if (status != NYAUSB_OK) {
        return status;
    }
    dap->interface_string_index = 0u;
    if (dap->config.interface_string.size > 0u) {
        status = nyausb_desc_add_string(builder,
                                        &dap->config.interface_string,
                                        &dap->interface_string_index);
    }
    return status;
}

static nyausb_status_t dap_describe(nyausb_function_t *fn,
                                    nyausb_desc_builder_t *builder)
{
    nyausb_cmsis_dap_t *dap = (nyausb_cmsis_dap_t *)fn->ctx;
    nyausb_ep_spec_t spec;
    nyausb_status_t status;
    uint8_t interface;
    uint8_t interval;

    if (dap->capabilities == 0u) {
        return NYAUSB_ERR_UNSUPPORTED;
    }
    interface = nyausb_function_interface(fn, 0u);
    if (interface == 0xFFu) {
        return NYAUSB_ERR_INVALID;
    }
    dap->interface = interface;
    dap->ep_in = NULL;
    dap->ep_out = NULL;
    interval = (dap->config.interval != 0u) ? dap->config.interval : 1u;

    dap->hid_desc[0] = 9u;
    dap->hid_desc[1] = 0x21u; /* HID descriptor */
    dap->hid_desc[2] = 0x11u; /* bcdHID 1.11 */
    dap->hid_desc[3] = 0x01u;
    dap->hid_desc[4] = 0u;    /* bCountryCode */
    dap->hid_desc[5] = 1u;    /* one report descriptor */
    dap->hid_desc[6] = 0x22u; /* Report descriptor */
    dap->hid_desc[7] = (uint8_t)(sizeof(s_report_desc) & 0xFFu);
    dap->hid_desc[8] = (uint8_t)(sizeof(s_report_desc) >> 8);

    status = nyausb_desc_interface(builder, interface, 0u,
                                   0x03u, 0u, 0u,
                                   dap->interface_string_index);
    if (status != NYAUSB_OK) {
        return status;
    }
    status = nyausb_desc_raw_ram(builder, dap->hid_desc,
                                 (uint16_t)sizeof(dap->hid_desc));
    if (status != NYAUSB_OK) {
        return status;
    }

    spec.type = NYAUSB_EP_TYPE_INTERRUPT;
    spec.direction = NYAUSB_EP_DIR_IN;
    spec.max_packet = DAP_PACKET_SIZE;
    spec.interval = interval;
    status = nyausb_desc_endpoint(builder, &spec, &dap->ep_in);
    if (status != NYAUSB_OK) {
        return status;
    }
    spec.direction = NYAUSB_EP_DIR_OUT;
    spec.max_packet = DAP_PACKET_SIZE;
    status = nyausb_desc_endpoint(builder, &spec, &dap->ep_out);
    return status;
}

static nyausb_status_t dap_control(nyausb_function_t *fn,
                                   nyausb_control_t *ctl)
{
    nyausb_cmsis_dap_t *dap = (nyausb_cmsis_dap_t *)fn->ctx;
    uint16_t w_value = ctl->setup.wValue;

    if (!interface_request(ctl, dap)) {
        return NYAUSB_ERR_STALL;
    }

    if (ctl->setup.bRequest == NYAUSB_REQ_GET_DESCRIPTOR) {
        uint8_t dtype = (uint8_t)(w_value >> 8);
        uint8_t index = (uint8_t)(w_value & 0xFFu);
        nyausb_rom_t rom;

        if ((ctl->setup.bmRequestType & NYAUSB_REQ_TYPE_MASK) !=
                NYAUSB_REQ_TYPE_STANDARD ||
            !nyausb_ctl_is_in(ctl) || index != 0u) {
            return NYAUSB_ERR_STALL;
        }
        if (dtype == 0x21u) {
            return nyausb_ctl_reply_ram(ctl, dap->hid_desc,
                                        (uint16_t)sizeof(dap->hid_desc));
        }
        if (dtype == 0x22u) {
            rom = nyausb_rom_ram(s_report_desc,
                                 (uint16_t)sizeof(s_report_desc));
            return nyausb_ctl_reply_rom(ctl, &rom,
                                        (uint16_t)sizeof(s_report_desc));
        }
        return NYAUSB_ERR_STALL;
    }

    if (!class_interface_request(ctl, dap)) {
        return NYAUSB_ERR_STALL;
    }

    switch (ctl->setup.bRequest) {
    case HID_REQ_GET_REPORT: {
        uint8_t report_type = (uint8_t)(w_value >> 8);
        uint8_t report_id = (uint8_t)(w_value & 0xFFu);

        if (!nyausb_ctl_is_in(ctl) || report_type != HID_REPORT_TYPE_FEATURE ||
            report_id != 0u) {
            return NYAUSB_ERR_STALL;
        }
        return nyausb_ctl_reply_ram(ctl, &dap->feature, 1u);
    }
    case HID_REQ_SET_REPORT: {
        uint8_t report_type = (uint8_t)(w_value >> 8);
        uint8_t report_id = (uint8_t)(w_value & 0xFFu);

        if (nyausb_ctl_is_in(ctl) || report_id != 0u ||
            (report_type != HID_REPORT_TYPE_FEATURE &&
             report_type != HID_REPORT_TYPE_OUTPUT) ||
            ctl->setup.wLength == 0u ||
            ctl->setup.wLength > (uint16_t)sizeof(dap->ctrl_buf)) {
            return NYAUSB_ERR_STALL;
        }
        return nyausb_ctl_receive(ctl, dap->ctrl_buf,
                                  (uint16_t)sizeof(dap->ctrl_buf));
    }
    case HID_REQ_GET_IDLE:
        if (!nyausb_ctl_is_in(ctl)) {
            return NYAUSB_ERR_STALL;
        }
        return nyausb_ctl_reply_ram(ctl, &dap->idle, 1u);
    case HID_REQ_SET_IDLE:
        if (nyausb_ctl_is_in(ctl) || ctl->setup.wLength != 0u) {
            return NYAUSB_ERR_STALL;
        }
        dap->idle = (uint8_t)(w_value >> 8);
        return NYAUSB_OK;
    case HID_REQ_GET_PROTOCOL:
        if (!nyausb_ctl_is_in(ctl)) {
            return NYAUSB_ERR_STALL;
        }
        return nyausb_ctl_reply_ram(ctl, &dap->protocol, 1u);
    case HID_REQ_SET_PROTOCOL:
        if (nyausb_ctl_is_in(ctl) || ctl->setup.wLength != 0u ||
            w_value > HID_PROTOCOL_REPORT) {
            return NYAUSB_ERR_STALL;
        }
        dap->protocol = (uint8_t)w_value;
        return NYAUSB_OK;
    default:
        return NYAUSB_ERR_STALL;
    }
}

static void dap_tx_start(nyausb_cmsis_dap_t *dap, const uint8_t *data,
                         uint8_t len);

static nyausb_status_t dap_control_data(nyausb_function_t *fn,
                                        nyausb_control_t *ctl,
                                        const uint8_t *data, uint16_t len);

static uint8_t dap_process_command(nyausb_cmsis_dap_t *dap,
                                   const uint8_t *req, uint8_t req_len,
                                   uint8_t *resp);

static nyausb_status_t dap_control_data(nyausb_function_t *fn,
                                        nyausb_control_t *ctl,
                                        const uint8_t *data, uint16_t len)
{
    nyausb_cmsis_dap_t *dap = (nyausb_cmsis_dap_t *)fn->ctx;
    uint16_t w_value = ctl->setup.wValue;
    uint8_t report_type = (uint8_t)(w_value >> 8);
    uint8_t report_id = (uint8_t)(w_value & 0xFFu);

    if (!class_interface_request(ctl, dap) ||
        ctl->setup.bRequest != HID_REQ_SET_REPORT || report_id != 0u ||
        len != ctl->setup.wLength) {
        return NYAUSB_ERR_STALL;
    }
    if (report_type == HID_REPORT_TYPE_FEATURE) {
        if (len < 1u) {
            return NYAUSB_ERR_STALL;
        }
        dap->feature = data[0];
        return NYAUSB_OK;
    }
    if (report_type == HID_REPORT_TYPE_OUTPUT) {
        uint8_t resp[DAP_PACKET_SIZE];
        uint8_t resp_len;

        /* Some hosts send HID output reports via control SET_REPORT. */
        if (len == 0u || len > DAP_PACKET_SIZE) {
            return NYAUSB_ERR_STALL;
        }
        resp_len = dap_process_command(dap, data, (uint8_t)len, resp);
        dap_tx_start(dap, resp, resp_len);
        return NYAUSB_OK;
    }
    return NYAUSB_ERR_STALL;
}

static void dap_try_flush_in(nyausb_cmsis_dap_t *dap)
{
    if (dap->active == 0u || dap->in_busy != 0u ||
        dap->resp_pending == 0u || dap->ep_in == NULL) {
        return;
    }
    dap->resp_pending = 0u;
    memset(dap->in_buf, 0, sizeof(dap->in_buf));
    memcpy(dap->in_buf, dap->resp_buf, dap->resp_len);
    if (nyausb_ep_write(dap->ep_in, dap->in_buf, DAP_PACKET_SIZE, 0u) ==
        NYAUSB_OK) {
        dap->in_busy = 1u;
    }
}

static void dap_tx_start(nyausb_cmsis_dap_t *dap, const uint8_t *data,
                         uint8_t len)
{
    if (len > DAP_PACKET_SIZE) {
        len = DAP_PACKET_SIZE;
    }
    if (dap->in_busy != 0u || dap->resp_pending != 0u) {
        memset(dap->resp_buf, 0, sizeof(dap->resp_buf));
        if (len > 0u) {
            memcpy(dap->resp_buf, data, len);
        }
        dap->resp_len = len;
        dap->resp_pending = 1u;
        return;
    }
    memset(dap->in_buf, 0, sizeof(dap->in_buf));
    if (len > 0u) {
        memcpy(dap->in_buf, data, len);
    }
    if (nyausb_ep_write(dap->ep_in, dap->in_buf, DAP_PACKET_SIZE, 0u) ==
        NYAUSB_OK) {
        dap->in_busy = 1u;
    }
}

static void dap_handle_request(nyausb_cmsis_dap_t *dap, const uint8_t *req,
                               uint8_t req_len)
{
    uint8_t resp[DAP_PACKET_SIZE];
    uint8_t resp_len;

    if (req_len == 0u || dap->active == 0u) {
        return;
    }
    if (req_len > DAP_PACKET_SIZE) {
        req_len = DAP_PACKET_SIZE;
    }
    memset(resp, 0, sizeof(resp));
    resp_len = dap_process_command(dap, req, req_len, resp);
    dap_tx_start(dap, resp, resp_len);
}

static nyausb_status_t dap_configured(nyausb_function_t *fn, bool configured)
{
    nyausb_cmsis_dap_t *dap = (nyausb_cmsis_dap_t *)fn->ctx;

    dap->in_busy = 0u;
    dap->out_busy = 0u;
    dap->resp_pending = 0u;
    dap->idle = 0u;
    dap->protocol = HID_PROTOCOL_REPORT;

    if (!configured) {
        if (dap->debug_port != NYAUSB_CMSIS_DAP_PORT_DISABLED &&
            dap->callbacks.connect != NULL) {
            (void)dap->callbacks.connect(dap, dap->user,
                                         NYAUSB_CMSIS_DAP_PORT_DISABLED);
        }
        dap->debug_port = NYAUSB_CMSIS_DAP_PORT_DISABLED;
        dap->active = 0u;
        return NYAUSB_OK;
    }
    if (dap->ep_in == NULL || dap->ep_out == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    dap->debug_port = NYAUSB_CMSIS_DAP_PORT_DISABLED;
    dap->swd_turnaround = 1u;
    dap->swd_data_phase = 0u;
    dap->transfer_idle_cycles = 0u;
    dap->retry_count = 100u;
    dap->match_retry = 0u;
    dap->match_mask = 0u;
    dap->jtag_count = 0u;
    dap->jtag_index = 0u;
    dap->active = 1u;
    if (nyausb_ep_read(dap->ep_out, dap->out_buf, DAP_PACKET_SIZE, 0u) ==
        NYAUSB_OK) {
        dap->out_busy = 1u;
    }
    return NYAUSB_OK;
}

static void dap_ep_complete(nyausb_function_t *fn, nyausb_ep_t *ep,
                            nyausb_status_t status, uint16_t transferred)
{
    nyausb_cmsis_dap_t *dap = (nyausb_cmsis_dap_t *)fn->ctx;

    if (ep == dap->ep_in) {
        dap->in_busy = 0u;
        dap_try_flush_in(dap);
    } else if (ep == dap->ep_out) {
        dap->out_busy = 0u;
        if (status == NYAUSB_XFER_OK && transferred > 0u) {
            dap_handle_request(dap, dap->out_buf,
                               (uint8_t)((transferred > DAP_PACKET_SIZE)
                                             ? DAP_PACKET_SIZE
                                             : transferred));
        }
        if (status != NYAUSB_XFER_STALL && dap->active != 0u) {
            if (nyausb_ep_read(dap->ep_out, dap->out_buf,
                               DAP_PACKET_SIZE, 0u) == NYAUSB_OK) {
                dap->out_busy = 1u;
            }
        }
    }
}

static void dap_ep_halt(nyausb_function_t *fn, nyausb_ep_t *ep, bool halted)
{
    nyausb_cmsis_dap_t *dap = (nyausb_cmsis_dap_t *)fn->ctx;

    if (halted) {
        if (ep == dap->ep_in) {
            dap->in_busy = 0u;
        } else if (ep == dap->ep_out) {
            dap->out_busy = 0u;
        }
        return;
    }
    if (ep == dap->ep_out && dap->active != 0u) {
        if (nyausb_ep_read(dap->ep_out, dap->out_buf, DAP_PACKET_SIZE, 0u) ==
            NYAUSB_OK) {
            dap->out_busy = 1u;
        }
    } else if (ep == dap->ep_in) {
        dap_try_flush_in(dap);
    }
}

static const nyausb_function_ops_t dap_ops = {
    dap_declare,
    dap_describe,
    dap_control,
    dap_control_data,
    dap_configured,
    NULL, /* set_interface */
    dap_ep_complete,
    dap_ep_halt,
    NULL, /* sof */
    NULL, /* suspend */
    NULL  /* resume */
};

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

void nyausb_cmsis_dap_init(nyausb_cmsis_dap_t *dap, void *user,
                           const nyausb_cmsis_dap_config_t *config,
                           const nyausb_cmsis_dap_callbacks_t *callbacks)
{
    uint8_t caps = 0u;
    uint8_t avail = 0u;

    if (dap == NULL) {
        return;
    }
    memset(dap, 0, sizeof(*dap));
    dap->function.ops = &dap_ops;
    dap->function.ctx = dap;
    dap->user = user;
    if (config != NULL) {
        dap->config = *config;
    }
    if (callbacks != NULL) {
        dap->callbacks = *callbacks;
    }
    if (dap->callbacks.connect != NULL &&
        dap->callbacks.set_pins != NULL &&
        dap->callbacks.set_clock != NULL &&
        dap->callbacks.swj_sequence != NULL &&
        dap->callbacks.swd_transfer != NULL) {
        avail |= NYAUSB_CMSIS_DAP_CAP_SWD;
    }
    if (dap->callbacks.connect != NULL &&
        dap->callbacks.jtag_sequence != NULL &&
        dap->callbacks.jtag_ir != NULL &&
        dap->callbacks.jtag_idcode != NULL &&
        dap->callbacks.jtag_write_abort != NULL &&
        dap->callbacks.jtag_transfer != NULL) {
        avail |= NYAUSB_CMSIS_DAP_CAP_JTAG;
    }
    caps = (dap->config.capabilities != 0u) ? dap->config.capabilities
                                            : avail;
    dap->capabilities = (uint8_t)(caps & avail);
    dap->protocol = HID_PROTOCOL_REPORT;
    dap->swd_turnaround = 1u;
    dap->retry_count = 100u;
}

bool nyausb_cmsis_dap_is_configured(const nyausb_cmsis_dap_t *dap)
{
    return dap != NULL && dap->active != 0u;
}

uint8_t nyausb_cmsis_dap_port(const nyausb_cmsis_dap_t *dap)
{
    return (dap != NULL) ? dap->debug_port : NYAUSB_CMSIS_DAP_PORT_DISABLED;
}

/* ------------------------------------------------------------------------- */
/* CMSIS-DAP command processor                                               */
/* ------------------------------------------------------------------------- */

static uint8_t info_string(nyausb_rom_t rom, const char *def, uint8_t *dst,
                           uint8_t max_len)
{
    uint16_t n;

    if (rom.size == 0u || rom.read == NULL) {
        if (def == NULL) {
            return 0u;
        }
        n = (uint16_t)strlen(def);
        if (n > max_len) {
            n = max_len;
        }
        memcpy(dst, def, n);
        if (n < max_len) {
            dst[n] = 0u;
            n++;
        }
        return (uint8_t)n;
    }
    n = rom.size;
    if (n > max_len) {
        n = max_len;
    }
    n = nyausb_rom_read(&rom, 0u, dst, n);
    if (n < max_len) {
        dst[n] = 0u;
        n++;
    }
    return (uint8_t)n;
}

static uint8_t swd_retry(nyausb_cmsis_dap_t *dap, uint32_t request,
                         uint32_t *data)
{
    uint16_t retry = dap->retry_count;
    uint8_t ack;

    ack = dap->callbacks.swd_transfer(dap, dap->user, request, data);
    while (ack == NYAUSB_CMSIS_DAP_ACK_WAIT && retry != 0u) {
        retry--;
        ack = dap->callbacks.swd_transfer(dap, dap->user, request, data);
    }
    return ack;
}

static uint8_t jtag_retry(nyausb_cmsis_dap_t *dap, uint32_t request,
                          uint32_t *data)
{
    uint16_t retry = dap->retry_count;
    uint8_t ack;

    ack = dap->callbacks.jtag_transfer(dap, dap->user, request, data);
    while (ack == NYAUSB_CMSIS_DAP_ACK_WAIT && retry != 0u) {
        retry--;
        ack = dap->callbacks.jtag_transfer(dap, dap->user, request, data);
    }
    return ack;
}

static void jtag_select_ir(nyausb_cmsis_dap_t *dap, uint32_t *ir,
                           uint32_t target)
{
    if (*ir != target) {
        *ir = target;
        dap->callbacks.jtag_ir(dap, dap->user, target);
    }
}

static bool append_u32(uint8_t *resp, uint8_t *pos, uint32_t value)
{
    if ((uint16_t)*pos + 4u > (uint16_t)DAP_PACKET_SIZE) {
        return false;
    }
    wr32(resp + *pos, value);
    *pos = (uint8_t)(*pos + 4u);
    return true;
}

static uint8_t cmd_info(nyausb_cmsis_dap_t *dap, const uint8_t *req,
                        uint8_t *resp)
{
    uint8_t id = (uint8_t)((req[1]) & 0xFFu);
    uint8_t *dst = resp + 2u;
    uint8_t max_len = (uint8_t)(DAP_PACKET_SIZE - 2u);
    uint8_t len = 0u;

    resp[0] = DAP_CMD_INFO;
    switch (id) {
    case DAP_ID_VENDOR:
        len = info_string(dap->config.vendor, "nyausb", dst, max_len);
        break;
    case DAP_ID_PRODUCT:
        len = info_string(dap->config.product, "CMSIS-DAP", dst, max_len);
        break;
    case DAP_ID_SER_NUM:
        len = info_string(dap->config.serial, "0000", dst, max_len);
        break;
    case DAP_ID_FW_VER:
        len = info_string(dap->config.fw_version, "1.0", dst, max_len);
        break;
    case DAP_ID_DEVICE_VENDOR:
        len = info_string(dap->config.device_vendor, NULL, dst, max_len);
        break;
    case DAP_ID_DEVICE_NAME:
        len = info_string(dap->config.device_name, NULL, dst, max_len);
        break;
    case DAP_ID_CAPABILITIES:
        dst[0] = 0u;
        if ((dap->capabilities & NYAUSB_CMSIS_DAP_CAP_SWD) != 0u) {
            dst[0] |= (uint8_t)(1u << 0);
        }
        if ((dap->capabilities & NYAUSB_CMSIS_DAP_CAP_JTAG) != 0u) {
            dst[0] |= (uint8_t)(1u << 1);
        }
        len = 1u;
        break;
    case DAP_ID_PACKET_COUNT:
        dst[0] = 1u;
        len = 1u;
        break;
    case DAP_ID_PACKET_SIZE:
        dst[0] = (uint8_t)(DAP_PACKET_SIZE & 0xFFu);
        dst[1] = (uint8_t)(DAP_PACKET_SIZE >> 8);
        len = 2u;
        break;
    default:
        break;
    }
    resp[1] = len;
    return (uint8_t)(2u + len);
}

static uint8_t cmd_host_status(nyausb_cmsis_dap_t *dap, const uint8_t *req,
                               uint8_t *resp)
{
    uint8_t led_type = req[1];
    uint8_t value = req[2];

    resp[0] = DAP_CMD_HOST_STATUS;
    if (led_type > 1u) {
        resp[1] = NYAUSB_CMSIS_DAP_ERROR;
        return 2u;
    }
    if (dap->callbacks.led != NULL) {
        dap->callbacks.led(dap, dap->user, led_type, (value & 1u) != 0u);
    }
    resp[1] = NYAUSB_CMSIS_DAP_OK;
    return 2u;
}

static uint8_t cmd_connect(nyausb_cmsis_dap_t *dap, const uint8_t *req,
                           uint8_t *resp)
{
    uint8_t port = req[1];
    uint8_t selected = 0u;

    resp[0] = DAP_CMD_CONNECT;
    if (port == NYAUSB_CMSIS_DAP_PORT_AUTODETECT) {
        if ((dap->capabilities & NYAUSB_CMSIS_DAP_CAP_SWD) != 0u) {
            port = NYAUSB_CMSIS_DAP_PORT_SWD;
        } else if ((dap->capabilities & NYAUSB_CMSIS_DAP_CAP_JTAG) != 0u) {
            port = NYAUSB_CMSIS_DAP_PORT_JTAG;
        }
    }
    if (port == NYAUSB_CMSIS_DAP_PORT_SWD &&
        (dap->capabilities & NYAUSB_CMSIS_DAP_CAP_SWD) != 0u) {
        selected = NYAUSB_CMSIS_DAP_PORT_SWD;
    } else if (port == NYAUSB_CMSIS_DAP_PORT_JTAG &&
               (dap->capabilities & NYAUSB_CMSIS_DAP_CAP_JTAG) != 0u) {
        selected = NYAUSB_CMSIS_DAP_PORT_JTAG;
    }
    if (selected != 0u && dap->callbacks.connect != NULL) {
        selected = dap->callbacks.connect(dap, dap->user, selected);
    } else {
        selected = 0u;
    }
    dap->debug_port = selected;
    resp[1] = selected;
    return 2u;
}

static uint8_t cmd_disconnect(nyausb_cmsis_dap_t *dap, uint8_t *resp)
{
    if (dap->callbacks.connect != NULL) {
        (void)dap->callbacks.connect(dap, dap->user,
                                     NYAUSB_CMSIS_DAP_PORT_DISABLED);
    }
    dap->debug_port = NYAUSB_CMSIS_DAP_PORT_DISABLED;
    resp[0] = DAP_CMD_DISCONNECT;
    resp[1] = NYAUSB_CMSIS_DAP_OK;
    return 2u;
}

static uint8_t cmd_transfer_configure(nyausb_cmsis_dap_t *dap,
                                      const uint8_t *req, uint8_t *resp)
{
    resp[0] = DAP_CMD_TRANSFER_CONFIGURE;
    dap->transfer_idle_cycles = req[1];
    dap->retry_count = rd16(req + 2);
    dap->match_retry = rd16(req + 4);
    resp[1] = NYAUSB_CMSIS_DAP_OK;
    return 2u;
}

static uint8_t cmd_swj_pins(nyausb_cmsis_dap_t *dap, const uint8_t *req,
                            uint8_t *resp)
{
    uint8_t value = req[1];
    uint8_t select = req[2];
    uint32_t wait = rd32(req + 3);
    uint8_t pins;

    resp[0] = DAP_CMD_SWJ_PINS;
    if (dap->callbacks.set_pins == NULL) {
        resp[1] = 0u;
        return 2u;
    }
    pins = dap->callbacks.set_pins(dap, dap->user, value, select);
    if (wait != 0u && dap->callbacks.delay_us != NULL) {
        uint32_t elapsed = 0u;
        uint32_t step = (wait > 1000u) ? 10u : 1u;

        if (wait > 3000000u) {
            wait = 3000000u;
        }
        while (((pins & select) != (value & select)) && elapsed < wait) {
            dap->callbacks.delay_us(dap, dap->user, step);
            elapsed += step;
            pins = dap->callbacks.set_pins(dap, dap->user, value, select);
        }
    }
    resp[1] = pins;
    return 2u;
}

static uint8_t cmd_swj_clock(nyausb_cmsis_dap_t *dap, const uint8_t *req,
                             uint8_t *resp)
{
    uint32_t clock = rd32(req + 1);
    nyausb_status_t status = NYAUSB_ERR_INVALID;

    resp[0] = DAP_CMD_SWJ_CLOCK;
    if (clock != 0u && dap->callbacks.set_clock != NULL) {
        status = dap->callbacks.set_clock(dap, dap->user, clock);
    }
    resp[1] = (status == NYAUSB_OK) ? NYAUSB_CMSIS_DAP_OK
                                    : NYAUSB_CMSIS_DAP_ERROR;
    return 2u;
}

static uint8_t cmd_swj_sequence(nyausb_cmsis_dap_t *dap, const uint8_t *req,
                                uint8_t req_len, uint8_t *resp)
{
    uint32_t count = req[1];
    uint32_t bytes;

    resp[0] = DAP_CMD_SWJ_SEQUENCE;
    if (count == 0u) {
        count = 256u;
    }
    bytes = (count + 7u) / 8u;
    if (req_len < 2u + bytes || dap->callbacks.swj_sequence == NULL) {
        resp[1] = NYAUSB_CMSIS_DAP_ERROR;
        return 2u;
    }
    dap->callbacks.swj_sequence(dap, dap->user, count, req + 2u);
    resp[1] = NYAUSB_CMSIS_DAP_OK;
    return 2u;
}

static uint8_t cmd_swd_configure(nyausb_cmsis_dap_t *dap, const uint8_t *req,
                                 uint8_t *resp)
{
    uint8_t value = req[1];

    resp[0] = DAP_CMD_SWD_CONFIGURE;
    if ((dap->capabilities & NYAUSB_CMSIS_DAP_CAP_SWD) == 0u) {
        resp[1] = NYAUSB_CMSIS_DAP_ERROR;
        return 2u;
    }
    dap->swd_turnaround = (uint8_t)((value & 0x03u) + 1u);
    dap->swd_data_phase = (uint8_t)(((value & 0x04u) != 0u) ? 1u : 0u);
    if (dap->callbacks.swd_configure != NULL) {
        dap->callbacks.swd_configure(dap, dap->user, dap->swd_turnaround,
                                     dap->swd_data_phase != 0u);
    }
    resp[1] = NYAUSB_CMSIS_DAP_OK;
    return 2u;
}

static uint8_t cmd_delay(nyausb_cmsis_dap_t *dap, const uint8_t *req,
                         uint8_t *resp)
{
    uint16_t delay = rd16(req + 1);

    resp[0] = DAP_CMD_DELAY;
    if (dap->callbacks.delay_us != NULL) {
        dap->callbacks.delay_us(dap, dap->user, delay);
    }
    resp[1] = NYAUSB_CMSIS_DAP_OK;
    return 2u;
}

static uint8_t cmd_reset_target(nyausb_cmsis_dap_t *dap, uint8_t *resp)
{
    resp[0] = DAP_CMD_RESET_TARGET;
    resp[1] = NYAUSB_CMSIS_DAP_OK;
    resp[2] = (dap->callbacks.reset_target != NULL)
                  ? dap->callbacks.reset_target(dap, dap->user)
                  : 0u;
    return 3u;
}

static uint8_t cmd_swd_transfer(nyausb_cmsis_dap_t *dap, const uint8_t *req,
                                uint8_t req_len, uint8_t *resp)
{
    uint8_t in_pos = 3u;
    uint8_t out_pos = 3u;
    uint8_t count;
    uint8_t done = 0u;
    uint8_t status = 0u;
    bool post_read = false;
    bool check_write = false;
    uint32_t data = 0u;

    resp[0] = DAP_CMD_TRANSFER;
    count = req[2];
    while (done < count) {
        uint8_t request;
        uint8_t ack;

        if (in_pos >= req_len) {
            status = NYAUSB_CMSIS_DAP_ACK_ERROR;
            break;
        }
        request = req[in_pos++];
        if ((request & NYAUSB_CMSIS_DAP_XFER_RNW) != 0u) {
            if (post_read) {
                if ((request & (NYAUSB_CMSIS_DAP_XFER_APNDP |
                                NYAUSB_CMSIS_DAP_XFER_MATCH_VALUE)) ==
                    NYAUSB_CMSIS_DAP_XFER_APNDP) {
                    ack = swd_retry(dap, request, &data);
                } else {
                    ack = swd_retry(dap, DP_RDBUFF |
                                             NYAUSB_CMSIS_DAP_XFER_RNW, &data);
                    post_read = false;
                }
                status = ack;
                if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                    break;
                }
                if (!append_u32(resp, &out_pos, data)) {
                    status = NYAUSB_CMSIS_DAP_ACK_ERROR;
                    break;
                }
            }
            if ((request & NYAUSB_CMSIS_DAP_XFER_MATCH_VALUE) != 0u) {
                uint32_t match_value;
                uint16_t match_retry = dap->match_retry;

                if ((uint16_t)in_pos + 4u > (uint16_t)req_len) {
                    status = NYAUSB_CMSIS_DAP_ACK_ERROR;
                    break;
                }
                match_value = rd32(req + in_pos);
                in_pos = (uint8_t)(in_pos + 4u);
                if ((request & NYAUSB_CMSIS_DAP_XFER_APNDP) != 0u) {
                    ack = swd_retry(dap, request, NULL);
                    status = ack;
                    if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                        break;
                    }
                }
                do {
                    ack = swd_retry(dap, request, &data);
                    status = ack;
                    if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                        break;
                    }
                    if ((data & dap->match_mask) == match_value) {
                        break;
                    }
                    if (match_retry == 0u) {
                        break;
                    }
                    match_retry--;
                } while (true);
                if (status == NYAUSB_CMSIS_DAP_ACK_OK &&
                    ((data & dap->match_mask) != match_value)) {
                    status |= NYAUSB_CMSIS_DAP_ACK_MISMATCH;
                }
                if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                    break;
                }
            } else if ((request & NYAUSB_CMSIS_DAP_XFER_APNDP) != 0u) {
                if (!post_read) {
                    ack = swd_retry(dap, request, NULL);
                    status = ack;
                    if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                        break;
                    }
                    post_read = true;
                }
            } else {
                ack = swd_retry(dap, request, &data);
                status = ack;
                if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                    break;
                }
                if (!append_u32(resp, &out_pos, data)) {
                    status = NYAUSB_CMSIS_DAP_ACK_ERROR;
                    break;
                }
            }
            check_write = false;
        } else {
            if (post_read) {
                uint8_t ack;

                ack = swd_retry(dap, DP_RDBUFF |
                                         NYAUSB_CMSIS_DAP_XFER_RNW, &data);
                status = ack;
                if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                    break;
                }
                if (!append_u32(resp, &out_pos, data)) {
                    status = NYAUSB_CMSIS_DAP_ACK_ERROR;
                    break;
                }
                post_read = false;
            }
            if ((uint16_t)in_pos + 4u > (uint16_t)req_len) {
                status = NYAUSB_CMSIS_DAP_ACK_ERROR;
                break;
            }
            data = rd32(req + in_pos);
            in_pos = (uint8_t)(in_pos + 4u);
            if ((request & NYAUSB_CMSIS_DAP_XFER_MATCH_MASK) != 0u) {
                dap->match_mask = data;
                status = NYAUSB_CMSIS_DAP_ACK_OK;
            } else {
                uint8_t ack = swd_retry(dap, request, &data);
                status = ack;
                if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                    break;
                }
                check_write = true;
            }
        }
        done++;
    }

    if (status == NYAUSB_CMSIS_DAP_ACK_OK) {
        if (post_read) {
            uint8_t ack;
            ack = swd_retry(dap, DP_RDBUFF | NYAUSB_CMSIS_DAP_XFER_RNW,
                            &data);
            status = ack;
            if (status == NYAUSB_CMSIS_DAP_ACK_OK) {
                (void)append_u32(resp, &out_pos, data);
            }
        } else if (check_write) {
            uint8_t ack;
            ack = swd_retry(dap, DP_RDBUFF | NYAUSB_CMSIS_DAP_XFER_RNW,
                            NULL);
            status = ack;
        }
    }
    resp[1] = done;
    resp[2] = status;
    return out_pos;
}

static uint8_t cmd_swd_transfer_block(nyausb_cmsis_dap_t *dap,
                                      const uint8_t *req, uint8_t req_len,
                                      uint8_t *resp)
{
    uint8_t in_pos = 5u;
    uint8_t out_pos = 4u;
    uint16_t count;
    uint16_t done = 0u;
    uint8_t status = 0u;
    uint8_t request;
    uint32_t data = 0u;

    resp[0] = DAP_CMD_TRANSFER_BLOCK;
    count = rd16(req + 2);
    request = req[4];
    if (count == 0u) {
        resp[3] = 0u;
        return 4u;
    }
    if ((request & NYAUSB_CMSIS_DAP_XFER_RNW) != 0u) {
        if ((request & NYAUSB_CMSIS_DAP_XFER_APNDP) != 0u) {
            status = swd_retry(dap, request, NULL);
            if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                goto done;
            }
        }
        while (done < count) {
            uint8_t ack;
            uint32_t req_value = request;

            if ((done + 1u) == count &&
                (request & NYAUSB_CMSIS_DAP_XFER_APNDP) != 0u) {
                req_value = DP_RDBUFF | NYAUSB_CMSIS_DAP_XFER_RNW;
            }
            ack = swd_retry(dap, req_value, &data);
            status = ack;
            if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                break;
            }
            if (!append_u32(resp, &out_pos, data)) {
                status = NYAUSB_CMSIS_DAP_ACK_ERROR;
                break;
            }
            done++;
        }
    } else {
        while (done < count) {
            uint8_t ack;

            if ((uint16_t)in_pos + 4u > (uint16_t)req_len) {
                status = NYAUSB_CMSIS_DAP_ACK_ERROR;
                break;
            }
            data = rd32(req + in_pos);
            in_pos = (uint8_t)(in_pos + 4u);
            ack = swd_retry(dap, request, &data);
            status = ack;
            if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                break;
            }
            done++;
        }
        if (status == NYAUSB_CMSIS_DAP_ACK_OK || done == count) {
            status = swd_retry(dap, DP_RDBUFF | NYAUSB_CMSIS_DAP_XFER_RNW,
                               NULL);
        }
    }
done:
    resp[1] = (uint8_t)(done & 0xFFu);
    resp[2] = (uint8_t)(done >> 8);
    resp[3] = status;
    return out_pos;
}

static uint8_t cmd_swd_abort(nyausb_cmsis_dap_t *dap, const uint8_t *req,
                             uint8_t *resp)
{
    uint32_t data;

    resp[0] = DAP_CMD_WRITE_ABORT;
    if (dap->debug_port != NYAUSB_CMSIS_DAP_PORT_SWD) {
        resp[1] = NYAUSB_CMSIS_DAP_ERROR;
        return 2u;
    }
    data = rd32(req + 2);
    (void)dap->callbacks.swd_transfer(dap, dap->user, DP_ABORT, &data);
    resp[1] = NYAUSB_CMSIS_DAP_OK;
    return 2u;
}

static uint8_t cmd_jtag_sequence(nyausb_cmsis_dap_t *dap,
                                 const uint8_t *req, uint8_t req_len,
                                 uint8_t *resp)
{
    uint8_t in_pos = 2u;
    uint8_t out_pos = 2u;
    uint8_t seq_count = req[1];

    resp[0] = DAP_CMD_JTAG_SEQUENCE;
    resp[1] = NYAUSB_CMSIS_DAP_OK;
    if ((dap->capabilities & NYAUSB_CMSIS_DAP_CAP_JTAG) == 0u ||
        dap->callbacks.jtag_sequence == NULL) {
        resp[1] = NYAUSB_CMSIS_DAP_ERROR;
        return 2u;
    }
    while (seq_count-- != 0u) {
        uint8_t info;
        uint8_t bits;
        uint8_t bytes;
        uint8_t *tdo_dst = NULL;

        if (in_pos >= req_len) {
            resp[1] = NYAUSB_CMSIS_DAP_ERROR;
            return 2u;
        }
        info = req[in_pos++];
        bits = (uint8_t)(info & JTAG_SEQUENCE_TCK);
        if (bits == 0u) {
            bits = 64u;
        }
        bytes = (uint8_t)((bits + 7u) / 8u);
        if ((uint16_t)in_pos + bytes > (uint16_t)req_len) {
            resp[1] = NYAUSB_CMSIS_DAP_ERROR;
            return 2u;
        }
        if ((info & JTAG_SEQUENCE_TDO) != 0u) {
            if ((uint16_t)out_pos + bytes > (uint16_t)DAP_PACKET_SIZE) {
                resp[1] = NYAUSB_CMSIS_DAP_ERROR;
                return 2u;
            }
            tdo_dst = resp + out_pos;
            out_pos = (uint8_t)(out_pos + bytes);
        }
        dap->callbacks.jtag_sequence(dap, dap->user, info, req + in_pos,
                                     tdo_dst);
        in_pos = (uint8_t)(in_pos + bytes);
    }
    return out_pos;
}

static uint8_t cmd_jtag_configure(nyausb_cmsis_dap_t *dap,
                                  const uint8_t *req, uint8_t req_len,
                                  uint8_t *resp)
{
    uint8_t count = req[1];
    uint8_t n;
    uint16_t bits = 0u;

    resp[0] = DAP_CMD_JTAG_CONFIGURE;
    if (count > jtag_limit(dap) ||
        (uint16_t)req_len < (uint16_t)2u + (uint16_t)count) {
        resp[1] = NYAUSB_CMSIS_DAP_ERROR;
        return 2u;
    }
    dap->jtag_count = count;
    for (n = 0u; n < count; n++) {
        uint8_t length = req[2u + n];
        dap->jtag_ir_length[n] = length;
        dap->jtag_ir_before[n] = bits;
        bits = (uint16_t)(bits + length);
    }
    for (n = 0u; n < count; n++) {
        bits = (uint16_t)(bits - dap->jtag_ir_length[n]);
        dap->jtag_ir_after[n] = bits;
    }
    resp[1] = NYAUSB_CMSIS_DAP_OK;
    return 2u;
}

static uint8_t cmd_jtag_idcode(nyausb_cmsis_dap_t *dap, const uint8_t *req,
                               uint8_t *resp)
{
    uint8_t index = req[1];
    uint32_t id;

    resp[0] = DAP_CMD_JTAG_IDCODE;
    if (dap->debug_port != NYAUSB_CMSIS_DAP_PORT_JTAG ||
        index >= dap->jtag_count ||
        (dap->capabilities & NYAUSB_CMSIS_DAP_CAP_JTAG) == 0u) {
        resp[1] = NYAUSB_CMSIS_DAP_ERROR;
        return 2u;
    }
    dap->jtag_index = index;
    dap->callbacks.jtag_ir(dap, dap->user, JTAG_IDCODE);
    id = dap->callbacks.jtag_idcode(dap, dap->user);
    resp[1] = NYAUSB_CMSIS_DAP_OK;
    wr32(resp + 2, id);
    return 6u;
}

static uint8_t cmd_jtag_transfer(nyausb_cmsis_dap_t *dap,
                                 const uint8_t *req, uint8_t req_len,
                                 uint8_t *resp)
{
    uint8_t in_pos = 3u;
    uint8_t out_pos = 3u;
    uint8_t count = req[2];
    uint8_t done = 0u;
    uint8_t status = 0u;
    uint32_t ir = 0u;
    bool post_read = false;
    uint32_t data = 0u;

    resp[0] = DAP_CMD_TRANSFER;
    dap->jtag_index = req[1];
    if (dap->jtag_index >= dap->jtag_count) {
        resp[1] = 0u;
        resp[2] = 0u;
        return 3u;
    }
    while (done < count) {
        uint8_t request;
        uint8_t ack;
        uint32_t request_ir;

        if (in_pos >= req_len) {
            status = NYAUSB_CMSIS_DAP_ACK_ERROR;
            break;
        }
        request = req[in_pos++];
        request_ir = ((request & NYAUSB_CMSIS_DAP_XFER_APNDP) != 0u)
                         ? JTAG_APACC
                         : JTAG_DPACC;
        if ((request & NYAUSB_CMSIS_DAP_XFER_RNW) != 0u) {
            if (post_read) {
                if (ir == request_ir &&
                    (request & NYAUSB_CMSIS_DAP_XFER_MATCH_VALUE) == 0u) {
                    ack = jtag_retry(dap, request, &data);
                } else {
                    jtag_select_ir(dap, &ir, JTAG_DPACC);
                    ack = jtag_retry(dap, DP_RDBUFF |
                                             NYAUSB_CMSIS_DAP_XFER_RNW, &data);
                    post_read = false;
                }
                status = ack;
                if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                    break;
                }
                if (!append_u32(resp, &out_pos, data)) {
                    status = NYAUSB_CMSIS_DAP_ACK_ERROR;
                    break;
                }
            }
            if ((request & NYAUSB_CMSIS_DAP_XFER_MATCH_VALUE) != 0u) {
                uint32_t match_value;
                uint16_t match_retry = dap->match_retry;

                if ((uint16_t)in_pos + 4u > (uint16_t)req_len) {
                    status = NYAUSB_CMSIS_DAP_ACK_ERROR;
                    break;
                }
                match_value = rd32(req + in_pos);
                in_pos = (uint8_t)(in_pos + 4u);
                jtag_select_ir(dap, &ir, request_ir);
                ack = jtag_retry(dap, request, NULL);
                status = ack;
                if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                    break;
                }
                do {
                    ack = jtag_retry(dap, request, &data);
                    status = ack;
                    if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                        break;
                    }
                    if ((data & dap->match_mask) == match_value) {
                        break;
                    }
                    if (match_retry == 0u) {
                        break;
                    }
                    match_retry--;
                } while (true);
                if (status == NYAUSB_CMSIS_DAP_ACK_OK &&
                    ((data & dap->match_mask) != match_value)) {
                    status |= NYAUSB_CMSIS_DAP_ACK_MISMATCH;
                }
                if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                    break;
                }
            } else if (!post_read) {
                jtag_select_ir(dap, &ir, request_ir);
                ack = jtag_retry(dap, request, NULL);
                status = ack;
                if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                    break;
                }
                post_read = true;
            }
        } else {
            if (post_read) {
                jtag_select_ir(dap, &ir, JTAG_DPACC);
                {
                    uint8_t ack2 = jtag_retry(dap, DP_RDBUFF |
                                                     NYAUSB_CMSIS_DAP_XFER_RNW,
                                              &data);
                    status = ack2;
                }
                if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                    break;
                }
                if (!append_u32(resp, &out_pos, data)) {
                    status = NYAUSB_CMSIS_DAP_ACK_ERROR;
                    break;
                }
                post_read = false;
            }
            if ((uint16_t)in_pos + 4u > (uint16_t)req_len) {
                status = NYAUSB_CMSIS_DAP_ACK_ERROR;
                break;
            }
            data = rd32(req + in_pos);
            in_pos = (uint8_t)(in_pos + 4u);
            if ((request & NYAUSB_CMSIS_DAP_XFER_MATCH_MASK) != 0u) {
                dap->match_mask = data;
                status = NYAUSB_CMSIS_DAP_ACK_OK;
            } else {
                uint8_t ack3;
                jtag_select_ir(dap, &ir, request_ir);
                ack3 = jtag_retry(dap, request, &data);
                status = ack3;
                if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                    break;
                }
            }
        }
        done++;
    }
    if (status == NYAUSB_CMSIS_DAP_ACK_OK) {
        jtag_select_ir(dap, &ir, JTAG_DPACC);
        if (post_read) {
            uint8_t ack = jtag_retry(dap, DP_RDBUFF |
                                             NYAUSB_CMSIS_DAP_XFER_RNW, &data);
            status = ack;
            if (status == NYAUSB_CMSIS_DAP_ACK_OK) {
                (void)append_u32(resp, &out_pos, data);
            }
        } else {
            status = jtag_retry(dap, DP_RDBUFF |
                                        NYAUSB_CMSIS_DAP_XFER_RNW, NULL);
        }
    }
    resp[1] = done;
    resp[2] = status;
    return out_pos;
}

static uint8_t cmd_jtag_transfer_block(nyausb_cmsis_dap_t *dap,
                                       const uint8_t *req, uint8_t req_len,
                                       uint8_t *resp)
{
    uint8_t in_pos = 5u;
    uint8_t out_pos = 4u;
    uint16_t count = rd16(req + 2);
    uint16_t done = 0u;
    uint8_t status = 0u;
    uint8_t request = req[4];
    uint32_t ir;
    uint32_t data = 0u;

    resp[0] = DAP_CMD_TRANSFER_BLOCK;
    dap->jtag_index = req[1];
    if (dap->jtag_index >= dap->jtag_count) {
        resp[1] = 0u;
        resp[2] = 0u;
        resp[3] = 0u;
        return 4u;
    }
    if (count == 0u) {
        resp[3] = 0u;
        return 4u;
    }
    ir = ((request & NYAUSB_CMSIS_DAP_XFER_APNDP) != 0u) ? JTAG_APACC
                                                          : JTAG_DPACC;
    dap->callbacks.jtag_ir(dap, dap->user, ir);
    if ((request & NYAUSB_CMSIS_DAP_XFER_RNW) != 0u) {
        status = jtag_retry(dap, request, NULL);
        if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
            goto done;
        }
        while (done < count) {
            uint8_t ack;
            uint32_t req_value = request;

            if ((done + 1u) == count) {
                if (ir != JTAG_DPACC) {
                    ir = JTAG_DPACC;
                    dap->callbacks.jtag_ir(dap, dap->user, ir);
                }
                req_value = DP_RDBUFF | NYAUSB_CMSIS_DAP_XFER_RNW;
            }
            ack = jtag_retry(dap, req_value, &data);
            status = ack;
            if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                break;
            }
            if (!append_u32(resp, &out_pos, data)) {
                status = NYAUSB_CMSIS_DAP_ACK_ERROR;
                break;
            }
            done++;
        }
    } else {
        while (done < count) {
            uint8_t ack;

            if ((uint16_t)in_pos + 4u > (uint16_t)req_len) {
                status = NYAUSB_CMSIS_DAP_ACK_ERROR;
                break;
            }
            data = rd32(req + in_pos);
            in_pos = (uint8_t)(in_pos + 4u);
            ack = jtag_retry(dap, request, &data);
            status = ack;
            if (status != NYAUSB_CMSIS_DAP_ACK_OK) {
                break;
            }
            done++;
        }
        if (status == NYAUSB_CMSIS_DAP_ACK_OK || done == count) {
            if (ir != JTAG_DPACC) {
                ir = JTAG_DPACC;
                dap->callbacks.jtag_ir(dap, dap->user, ir);
            }
            status = jtag_retry(dap, DP_RDBUFF | NYAUSB_CMSIS_DAP_XFER_RNW,
                                NULL);
        }
    }
done:
    resp[1] = (uint8_t)(done & 0xFFu);
    resp[2] = (uint8_t)(done >> 8);
    resp[3] = status;
    return out_pos;
}

static uint8_t cmd_jtag_abort(nyausb_cmsis_dap_t *dap, const uint8_t *req,
                              uint8_t *resp)
{
    uint8_t index = req[1];
    uint32_t data;

    resp[0] = DAP_CMD_WRITE_ABORT;
    if (dap->debug_port != NYAUSB_CMSIS_DAP_PORT_JTAG ||
        index >= dap->jtag_count ||
        (dap->capabilities & NYAUSB_CMSIS_DAP_CAP_JTAG) == 0u) {
        resp[1] = NYAUSB_CMSIS_DAP_ERROR;
        return 2u;
    }
    dap->jtag_index = index;
    dap->callbacks.jtag_ir(dap, dap->user, JTAG_ABORT);
    data = rd32(req + 2);
    dap->callbacks.jtag_write_abort(dap, dap->user, data);
    resp[1] = NYAUSB_CMSIS_DAP_OK;
    return 2u;
}

static uint8_t dap_process_command(nyausb_cmsis_dap_t *dap,
                                   const uint8_t *req, uint8_t req_len,
                                   uint8_t *resp)
{
    uint8_t cmd;

    if (dap == NULL || req == NULL || resp == NULL || req_len == 0u) {
        return 0u;
    }
    cmd = req[0];
    switch (cmd) {
    case DAP_CMD_INFO:
        return cmd_info(dap, req, resp);
    case DAP_CMD_HOST_STATUS:
        return cmd_host_status(dap, req, resp);
    case DAP_CMD_CONNECT:
        return cmd_connect(dap, req, resp);
    case DAP_CMD_DISCONNECT:
        return cmd_disconnect(dap, resp);
    case DAP_CMD_TRANSFER_CONFIGURE:
        if (req_len < 6u) {
            break;
        }
        return cmd_transfer_configure(dap, req, resp);
    case DAP_CMD_TRANSFER:
        if (req_len < 3u) {
            break;
        }
        if (dap->debug_port == NYAUSB_CMSIS_DAP_PORT_SWD) {
            return cmd_swd_transfer(dap, req, req_len, resp);
        }
        if (dap->debug_port == NYAUSB_CMSIS_DAP_PORT_JTAG) {
            return cmd_jtag_transfer(dap, req, req_len, resp);
        }
        memset(resp, 0, DAP_PACKET_SIZE);
        resp[0] = DAP_CMD_TRANSFER;
        return 3u;
    case DAP_CMD_TRANSFER_BLOCK:
        if (req_len < 5u) {
            break;
        }
        if (dap->debug_port == NYAUSB_CMSIS_DAP_PORT_SWD) {
            return cmd_swd_transfer_block(dap, req, req_len, resp);
        }
        if (dap->debug_port == NYAUSB_CMSIS_DAP_PORT_JTAG) {
            return cmd_jtag_transfer_block(dap, req, req_len, resp);
        }
        memset(resp, 0, DAP_PACKET_SIZE);
        resp[0] = DAP_CMD_TRANSFER_BLOCK;
        return 4u;
    case DAP_CMD_TRANSFER_ABORT:
        resp[0] = DAP_CMD_TRANSFER_ABORT;
        resp[1] = NYAUSB_CMSIS_DAP_OK;
        return 2u;
    case DAP_CMD_WRITE_ABORT:
        if (req_len < 6u) {
            break;
        }
        if (dap->debug_port == NYAUSB_CMSIS_DAP_PORT_SWD) {
            return cmd_swd_abort(dap, req, resp);
        }
        if (dap->debug_port == NYAUSB_CMSIS_DAP_PORT_JTAG) {
            return cmd_jtag_abort(dap, req, resp);
        }
        resp[0] = DAP_CMD_WRITE_ABORT;
        resp[1] = NYAUSB_CMSIS_DAP_ERROR;
        return 2u;
    case DAP_CMD_DELAY:
        if (req_len < 3u) {
            break;
        }
        return cmd_delay(dap, req, resp);
    case DAP_CMD_RESET_TARGET:
        return cmd_reset_target(dap, resp);
    case DAP_CMD_SWJ_PINS:
        if (req_len < 7u) {
            break;
        }
        return cmd_swj_pins(dap, req, resp);
    case DAP_CMD_SWJ_CLOCK:
        if (req_len < 5u) {
            break;
        }
        return cmd_swj_clock(dap, req, resp);
    case DAP_CMD_SWJ_SEQUENCE:
        if (req_len < 2u) {
            break;
        }
        return cmd_swj_sequence(dap, req, req_len, resp);
    case DAP_CMD_SWD_CONFIGURE:
        if (req_len < 2u) {
            break;
        }
        return cmd_swd_configure(dap, req, resp);
    case DAP_CMD_JTAG_SEQUENCE:
        if (req_len < 2u) {
            break;
        }
        return cmd_jtag_sequence(dap, req, req_len, resp);
    case DAP_CMD_JTAG_CONFIGURE:
        if (req_len < 2u) {
            break;
        }
        return cmd_jtag_configure(dap, req, req_len, resp);
    case DAP_CMD_JTAG_IDCODE:
        if (req_len < 2u) {
            break;
        }
        return cmd_jtag_idcode(dap, req, resp);
    default:
        resp[0] = DAP_CMD_INVALID;
        return 1u;
    }
    resp[0] = DAP_CMD_INVALID;
    return 1u;
}
