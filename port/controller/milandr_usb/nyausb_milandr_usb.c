/* nyausb - Milandr MDR USB FS controller (SEP0..SEP3 + FIFO). */
#include <stddef.h>
#include <string.h>
#include "MDR32FxQI_config.h"
#include "MDR32FxQI_usb.h"
#include "nyausb_milandr_usb.h"

#define EP0_SETUP_ARMED 1u
#define EP0_SETUP_WAIT 2u
#define EP0_IN_ARMED 3u
#define EP0_OUT_ARMED 4u
#define EP0_STALLED 5u
#define EP0_IDLE 6u
#define K_NONE 0u
#define K_DATA 1u
#define K_STATUS 2u

static void sfr_set(volatile uint32_t *reg, uint32_t val)
{
    uint32_t tmp = *reg;
    tmp |= (val & 0xFFFFu);
    tmp &= ~((val >> 16) & 0xFFFFu);
    *reg = tmp;
}

static void sep_ctrl(uint8_t ep, uint32_t val)
{
    sfr_set(&MDR_USB->USB_SEP[ep].CTRL, val);
}

static void sep_arm(uint8_t ep, uint8_t data1)
{
    MDR_USB->SIS = USB_SIS_SCTDONE_Set;
    sfr_set(&MDR_USB->USB_SEP[ep].CTRL,
            data1 ? USB_SEPx_CTRL_EPDATASEQ_Data1
                  : USB_SEPx_CTRL_EPDATASEQ_Data0);
    sfr_set(&MDR_USB->USB_SEP[ep].CTRL, USB_SEPx_CTRL_EPRDY_Ready);
}

/* OUT endpoints: hardware owns the data toggle, only EPRDY is managed. */
static void sep_arm_out(uint8_t ep)
{
    MDR_USB->SIS = USB_SIS_SCTDONE_Set;
    sfr_set(&MDR_USB->USB_SEP[ep].CTRL,
            USB_SEPx_CTRL_EPSSTALL_NotReply | USB_SEPx_CTRL_EPRDY_Ready);
}

static void fifo_clear(uint8_t ep)
{
    MDR_USB->USB_SEP_FIFO[ep].RXFC = 1u;
    MDR_USB->USB_SEP_FIFO[ep].TXFDC = 1u;
}

static void fifo_write(uint8_t ep, const uint8_t *data, uint16_t len)
{
    uint16_t i;
    MDR_USB->USB_SEP_FIFO[ep].TXFDC = 1u;
    for (i = 0u; i < len; i++) {
        MDR_USB->USB_SEP_FIFO[ep].TXFD = data[i];
    }
}

static uint16_t fifo_read(uint8_t ep, uint8_t *dst, uint16_t max_len)
{
    uint16_t count = (uint16_t)MDR_USB->USB_SEP_FIFO[ep].RXFDC_H;
    uint16_t n = (count < max_len) ? count : max_len;
    uint16_t i;
    for (i = 0u; i < n; i++) {
        dst[i] = (uint8_t)MDR_USB->USB_SEP_FIFO[ep].RXFD;
    }
    MDR_USB->USB_SEP_FIFO[ep].RXFC = 1u;
    return n;
}

static void q_push(nyausb_milandr_usb_t *usb, const nyausb_event_t *ev)
{
    uint8_t next;
    if (usb->event_count >= NYAUSB_MILANDR_USB_EVENT_QUEUE_SIZE) {
        usb->event_overflow++;
        return;
    }
    usb->events[usb->event_head] = *ev;
    next = (uint8_t)(usb->event_head + 1u);
    if (next >= NYAUSB_MILANDR_USB_EVENT_QUEUE_SIZE) {
        next = 0u;
    }
    usb->event_head = next;
    usb->event_count++;
}

static void q_clear(nyausb_milandr_usb_t *usb)
{
    usb->event_head = 0u;
    usb->event_tail = 0u;
    usb->event_count = 0u;
}
static void ep0_arm_setup(nyausb_milandr_usb_t *usb)
{
    sep_ctrl(0u, USB_SEPx_CTRL_EPEN_Enable |
                 USB_SEPx_CTRL_EPSSTALL_NotReply);
    sep_arm(0u, 0u);
    usb->ep0_state = EP0_SETUP_ARMED;
    usb->ep0_data1 = 1u;
    usb->armed_mask |= 1u;
}

static void ep0_read_setup(nyausb_milandr_usb_t *usb)
{
    nyausb_event_t ev;
    uint8_t raw[8];
    uint8_t i;
    memset(raw, 0, sizeof(raw));
    (void)fifo_read(0u, raw, 8u);
    memset(&ev, 0, sizeof(ev));
    ev.type = NYAUSB_EVENT_SETUP;
    for (i = 0u; i < 8u; i++) {
        ev.u.setup.setup[i] = raw[i];
    }
    q_push(usb, &ev);
    usb->ep0_state = EP0_SETUP_WAIT;
    usb->ep0_data1 = 1u;
    usb->armed_mask &= (uint8_t)~1u;
}

static void bus_reset_hw(nyausb_milandr_usb_t *usb)
{
    nyausb_event_t ev;
    uint8_t n;
    MDR_USB->SA = 0u;
    for (n = 1u; n <= NYAUSB_MILANDR_USB_MAX_EPS; n++) {
        sep_ctrl(n, USB_SEPx_CTRL_EPEN_Disable |
                       USB_SEPx_CTRL_EPRDY_NotReady |
                       USB_SEPx_CTRL_EPDATASEQ_Data0 |
                       USB_SEPx_CTRL_EPSSTALL_NotReply |
                       USB_SEPx_CTRL_EPISOEN_Reset);
        fifo_clear(n);
        usb->eps[n - 1u].enabled = 0u;
        usb->eps[n - 1u].busy = 0u;
        usb->eps[n - 1u].stalled = 0u;
        usb->eps[n - 1u].zlp_stage = 0u;
        usb->eps[n - 1u].out_buf = NULL;
    }
    sep_ctrl(0u, USB_SEPx_CTRL_EPEN_Disable |
                 USB_SEPx_CTRL_EPRDY_NotReady |
                 USB_SEPx_CTRL_EPDATASEQ_Data0 |
                 USB_SEPx_CTRL_EPSSTALL_NotReply |
                 USB_SEPx_CTRL_EPISOEN_Reset);
    fifo_clear(0u);
    usb->armed_mask = 0u;
    usb->pending_mask = 0u;
    ep0_arm_setup(usb);
    q_clear(usb);
    memset(&ev, 0, sizeof(ev));
    ev.type = NYAUSB_EVENT_RESET;
    q_push(usb, &ev);
}
static void handle_ep0(nyausb_milandr_usb_t *usb)
{
    nyausb_event_t ev;
    uint8_t ts = (uint8_t)(MDR_USB->USB_SEP[0].TS &
                           USB_SEPx_TS_SCTTYPE_Msk);

    memset(&ev, 0, sizeof(ev));
    if (usb->ep0_state == EP0_SETUP_ARMED) {
        if (ts == USB_SEPx_TS_SCTTYPE_Setup) {
            ep0_read_setup(usb);
        } else {
            usb->armed_mask |= 1u;
        }
        return;
    }
    if (usb->ep0_state == EP0_STALLED) {
        if (ts == USB_SEPx_TS_SCTTYPE_Setup) {
            ep0_read_setup(usb);
        } else {
            ep0_arm_setup(usb);
        }
        return;
    }
    if (usb->ep0_state == EP0_IN_ARMED) {
        uint8_t kind = usb->ep0_in_kind;
        usb->ep0_in_kind = K_NONE;
        usb->ep0_data1 ^= 1u;
        if (kind == K_DATA) {
            usb->ep0_state = EP0_IDLE;
            ev.type = NYAUSB_EVENT_EP0_TX_DONE;
            q_push(usb, &ev);
        } else {
            ev.type = NYAUSB_EVENT_EP0_STATUS_DONE;
            q_push(usb, &ev);
            ep0_arm_setup(usb);
        }
        return;
    }
    if (usb->ep0_state == EP0_OUT_ARMED) {
        if (usb->ep0_out_kind == K_DATA) {
            uint16_t n = fifo_read(0u, usb->ep0_out_buf,
                                   usb->ep0_out_max);
            usb->ep0_data1 ^= 1u;
            usb->ep0_out_kind = K_NONE;
            usb->ep0_state = EP0_IDLE;
            ev.type = NYAUSB_EVENT_EP0_RX_DONE;
            ev.u.ep0_rx.len = (uint8_t)n;
            q_push(usb, &ev);
        } else {
            fifo_clear(0u);
            usb->ep0_data1 ^= 1u;
            usb->ep0_out_kind = K_NONE;
            ev.type = NYAUSB_EVENT_EP0_STATUS_DONE;
            q_push(usb, &ev);
            ep0_arm_setup(usb);
        }
    }
}
static void handle_ep(nyausb_milandr_usb_t *usb, uint8_t n)
{
    nyausb_milandr_usb_ep_slot_t *s = &usb->eps[n - 1u];
    nyausb_event_t ev;

    if (s->used == 0u || s->enabled == 0u) {
        return;
    }
    if (s->stalled != 0u) {
        /* Halt: re-reply STALL to every new host transaction. */
        sep_ctrl(n, USB_SEPx_CTRL_EPSSTALL_Reply |
                    USB_SEPx_CTRL_EPRDY_Ready);
        usb->armed_mask |= (uint8_t)(1u << n);
        return;
    }
    if (s->busy == 0u) {
        return;
    }
    memset(&ev, 0, sizeof(ev));
    ev.type = NYAUSB_EVENT_EP_COMPLETE;
    ev.u.ep_complete.addr = s->addr;
    ev.u.ep_complete.status = NYAUSB_XFER_OK;
    if (s->dir_in != 0u) {
        if (s->zlp_stage != 0u) {
            s->zlp_stage = 0u;
            s->data1 ^= 1u;
            fifo_write(n, NULL, 0u);
            sep_arm(n, s->data1);
            usb->armed_mask |= (uint8_t)(1u << n);
            return;
        }
        s->data1 ^= 1u;
        s->busy = 0u;
        ev.u.ep_complete.transferred = s->xfer_len;
        q_push(usb, &ev);
    } else {
        uint16_t rem = (s->xfer_len > s->actual)
                           ? (uint16_t)(s->xfer_len - s->actual) : 0u;
        uint16_t count = (uint16_t)MDR_USB->USB_SEP_FIFO[n].RXFDC_H;
        uint8_t *dst = (s->out_buf != NULL) ? (s->out_buf + s->actual) : NULL;
        uint16_t got = 0u;
        if (dst != NULL) {
            got = fifo_read(n, dst, rem);
        } else {
            fifo_clear(n);
        }
        s->actual = (uint16_t)(s->actual + got);
        if (count < s->spec.max_packet || s->actual >= s->xfer_len) {
            s->busy = 0u;
            ev.u.ep_complete.transferred = s->actual;
            q_push(usb, &ev);
        } else {
            s->data1 ^= 1u;
            sep_arm_out(n);
            usb->armed_mask |= (uint8_t)(1u << n);
        }
    }
}
static void scan_done(nyausb_milandr_usb_t *usb)
{
    uint8_t i;

    for (i = 0u; i <= NYAUSB_MILANDR_USB_MAX_EPS; i++) {
        if ((usb->armed_mask & (1u << i)) != 0u &&
            (MDR_USB->USB_SEP[i].CTRL & USB_SEP_CTRL_EPRDY) == 0u) {
            usb->armed_mask &= (uint8_t)~(1u << i);
            usb->pending_mask |= (uint8_t)(1u << i);
        }
    }
}

static void pump(nyausb_milandr_usb_t *usb)
{
    uint8_t pend;

    scan_done(usb);
    if (usb->reset_pending != 0u) {
        usb->reset_pending = 0u;
        bus_reset_hw(usb);
    }
    if (usb->sof_pending != 0u) {
        nyausb_event_t ev;
        usb->sof_pending = 0u;
        memset(&ev, 0, sizeof(ev));
        ev.type = NYAUSB_EVENT_SOF;
        ev.u.sof.frame = usb->sof_frame;
        q_push(usb, &ev);
    }
    pend = usb->pending_mask;
    if ((pend & 1u) != 0u) {
        usb->pending_mask &= (uint8_t)~1u;
        handle_ep0(usb);
    }
    if ((pend & 0x0Eu) != 0u) {
        uint8_t n;
        for (n = 1u; n <= NYAUSB_MILANDR_USB_MAX_EPS; n++) {
            if ((pend & (1u << n)) != 0u) {
                usb->pending_mask &= (uint8_t)~(1u << n);
                handle_ep(usb, n);
            }
        }
    }
}

void nyausb_milandr_usb_isr(nyausb_milandr_usb_t *usb)
{
    uint32_t sis;
    if (usb == NULL || usb->initialized == 0u) {
        return;
    }
    sis = MDR_USB->SIS;
    if ((sis & USB_SIS_SCRESETEV) != 0u) {
        usb->reset_pending = 1u;
    }
    if ((sis & USB_SIS_SCSOFREC) != 0u) {
        usb->sof_frame = (uint16_t)(MDR_USB->SFN_L & 0x7FFu);
        usb->sof_pending = 1u;
    }
    if ((sis & USB_SIS_SCTDONE) != 0u) {
        scan_done(usb);
    }
    MDR_USB->SIS = sis;
}
static nyausb_status_t op_init(void *ctx)
{
    nyausb_milandr_usb_t *usb = (nyausb_milandr_usb_t *)ctx;
    nyausb_status_t st;
    if (usb == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (usb->initialized != 0u) {
        return NYAUSB_OK;
    }
    if (usb->port.hw_init == NULL || usb->port.hw_deinit == NULL ||
        usb->port.enter_critical == NULL || usb->port.exit_critical == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    memset(usb->eps, 0, sizeof(usb->eps));
    q_clear(usb);
    usb->event_overflow = 0u;
    usb->armed_mask = 0u;
    usb->pending_mask = 0u;
    usb->reset_pending = 0u;
    usb->sof_pending = 0u;
    usb->ep0_state = EP0_IDLE;
    usb->ep0_in_kind = K_NONE;
    usb->ep0_out_kind = K_NONE;
    usb->ep0_out_buf = NULL;
    usb->ep0_out_max = 0u;
    usb->ep0_data1 = 1u;
    st = usb->port.hw_init(usb->port.ctx);
    if (st != NYAUSB_OK) {
        return st;
    }
    usb->port.enter_critical(usb->port.ctx);
    sfr_set(&MDR_USB->HSCR, USB_HSCR_RESET_CORE_Reset);
    { volatile uint32_t d = 1000u; while (d-- != 0u) {} }
    sfr_set(&MDR_USB->HSCR, USB_HSCR_RESET_CORE_Work |
                           USB_HSCR_HOST_MODE_Device |
                           USB_HSCR_DP_PULLUP_Reset |
                           USB_HSCR_DP_PULLDOWN_Reset |
                           USB_HSCR_DM_PULLUP_Reset |
                           USB_HSCR_DM_PULLDOWN_Reset |
                           USB_HSCR_EN_TX_Reset | USB_HSCR_EN_RX_Reset);
    MDR_USB->SIS = 0x1Fu;
    MDR_USB->SA = 0u;
    sfr_set(&MDR_USB->SC, USB_SC_SCGEN_Set |
                           USB_SC_SCFSP_Full | USB_SC_SCFSR_12Mb);
    sfr_set(&MDR_USB->SIM, USB_SIM_SCTDONEIE_Reset |
                           USB_SIM_SCRESETEVIE_Reset |
                           USB_SIM_SCSOFRECIE_Reset |
                           USB_SIM_SCRESUMEIE_Reset);
    sep_ctrl(0u, USB_SEPx_CTRL_EPEN_Disable |
                 USB_SEPx_CTRL_EPRDY_NotReady |
                 USB_SEPx_CTRL_EPDATASEQ_Data0 |
                 USB_SEPx_CTRL_EPSSTALL_NotReply |
                 USB_SEPx_CTRL_EPISOEN_Reset);
    usb->port.exit_critical(usb->port.ctx);
    usb->initialized = 1u;
    usb->connected = 0u;
    return NYAUSB_OK;
}
static void op_deinit(void *ctx)
{
    nyausb_milandr_usb_t *usb = (nyausb_milandr_usb_t *)ctx;
    uint8_t n;
    if (usb == NULL || usb->initialized == 0u) {
        return;
    }
    usb->port.enter_critical(usb->port.ctx);
    MDR_USB->SIM = 0u;
    MDR_USB->SIS = 0x1Fu;
    sfr_set(&MDR_USB->HSCR, USB_HSCR_DP_PULLUP_Reset |
                           USB_HSCR_EN_TX_Reset | USB_HSCR_EN_RX_Reset);
    for (n = 0u; n <= NYAUSB_MILANDR_USB_MAX_EPS; n++) {
        sep_ctrl(n, USB_SEPx_CTRL_EPEN_Disable |
                    USB_SEPx_CTRL_EPRDY_NotReady |
                    USB_SEPx_CTRL_EPSSTALL_NotReply |
                    USB_SEPx_CTRL_EPISOEN_Reset);
    }
    q_clear(usb);
    usb->port.exit_critical(usb->port.ctx);
    usb->port.hw_deinit(usb->port.ctx);
    usb->initialized = 0u;
    usb->connected = 0u;
}

static nyausb_status_t op_info(const void *ctx, nyausb_backend_info_t *info)
{
    (void)ctx;
    if (info == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    info->caps = NYAUSB_BACKEND_CAP_FULL_SPEED;
    info->ep0_max_packet = (uint8_t)NYAUSB_MILANDR_USB_MAX_PACKET;
    return NYAUSB_OK;
}
static nyausb_status_t op_set_connected(void *ctx, bool connected)
{
    nyausb_milandr_usb_t *usb = (nyausb_milandr_usb_t *)ctx;
    if (usb == NULL || usb->initialized == 0u) {
        return NYAUSB_ERR_STATE;
    }
    usb->port.enter_critical(usb->port.ctx);
    if (connected) {
        MDR_USB->SIS = 0x1Fu;
        MDR_USB->SA = 0u;
        usb->armed_mask = 0u;
        usb->pending_mask = 0u;
        usb->reset_pending = 0u;
        usb->sof_pending = 0u;
        q_clear(usb);
        ep0_arm_setup(usb);
        sfr_set(&MDR_USB->SIM, USB_SIM_SCTDONEIE_Set |
                               USB_SIM_SCRESETEVIE_Set |
                               USB_SIM_SCSOFRECIE_Set);
        sfr_set(&MDR_USB->HSCR, USB_HSCR_EN_RX_Set |
                               USB_HSCR_EN_TX_Set);
        sfr_set(&MDR_USB->HSCR, USB_HSCR_DP_PULLUP_Set);
        if (usb->port.hw_connect != NULL) {
            usb->port.hw_connect(usb->port.ctx, true);
        }
    } else {
        if (usb->port.hw_connect != NULL) {
            usb->port.hw_connect(usb->port.ctx, false);
        }
        MDR_USB->SIM = 0u;
        sfr_set(&MDR_USB->HSCR, USB_HSCR_DP_PULLUP_Reset |
                               USB_HSCR_EN_RX_Reset | USB_HSCR_EN_TX_Reset);
        usb->armed_mask = 0u;
        usb->pending_mask = 0u;
        q_clear(usb);
        usb->ep0_state = EP0_IDLE;
    }
    usb->connected = connected ? 1u : 0u;
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static bool op_poll_event(void *ctx, nyausb_event_t *event)
{
    nyausb_milandr_usb_t *usb = (nyausb_milandr_usb_t *)ctx;
    bool have = false;
    if (usb == NULL || usb->initialized == 0u) {
        return false;
    }
    usb->port.enter_critical(usb->port.ctx);
    pump(usb);
    if (usb->event_count > 0u) {
        *event = usb->events[usb->event_tail];
        usb->event_tail++;
        if (usb->event_tail >= NYAUSB_MILANDR_USB_EVENT_QUEUE_SIZE) {
            usb->event_tail = 0u;
        }
        usb->event_count--;
        have = true;
    }
    usb->port.exit_critical(usb->port.ctx);
    return have;
}
static nyausb_status_t op_ep_reserve(void *ctx, const nyausb_ep_spec_t *spec,
                                     uint8_t *addr)
{
    nyausb_milandr_usb_t *usb = (nyausb_milandr_usb_t *)ctx;
    uint8_t n;
    if (usb == NULL || spec == NULL || addr == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (spec->direction != NYAUSB_EP_DIR_IN &&
        spec->direction != NYAUSB_EP_DIR_OUT) {
        return NYAUSB_ERR_INVALID;
    }
    if (spec->type == NYAUSB_EP_TYPE_ISO) {
        return NYAUSB_ERR_UNSUPPORTED;
    }
    if (spec->type != NYAUSB_EP_TYPE_BULK &&
        spec->type != NYAUSB_EP_TYPE_INTERRUPT) {
        return NYAUSB_ERR_INVALID;
    }
    if (spec->max_packet == 0u ||
        spec->max_packet > NYAUSB_MILANDR_USB_MAX_PACKET) {
        return NYAUSB_ERR_INVALID;
    }
    usb->port.enter_critical(usb->port.ctx);
    for (n = 1u; n <= NYAUSB_MILANDR_USB_MAX_EPS; n++) {
        nyausb_milandr_usb_ep_slot_t *s = &usb->eps[n - 1u];
        if (s->used == 0u) {
            memset(s, 0, sizeof(*s));
            s->used = 1u;
            s->spec = *spec;
            s->dir_in = (spec->direction == NYAUSB_EP_DIR_IN) ? 1u : 0u;
            s->addr = (uint8_t)(n | (s->dir_in ? 0x80u : 0x00u));
            *addr = s->addr;
            usb->port.exit_critical(usb->port.ctx);
            return NYAUSB_OK;
        }
    }
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_ERR_NO_MEMORY;
}

static void op_ep_release(void *ctx, uint8_t addr)
{
    nyausb_milandr_usb_t *usb = (nyausb_milandr_usb_t *)ctx;
    uint8_t n = NYAUSB_EP_ADDR_NUM(addr);
    if (usb == NULL || n == 0u || n > NYAUSB_MILANDR_USB_MAX_EPS) {
        return;
    }
    usb->port.enter_critical(usb->port.ctx);
    if (usb->eps[n - 1u].used != 0u && usb->eps[n - 1u].addr == addr) {
        sep_ctrl(n, USB_SEPx_CTRL_EPEN_Disable |
                    USB_SEPx_CTRL_EPRDY_NotReady |
                    USB_SEPx_CTRL_EPSSTALL_NotReply);
        fifo_clear(n);
        memset(&usb->eps[n - 1u], 0, sizeof(usb->eps[n - 1u]));
        usb->armed_mask &= (uint8_t)~(1u << n);
        usb->pending_mask &= (uint8_t)~(1u << n);
    }
    usb->port.exit_critical(usb->port.ctx);
}
static nyausb_status_t op_ep_enable(void *ctx, uint8_t addr)
{
    nyausb_milandr_usb_t *usb = (nyausb_milandr_usb_t *)ctx;
    uint8_t n = NYAUSB_EP_ADDR_NUM(addr);
    nyausb_milandr_usb_ep_slot_t *s;
    if (usb == NULL || n == 0u || n > NYAUSB_MILANDR_USB_MAX_EPS) {
        return NYAUSB_ERR_NOT_FOUND;
    }
    usb->port.enter_critical(usb->port.ctx);
    s = &usb->eps[n - 1u];
    if (s->used == 0u || s->addr != addr) {
        usb->port.exit_critical(usb->port.ctx);
        return NYAUSB_ERR_NOT_FOUND;
    }
    sep_ctrl(n, USB_SEPx_CTRL_EPEN_Disable |
                USB_SEPx_CTRL_EPRDY_NotReady |
                USB_SEPx_CTRL_EPDATASEQ_Data0 |
                USB_SEPx_CTRL_EPSSTALL_NotReply |
                USB_SEPx_CTRL_EPISOEN_Reset);
    sep_ctrl(n, USB_SEPx_CTRL_EPEN_Enable |
                USB_SEPx_CTRL_EPDATASEQ_Data0);
    fifo_clear(n);
    s->enabled = 1u;
    s->stalled = 0u;
    s->busy = 0u;
    s->data1 = 0u;
    s->zlp_stage = 0u;
    s->xfer_len = 0u;
    s->actual = 0u;
    s->out_buf = NULL;
    s->in_buf = NULL;
    usb->armed_mask &= (uint8_t)~(1u << n);
    usb->pending_mask &= (uint8_t)~(1u << n);
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static void op_ep_disable(void *ctx, uint8_t addr)
{
    nyausb_milandr_usb_t *usb = (nyausb_milandr_usb_t *)ctx;
    uint8_t n = NYAUSB_EP_ADDR_NUM(addr);
    nyausb_milandr_usb_ep_slot_t *s;
    if (usb == NULL || n == 0u || n > NYAUSB_MILANDR_USB_MAX_EPS) {
        return;
    }
    usb->port.enter_critical(usb->port.ctx);
    s = &usb->eps[n - 1u];
    if (s->used != 0u && s->addr == addr) {
        sep_ctrl(n, USB_SEPx_CTRL_EPEN_Disable |
                    USB_SEPx_CTRL_EPRDY_NotReady |
                    USB_SEPx_CTRL_EPSSTALL_NotReply);
        fifo_clear(n);
        s->enabled = 0u;
        s->stalled = 0u;
        s->busy = 0u;
        s->zlp_stage = 0u;
        s->out_buf = NULL;
        usb->armed_mask &= (uint8_t)~(1u << n);
        usb->pending_mask &= (uint8_t)~(1u << n);
    }
    usb->port.exit_critical(usb->port.ctx);
}
static nyausb_status_t op_ep_set_stall(void *ctx, uint8_t addr, bool stall)
{
    nyausb_milandr_usb_t *usb = (nyausb_milandr_usb_t *)ctx;
    uint8_t n = NYAUSB_EP_ADDR_NUM(addr);
    nyausb_milandr_usb_ep_slot_t *s;
    if (usb == NULL || n == 0u || n > NYAUSB_MILANDR_USB_MAX_EPS) {
        return NYAUSB_ERR_NOT_FOUND;
    }
    usb->port.enter_critical(usb->port.ctx);
    s = &usb->eps[n - 1u];
    if (s->used == 0u || s->addr != addr || s->enabled == 0u) {
        usb->port.exit_critical(usb->port.ctx);
        return NYAUSB_ERR_NOT_FOUND;
    }
    s->busy = 0u;
    s->zlp_stage = 0u;
    usb->armed_mask &= (uint8_t)~(1u << n);
    usb->pending_mask &= (uint8_t)~(1u << n);
    fifo_clear(n);
    if (stall) {
        s->stalled = 1u;
        sep_ctrl(n, USB_SEPx_CTRL_EPSSTALL_Reply |
                    USB_SEPx_CTRL_EPRDY_Ready);
        usb->armed_mask |= (uint8_t)(1u << n);
    } else {
        s->stalled = 0u;
        s->data1 = 0u;
        sep_ctrl(n, USB_SEPx_CTRL_EPSSTALL_NotReply |
                    USB_SEPx_CTRL_EPRDY_NotReady);
    }
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}
static nyausb_status_t op_ep_start_xfer(void *ctx, uint8_t addr, void *buf,
                                        uint16_t len, uint32_t flags)
{
    nyausb_milandr_usb_t *usb = (nyausb_milandr_usb_t *)ctx;
    uint8_t n = NYAUSB_EP_ADDR_NUM(addr);
    nyausb_milandr_usb_ep_slot_t *s;
    if (usb == NULL || n == 0u || n > NYAUSB_MILANDR_USB_MAX_EPS) {
        return NYAUSB_ERR_NOT_FOUND;
    }
    usb->port.enter_critical(usb->port.ctx);
    s = &usb->eps[n - 1u];
    if (s->used == 0u || s->addr != addr || s->enabled == 0u) {
        usb->port.exit_critical(usb->port.ctx);
        return NYAUSB_ERR_STATE;
    }
    if (s->busy != 0u) {
        usb->port.exit_critical(usb->port.ctx);
        return NYAUSB_ERR_BUSY;
    }
    if (s->stalled != 0u) {
        usb->port.exit_critical(usb->port.ctx);
        return NYAUSB_ERR_STATE;
    }
    if (len > 0u && buf == NULL) {
        usb->port.exit_critical(usb->port.ctx);
        return NYAUSB_ERR_INVALID;
    }
    if (s->dir_in != 0u) {
        if (len > s->spec.max_packet) {
            usb->port.exit_critical(usb->port.ctx);
            return NYAUSB_ERR_UNSUPPORTED;
        }
        s->in_buf = (const uint8_t *)buf;
        s->xfer_len = len;
        s->actual = 0u;
        s->out_buf = NULL;
        s->zlp_stage = ((flags & NYAUSB_XFER_ZLP) != 0u && len > 0u) ? 1u : 0u;
        s->busy = 1u;
        if (len > 0u) {
            fifo_write(n, s->in_buf, len);
        } else {
            MDR_USB->USB_SEP_FIFO[n].TXFDC = 1u;
        }
        sep_arm(n, s->data1);
    } else {
        s->out_buf = (uint8_t *)buf;
        s->xfer_len = len;
        s->actual = 0u;
        s->zlp_stage = 0u;
        s->busy = 1u;
        sep_arm_out(n);
    }
    usb->armed_mask |= (uint8_t)(1u << n);
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}
static nyausb_status_t op_ep0_send_packet(void *ctx, const void *data,
                                          uint8_t len)
{
    nyausb_milandr_usb_t *usb = (nyausb_milandr_usb_t *)ctx;
    if (usb == NULL || len > NYAUSB_MILANDR_USB_MAX_PACKET ||
        (len > 0u && data == NULL)) {
        return NYAUSB_ERR_INVALID;
    }
    usb->port.enter_critical(usb->port.ctx);
    if (len > 0u) {
        fifo_write(0u, (const uint8_t *)data, len);
    } else {
        MDR_USB->USB_SEP_FIFO[0].TXFDC = 1u;
    }
    usb->ep0_in_kind = K_DATA;
    usb->ep0_state = EP0_IN_ARMED;
    sep_arm(0u, usb->ep0_data1);
    usb->armed_mask |= 1u;
    usb->pending_mask &= (uint8_t)~1u;
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep0_status_in(void *ctx)
{
    nyausb_milandr_usb_t *usb = (nyausb_milandr_usb_t *)ctx;
    if (usb == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    usb->port.enter_critical(usb->port.ctx);
    MDR_USB->USB_SEP_FIFO[0].TXFDC = 1u;
    usb->ep0_in_kind = K_STATUS;
    usb->ep0_data1 = 1u;
    usb->ep0_state = EP0_IN_ARMED;
    sep_arm(0u, 1u);
    usb->armed_mask |= 1u;
    usb->pending_mask &= (uint8_t)~1u;
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}
static nyausb_status_t op_ep0_recv_packet(void *ctx, void *buf,
                                          uint8_t max_len)
{
    nyausb_milandr_usb_t *usb = (nyausb_milandr_usb_t *)ctx;
    if (usb == NULL || buf == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (max_len > NYAUSB_MILANDR_USB_MAX_PACKET) {
        max_len = (uint8_t)NYAUSB_MILANDR_USB_MAX_PACKET;
    }
    usb->port.enter_critical(usb->port.ctx);
    usb->ep0_out_buf = (uint8_t *)buf;
    usb->ep0_out_max = max_len;
    usb->ep0_out_kind = K_DATA;
    usb->ep0_state = EP0_OUT_ARMED;
    sep_arm(0u, usb->ep0_data1);
    usb->armed_mask |= 1u;
    usb->pending_mask &= (uint8_t)~1u;
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep0_status_out(void *ctx)
{
    nyausb_milandr_usb_t *usb = (nyausb_milandr_usb_t *)ctx;
    if (usb == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    usb->port.enter_critical(usb->port.ctx);
    usb->ep0_out_buf = NULL;
    usb->ep0_out_max = 0u;
    usb->ep0_out_kind = K_STATUS;
    usb->ep0_data1 = 1u;
    usb->ep0_state = EP0_OUT_ARMED;
    sep_arm(0u, 1u);
    usb->armed_mask |= 1u;
    usb->pending_mask &= (uint8_t)~1u;
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}
static void op_ep0_stall(void *ctx)
{
    nyausb_milandr_usb_t *usb = (nyausb_milandr_usb_t *)ctx;
    if (usb == NULL) {
        return;
    }
    usb->port.enter_critical(usb->port.ctx);
    usb->ep0_in_kind = K_NONE;
    usb->ep0_out_kind = K_NONE;
    usb->ep0_state = EP0_STALLED;
    usb->armed_mask &= (uint8_t)~1u;
    usb->pending_mask &= (uint8_t)~1u;
    sep_ctrl(0u, USB_SEPx_CTRL_EPSSTALL_Reply |
                 USB_SEPx_CTRL_EPRDY_Ready);
    usb->armed_mask |= 1u;
    usb->port.exit_critical(usb->port.ctx);
}

static void op_set_address(void *ctx, uint8_t addr)
{
    nyausb_milandr_usb_t *usb = (nyausb_milandr_usb_t *)ctx;
    if (usb == NULL) {
        return;
    }
    usb->port.enter_critical(usb->port.ctx);
    MDR_USB->SA = (uint32_t)(addr & 0x7Fu);
    usb->port.exit_critical(usb->port.ctx);
}

static const nyausb_backend_ops_t g_ops = {
    op_init, op_deinit, op_info, op_set_connected, op_poll_event,
    op_ep_reserve, op_ep_release, op_ep_enable, op_ep_disable,
    op_ep_set_stall, op_ep_start_xfer, op_ep0_send_packet,
    op_ep0_recv_packet, op_ep0_status_in, op_ep0_status_out,
    op_ep0_stall, op_set_address, NULL
};

nyausb_backend_t nyausb_milandr_usb_backend(nyausb_milandr_usb_t *usb)
{
    nyausb_backend_t b;
    b.ops = &g_ops;
    b.ctx = usb;
    return b;
}
