/*
 * nyausb - WCH USBFS device-controller backend (CH32V307 / CH32V20x).
 *
 * Raw register access only. Register offsets follow the WCH USBFSD register
 * map (BASE_CTRL at 0x00, UEPn_DMA at 0x10 + 4n, UEPn_TX_LEN/TX_CTRL/RX_CTRL
 * at 0x30 + 4n).
 */
#include <stddef.h>
#include <string.h>

#include "nyausb_wch_usbfs.h"

/* ------------------------------------------------------------------------- */
/* Register offsets and bits                                                 */
/* ------------------------------------------------------------------------- */

#define WCH_REG_BASE_CTRL 0x00u
#define WCH_REG_UDEV_CTRL 0x01u
#define WCH_REG_INT_EN 0x02u
#define WCH_REG_DEV_ADDR 0x03u
#define WCH_REG_MIS_ST 0x05u
#define WCH_REG_INT_FG 0x06u
#define WCH_REG_INT_ST 0x07u
#define WCH_REG_RX_LEN 0x08u
#define WCH_REG_UEP4_1_MOD 0x0Cu
#define WCH_REG_UEP2_3_MOD 0x0Du
#define WCH_REG_UEP5_6_MOD 0x0Eu
#define WCH_REG_UEP7_MOD 0x0Fu
#define WCH_REG_UEP_DMA(n) (0x10u + 4u * (uint32_t)(n))
#define WCH_REG_UEP_TX_LEN(n) (0x30u + 4u * (uint32_t)(n))
#define WCH_REG_UEP_TX_CTRL(n) (0x32u + 4u * (uint32_t)(n))
#define WCH_REG_UEP_RX_CTRL(n) (0x33u + 4u * (uint32_t)(n))

#define UC_HOST_MODE 0x80u
#define UC_LOW_SPEED 0x40u
#define UC_DEV_PU_EN 0x20u
#define UC_INT_BUSY 0x08u
#define UC_RESET_SIE 0x04u
#define UC_CLR_ALL 0x02u
#define UC_DMA_EN 0x01u

#define UD_PD_DIS 0x80u
#define UD_LOW_SPEED 0x04u
#define UD_PORT_EN 0x01u

#define UIE_DEV_SOF 0x80u
#define UIE_FIFO_OV 0x10u
#define UIE_HST_SOF 0x08u
#define UIE_SUSPEND 0x04u
#define UIE_TRANSFER 0x02u
#define UIE_BUS_RST 0x01u

#define UIF_FIFO_OV 0x10u
#define UIF_HST_SOF 0x08u
#define UIF_SUSPEND 0x04u
#define UIF_TRANSFER 0x02u
#define UIF_BUS_RST 0x01u

#define UIS_IS_NAK 0x80u
#define UIS_TOG_OK 0x40u
#define UIS_TOKEN_MASK 0x30u
#define UIS_TOKEN_OUT 0x00u
#define UIS_TOKEN_SOF 0x10u
#define UIS_TOKEN_IN 0x20u
#define UIS_TOKEN_SETUP 0x30u
#define UIS_ENDP_MASK 0x0Fu

#define UMS_SUSPEND 0x04u

#define UDA_GP_BIT 0x80u
#define UDA_ADDR_MASK 0x7Fu

#define UEP_MOD_RX_EN 0x08u
#define UEP_MOD_TX_EN 0x04u
#define UEP_MOD_BUF_MOD 0x01u

#define UEP_T_AUTO_TOG 0x08u
#define UEP_T_TOG 0x04u
#define UEP_T_RES_MASK 0x03u
#define UEP_T_RES_ACK 0x00u
#define UEP_T_RES_NONE 0x01u
#define UEP_T_RES_NAK 0x02u
#define UEP_T_RES_STALL 0x03u

#define UEP_R_AUTO_TOG 0x08u
#define UEP_R_TOG 0x04u
#define UEP_R_RES_MASK 0x03u
#define UEP_R_RES_ACK 0x00u
#define UEP_R_RES_NONE 0x01u
#define UEP_R_RES_NAK 0x02u
#define UEP_R_RES_STALL 0x03u

#define EP0_IN_NONE 0u
#define EP0_IN_DATA 1u
#define EP0_IN_STATUS 2u

#define EP0_OUT_NONE 0u
#define EP0_OUT_DATA 1u
#define EP0_OUT_STATUS 2u

/* ------------------------------------------------------------------------- */
/* Register helpers                                                          */
/* ------------------------------------------------------------------------- */

static uint8_t rd8(const nyausb_wch_usbfs_t *usb, uint32_t off)
{
    return *(volatile uint8_t *)(usb->port.base + off);
}

static void wr8(nyausb_wch_usbfs_t *usb, uint32_t off, uint8_t val)
{
    *(volatile uint8_t *)(usb->port.base + off) = val;
}

static uint16_t rd16(const nyausb_wch_usbfs_t *usb, uint32_t off)
{
    return *(volatile uint16_t *)(usb->port.base + off);
}

static void wr16(nyausb_wch_usbfs_t *usb, uint32_t off, uint16_t val)
{
    *(volatile uint16_t *)(usb->port.base + off) = val;
}

static void wr32(nyausb_wch_usbfs_t *usb, uint32_t off, uint32_t val)
{
    *(volatile uint32_t *)(usb->port.base + off) = val;
}

static void short_delay(void)
{
    volatile uint32_t i = 2000u;
    while (i-- != 0u) {
    }
}

/* ------------------------------------------------------------------------- */
/* Endpoint slots and event queue                                            */
/* ------------------------------------------------------------------------- */

static nyausb_wch_usbfs_ep_slot_t *slot_by_num(nyausb_wch_usbfs_t *usb,
                                                uint8_t num)
{
    if (num == 0u || num > NYAUSB_WCH_USBFS_MAX_EPS) {
        return NULL;
    }
    return &usb->eps[num - 1u];
}

static nyausb_wch_usbfs_ep_slot_t *slot_by_addr(nyausb_wch_usbfs_t *usb,
                                                 uint8_t addr)
{
    nyausb_wch_usbfs_ep_slot_t *slot;

    slot = slot_by_num(usb, NYAUSB_EP_ADDR_NUM(addr));
    if (slot == NULL || slot->used == 0u || slot->addr != addr) {
        return NULL;
    }
    return slot;
}

static uint8_t *slot_buf(nyausb_wch_usbfs_t *usb, uint8_t num)
{
    return &usb->ep_buf[num - 1u][0];
}

static void queue_push(nyausb_wch_usbfs_t *usb, const nyausb_event_t *ev)
{
    uint8_t next;

    if (usb->event_count >= NYAUSB_WCH_USBFS_EVENT_QUEUE_SIZE) {
        usb->event_overflow++;
        return;
    }
    usb->events[usb->event_head] = *ev;
    next = (uint8_t)(usb->event_head + 1u);
    if (next >= NYAUSB_WCH_USBFS_EVENT_QUEUE_SIZE) {
        next = 0u;
    }
    usb->event_head = next;
    usb->event_count++;
}

static void queue_clear(nyausb_wch_usbfs_t *usb)
{
    usb->event_head = 0u;
    usb->event_tail = 0u;
    usb->event_count = 0u;
}

/* ------------------------------------------------------------------------- */
/* Endpoint mode / control helpers                                           */
/* ------------------------------------------------------------------------- */

static void ep_mod_set(nyausb_wch_usbfs_t *usb, uint8_t ep, bool rx_en,
                       bool tx_en)
{
    uint32_t off = 0u;
    uint8_t shift = 0u;
    uint8_t nib = (uint8_t)((rx_en ? UEP_MOD_RX_EN : 0u) |
                            (tx_en ? UEP_MOD_TX_EN : 0u));
    uint8_t v;

    switch (ep) {
    case 1u:
        off = WCH_REG_UEP4_1_MOD;
        shift = 4u;
        break;
    case 4u:
        off = WCH_REG_UEP4_1_MOD;
        shift = 0u;
        break;
    case 3u:
        off = WCH_REG_UEP2_3_MOD;
        shift = 4u;
        break;
    case 2u:
        off = WCH_REG_UEP2_3_MOD;
        shift = 0u;
        break;
    case 6u:
        off = WCH_REG_UEP5_6_MOD;
        shift = 4u;
        break;
    case 5u:
        off = WCH_REG_UEP5_6_MOD;
        shift = 0u;
        break;
    case 7u:
        off = WCH_REG_UEP7_MOD;
        shift = 0u;
        break;
    default:
        return;
    }
    v = rd8(usb, off);
    v = (uint8_t)(v & (uint8_t)~(uint8_t)(0x0Fu << shift));
    v = (uint8_t)(v | (uint8_t)(nib << shift));
    wr8(usb, off, v);
}

static void ep_set_tx_raw(nyausb_wch_usbfs_t *usb, uint8_t ep, uint8_t tog,
                          uint8_t res)
{
    wr8(usb, WCH_REG_UEP_TX_CTRL(ep),
        (uint8_t)((tog ? UEP_T_TOG : 0u) | (res & UEP_T_RES_MASK)));
}

static void ep_set_rx_raw(nyausb_wch_usbfs_t *usb, uint8_t ep, uint8_t tog,
                          uint8_t res)
{
    wr8(usb, WCH_REG_UEP_RX_CTRL(ep),
        (uint8_t)((tog ? UEP_R_TOG : 0u) | (res & UEP_R_RES_MASK)));
}

static void ep0_hw_reset(nyausb_wch_usbfs_t *usb)
{
    wr32(usb, WCH_REG_UEP_DMA(0u), (uint32_t)(uintptr_t)usb->ep0_buf);
    wr16(usb, WCH_REG_UEP_TX_LEN(0u), 0u);
    wr8(usb, WCH_REG_UEP_TX_CTRL(0u), UEP_T_RES_NAK);
    wr8(usb, WCH_REG_UEP_RX_CTRL(0u), UEP_R_RES_ACK);

    usb->ep0_in_kind = EP0_IN_NONE;
    usb->ep0_out_kind = EP0_OUT_NONE;
    usb->ep0_out_buf = NULL;
    usb->ep0_out_max = 0u;
    usb->ep0_tx_pending = 0u;
    usb->ep0_out_pending = 0u;
    usb->ep0_rx_len = 0u;
    usb->ep0_tx_tog = 1u;
    usb->ep0_rx_tog = 1u;
}

static void ep_runtime_reset(nyausb_wch_usbfs_t *usb)
{
    uint8_t n;

    for (n = 1u; n <= NYAUSB_WCH_USBFS_MAX_EPS; n++) {
        nyausb_wch_usbfs_ep_slot_t *slot = slot_by_num(usb, n);
        slot->enabled = 0u;
        slot->stalled = 0u;
        slot->busy = 0u;
        slot->zlp_stage = 0u;
        slot->tx_tog = 0u;
        slot->rx_tog = 0u;
        slot->ctr_rx = 0u;
        slot->ctr_tx = 0u;
        slot->rx_len = 0u;
        slot->xfer_len = 0u;
        slot->actual = 0u;
        slot->out_buf = NULL;
        slot->in_buf = NULL;
        slot->in_len = 0u;
        slot->in_off = 0u;
        slot->in_chunk = 0u;
        wr16(usb, WCH_REG_UEP_TX_LEN(n), 0u);
        wr8(usb, WCH_REG_UEP_TX_CTRL(n), UEP_T_RES_NAK);
        wr8(usb, WCH_REG_UEP_RX_CTRL(n), UEP_R_RES_NAK);
    }
}

static void ep0_hw_control_reset(nyausb_wch_usbfs_t *usb)
{
    wr32(usb, WCH_REG_UEP_DMA(0u), (uint32_t)(uintptr_t)usb->ep0_buf);
    wr16(usb, WCH_REG_UEP_TX_LEN(0u), 0u);
    wr8(usb, WCH_REG_UEP_TX_CTRL(0u), UEP_T_RES_NAK);
    wr8(usb, WCH_REG_UEP_RX_CTRL(0u), UEP_R_RES_ACK);
}

static void bus_reset_hw(nyausb_wch_usbfs_t *usb)
{
    wr8(usb, WCH_REG_DEV_ADDR, 0u);
    wr8(usb, WCH_REG_UEP4_1_MOD, 0u);
    wr8(usb, WCH_REG_UEP2_3_MOD, 0u);
    wr8(usb, WCH_REG_UEP5_6_MOD, 0u);
    wr8(usb, WCH_REG_UEP7_MOD, 0u);
    wr16(usb, WCH_REG_UEP_TX_LEN(0u), 0u);
    wr8(usb, WCH_REG_UEP_TX_CTRL(0u), UEP_T_RES_NAK);
    wr8(usb, WCH_REG_UEP_RX_CTRL(0u), UEP_R_RES_ACK);
    ep_runtime_reset(usb);
    ep0_hw_reset(usb);
    wr8(usb, WCH_REG_DEV_ADDR, 0u);
    usb->suspended = 0u;
}

/* ------------------------------------------------------------------------- */
/* Task-context pump                                                         */
/* ------------------------------------------------------------------------- */

static void pump_ep0(nyausb_wch_usbfs_t *usb)
{
    nyausb_event_t ev;

    if (usb->ep0_tx_pending != 0u) {
        uint8_t kind = usb->ep0_in_kind;
        usb->ep0_tx_pending = 0u;
        if (kind != EP0_IN_NONE) {
            usb->ep0_in_kind = EP0_IN_NONE;
            usb->ep0_tx_tog ^= 1u;
            memset(&ev, 0, sizeof(ev));
            ev.type = (kind == EP0_IN_DATA)
                          ? NYAUSB_EVENT_EP0_TX_DONE
                          : NYAUSB_EVENT_EP0_STATUS_DONE;
            queue_push(usb, &ev);
        }
    }

    if (usb->ep0_out_pending != 0u) {
        uint8_t kind = usb->ep0_out_kind;
        usb->ep0_out_pending = 0u;
        if (kind == EP0_OUT_DATA) {
            uint16_t count = usb->ep0_rx_len;
            uint16_t copy = (count < usb->ep0_out_max)
                                ? count
                                : usb->ep0_out_max;
            if (copy > 0u && usb->ep0_out_buf != NULL) {
                memcpy(usb->ep0_out_buf, usb->ep0_buf, copy);
            }
            usb->ep0_out_kind = EP0_OUT_NONE;
            usb->ep0_out_buf = NULL;
            usb->ep0_rx_tog ^= 1u;
            memset(&ev, 0, sizeof(ev));
            ev.type = NYAUSB_EVENT_EP0_RX_DONE;
            ev.u.ep0_rx.len = copy;
            queue_push(usb, &ev);
        } else if (kind == EP0_OUT_STATUS) {
            usb->ep0_out_kind = EP0_OUT_NONE;
            memset(&ev, 0, sizeof(ev));
            ev.type = NYAUSB_EVENT_EP0_STATUS_DONE;
            queue_push(usb, &ev);
        }
    }
}

static void pump_endpoints(nyausb_wch_usbfs_t *usb)
{
    uint8_t num;

    for (num = 1u; num <= NYAUSB_WCH_USBFS_MAX_EPS; num++) {
        nyausb_wch_usbfs_ep_slot_t *slot = slot_by_num(usb, num);
        nyausb_event_t ev;

        if (slot->used == 0u || slot->enabled == 0u) {
            slot->ctr_rx = 0u;
            slot->ctr_tx = 0u;
            continue;
        }

        if (NYAUSB_EP_ADDR_IS_IN(slot->addr)) {
            if (slot->ctr_tx == 0u) {
                continue;
            }
            slot->ctr_tx = 0u;
            if (slot->busy == 0u || slot->stalled != 0u) {
                continue;
            }
            slot->tx_tog ^= 1u;
            if (slot->in_off < slot->in_len) {
                slot->in_off = (uint16_t)(slot->in_off + slot->in_chunk);
                if (slot->in_off < slot->in_len) {
                    uint16_t chunk = (uint16_t)(slot->in_len - slot->in_off);
                    if (chunk > slot->spec.max_packet) {
                        chunk = slot->spec.max_packet;
                    }
                    if (slot->in_buf != NULL) {
                        memcpy(slot_buf(usb, num),
                               slot->in_buf + slot->in_off, chunk);
                    }
                    slot->in_chunk = chunk;
                    wr16(usb, WCH_REG_UEP_TX_LEN(num), chunk);
                    ep_set_tx_raw(usb, num, slot->tx_tog, UEP_T_RES_ACK);
                    continue;
                }
            }
            if (slot->zlp_stage != 0u) {
                slot->zlp_stage = 0u;
                wr16(usb, WCH_REG_UEP_TX_LEN(num), 0u);
                ep_set_tx_raw(usb, num, slot->tx_tog, UEP_T_RES_ACK);
                continue;
            }
            slot->busy = 0u;
            slot->in_buf = NULL;
            slot->in_len = 0u;
            slot->in_off = 0u;
            slot->in_chunk = 0u;
            memset(&ev, 0, sizeof(ev));
            ev.type = NYAUSB_EVENT_EP_COMPLETE;
            ev.u.ep_complete.addr = slot->addr;
            ev.u.ep_complete.status = NYAUSB_XFER_OK;
            ev.u.ep_complete.transferred = slot->xfer_len;
            queue_push(usb, &ev);
        } else {
            uint16_t count;
            uint16_t remaining;
            uint16_t copy;
            uint16_t mps = slot->spec.max_packet;

            if (slot->ctr_rx == 0u) {
                continue;
            }
            slot->ctr_rx = 0u;
            if (slot->busy == 0u || slot->stalled != 0u) {
                continue;
            }
            count = slot->rx_len;
            remaining = (slot->actual < slot->xfer_len)
                            ? (uint16_t)(slot->xfer_len - slot->actual)
                            : 0u;
            copy = (count < remaining) ? count : remaining;
            if (copy > 0u && slot->out_buf != NULL) {
                memcpy(slot->out_buf + slot->actual, slot_buf(usb, num), copy);
            }
            slot->actual = (uint16_t)(slot->actual + copy);
            slot->rx_tog ^= 1u;
            if (count < mps || slot->actual >= slot->xfer_len) {
                uint16_t actual = slot->actual;
                slot->busy = 0u;
                memset(&ev, 0, sizeof(ev));
                ev.type = NYAUSB_EVENT_EP_COMPLETE;
                ev.u.ep_complete.addr = slot->addr;
                ev.u.ep_complete.status = NYAUSB_XFER_OK;
                ev.u.ep_complete.transferred = actual;
                queue_push(usb, &ev);
            } else {
                ep_set_rx_raw(usb, num, slot->rx_tog, UEP_R_RES_ACK);
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Backend operations                                                        */
/* ------------------------------------------------------------------------- */

static nyausb_status_t op_init(void *ctx)
{
    nyausb_wch_usbfs_t *usb = (nyausb_wch_usbfs_t *)ctx;
    nyausb_status_t status;

    if (usb == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (usb->initialized != 0u) {
        return NYAUSB_OK;
    }
    if (usb->port.base == 0u || usb->port.hw_init == NULL ||
        usb->port.hw_deinit == NULL || usb->port.enter_critical == NULL ||
        usb->port.exit_critical == NULL) {
        return NYAUSB_ERR_INVALID;
    }

    memset(usb->eps, 0, sizeof(usb->eps));
    queue_clear(usb);
    usb->event_overflow = 0u;
    usb->ep0_max_packet = (uint8_t)NYAUSB_WCH_USBFS_MAX_PACKET;
    usb->suspended = 0u;

    status = usb->port.hw_init(usb->port.ctx);
    if (status != NYAUSB_OK) {
        return status;
    }

    usb->port.enter_critical(usb->port.ctx);
    wr8(usb, WCH_REG_BASE_CTRL,
        (uint8_t)(UC_RESET_SIE | UC_CLR_ALL));
    short_delay();
    wr8(usb, WCH_REG_BASE_CTRL, 0u);
    wr8(usb, WCH_REG_INT_EN, 0u);
    wr8(usb, WCH_REG_DEV_ADDR, 0u);
    wr8(usb, WCH_REG_UEP4_1_MOD, 0u);
    wr8(usb, WCH_REG_UEP2_3_MOD, 0u);
    wr8(usb, WCH_REG_UEP5_6_MOD, 0u);
    wr8(usb, WCH_REG_UEP7_MOD, 0u);
    wr8(usb, WCH_REG_UDEV_CTRL, 0u);
    ep0_hw_reset(usb);
    ep_runtime_reset(usb);
    usb->port.exit_critical(usb->port.ctx);

    usb->initialized = 1u;
    usb->connected = 0u;
    return NYAUSB_OK;
}

static void op_deinit(void *ctx)
{
    nyausb_wch_usbfs_t *usb = (nyausb_wch_usbfs_t *)ctx;

    if (usb == NULL || usb->initialized == 0u) {
        return;
    }
    usb->port.enter_critical(usb->port.ctx);
    wr8(usb, WCH_REG_INT_EN, 0u);
    wr8(usb, WCH_REG_UDEV_CTRL, 0u);
    wr8(usb, WCH_REG_BASE_CTRL,
        (uint8_t)(UC_RESET_SIE | UC_CLR_ALL));
    short_delay();
    wr8(usb, WCH_REG_BASE_CTRL, 0u);
    queue_clear(usb);
    usb->port.exit_critical(usb->port.ctx);
    usb->port.hw_deinit(usb->port.ctx);
    usb->initialized = 0u;
    usb->connected = 0u;
}

static nyausb_status_t op_info(const void *ctx, nyausb_backend_info_t *info)
{
    const nyausb_wch_usbfs_t *usb = (const nyausb_wch_usbfs_t *)ctx;

    if (info == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    info->caps = NYAUSB_BACKEND_CAP_FULL_SPEED;
    info->ep0_max_packet = usb->ep0_max_packet;
    return NYAUSB_OK;
}

static nyausb_status_t op_set_connected(void *ctx, bool connected)
{
    nyausb_wch_usbfs_t *usb = (nyausb_wch_usbfs_t *)ctx;

    if (usb == NULL || usb->initialized == 0u) {
        return NYAUSB_ERR_STATE;
    }
    usb->port.enter_critical(usb->port.ctx);
    if (connected) {
        queue_clear(usb);
        wr8(usb, WCH_REG_BASE_CTRL,
            (uint8_t)(UC_RESET_SIE | UC_CLR_ALL));
        short_delay();
        wr8(usb, WCH_REG_BASE_CTRL, 0u);
        wr8(usb, WCH_REG_INT_EN, 0u);
        wr8(usb, WCH_REG_DEV_ADDR, 0u);
        wr8(usb, WCH_REG_UEP4_1_MOD, 0u);
        wr8(usb, WCH_REG_UEP2_3_MOD, 0u);
        wr8(usb, WCH_REG_UEP5_6_MOD, 0u);
        wr8(usb, WCH_REG_UEP7_MOD, 0u);
        ep_runtime_reset(usb);
        ep0_hw_control_reset(usb);
        usb->ep0_tx_tog = 1u;
        usb->ep0_rx_tog = 1u;
        usb->ep0_in_kind = EP0_IN_NONE;
        usb->ep0_out_kind = EP0_OUT_NONE;
        usb->ep0_out_buf = NULL;
        usb->ep0_out_max = 0u;
        usb->ep0_tx_pending = 0u;
        usb->ep0_out_pending = 0u;
        wr8(usb, WCH_REG_INT_EN,
            (uint8_t)(UIE_SUSPEND | UIE_BUS_RST | UIE_TRANSFER |
                      UIE_DEV_SOF));
        wr8(usb, WCH_REG_BASE_CTRL,
            (uint8_t)(UC_DEV_PU_EN | UC_INT_BUSY | UC_DMA_EN));
        wr8(usb, WCH_REG_UDEV_CTRL, (uint8_t)(UD_PD_DIS | UD_PORT_EN));
    } else {
        wr8(usb, WCH_REG_INT_EN, 0u);
        wr8(usb, WCH_REG_UDEV_CTRL, 0u);
        wr8(usb, WCH_REG_BASE_CTRL, 0u);
    }
    usb->connected = connected ? 1u : 0u;
    usb->suspended = 0u;
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static bool op_poll_event(void *ctx, nyausb_event_t *event)
{
    nyausb_wch_usbfs_t *usb = (nyausb_wch_usbfs_t *)ctx;
    bool have = false;

    if (usb == NULL || usb->initialized == 0u) {
        return false;
    }
    usb->port.enter_critical(usb->port.ctx);
    pump_ep0(usb);
    pump_endpoints(usb);
    if (usb->event_count > 0u) {
        *event = usb->events[usb->event_tail];
        usb->event_tail++;
        if (usb->event_tail >= NYAUSB_WCH_USBFS_EVENT_QUEUE_SIZE) {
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
    nyausb_wch_usbfs_t *usb = (nyausb_wch_usbfs_t *)ctx;
    uint8_t num;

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
        spec->max_packet > NYAUSB_WCH_USBFS_MAX_PACKET) {
        return NYAUSB_ERR_INVALID;
    }

    usb->port.enter_critical(usb->port.ctx);
    for (num = 1u; num <= NYAUSB_WCH_USBFS_MAX_EPS; num++) {
        nyausb_wch_usbfs_ep_slot_t *slot = slot_by_num(usb, num);
        if (slot->used == 0u) {
            memset(slot, 0, sizeof(*slot));
            slot->used = 1u;
            slot->spec = *spec;
            slot->addr = (uint8_t)(num | spec->direction);
            *addr = slot->addr;
            usb->port.exit_critical(usb->port.ctx);
            return NYAUSB_OK;
        }
    }
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_ERR_NO_MEMORY;
}

static void op_ep_release(void *ctx, uint8_t addr)
{
    nyausb_wch_usbfs_t *usb = (nyausb_wch_usbfs_t *)ctx;
    nyausb_wch_usbfs_ep_slot_t *slot;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);

    if (usb == NULL) {
        return;
    }
    usb->port.enter_critical(usb->port.ctx);
    slot = slot_by_addr(usb, addr);
    if (slot != NULL) {
        if (slot->enabled != 0u) {
            ep_mod_set(usb, num, false, false);
            ep_set_tx_raw(usb, num, 0u, UEP_T_RES_NAK);
            ep_set_rx_raw(usb, num, 0u, UEP_R_RES_NAK);
        }
        memset(slot, 0, sizeof(*slot));
    }
    usb->port.exit_critical(usb->port.ctx);
}

static nyausb_status_t op_ep_enable(void *ctx, uint8_t addr)
{
    nyausb_wch_usbfs_t *usb = (nyausb_wch_usbfs_t *)ctx;
    nyausb_wch_usbfs_ep_slot_t *slot;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);
    bool is_in = NYAUSB_EP_ADDR_IS_IN(addr);

    if (usb == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    usb->port.enter_critical(usb->port.ctx);
    slot = slot_by_addr(usb, addr);
    if (slot == NULL) {
        usb->port.exit_critical(usb->port.ctx);
        return NYAUSB_ERR_NOT_FOUND;
    }
    slot->tx_tog = 0u;
    slot->rx_tog = 0u;
    slot->stalled = 0u;
    slot->busy = 0u;
    slot->zlp_stage = 0u;
    slot->xfer_len = 0u;
    slot->actual = 0u;
    slot->out_buf = NULL;
    slot->in_buf = NULL;
    slot->in_len = 0u;
    slot->in_off = 0u;
    slot->in_chunk = 0u;
    slot->ctr_rx = 0u;
    slot->ctr_tx = 0u;
    slot->rx_len = 0u;
    wr32(usb, WCH_REG_UEP_DMA(num), (uint32_t)(uintptr_t)slot_buf(usb, num));
    wr16(usb, WCH_REG_UEP_TX_LEN(num), 0u);
    ep_set_tx_raw(usb, num, 0u, UEP_T_RES_NAK);
    ep_set_rx_raw(usb, num, 0u, UEP_R_RES_NAK);
    ep_mod_set(usb, num, !is_in, is_in);
    slot->enabled = 1u;
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static void op_ep_disable(void *ctx, uint8_t addr)
{
    nyausb_wch_usbfs_t *usb = (nyausb_wch_usbfs_t *)ctx;
    nyausb_wch_usbfs_ep_slot_t *slot;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);

    if (usb == NULL) {
        return;
    }
    usb->port.enter_critical(usb->port.ctx);
    slot = slot_by_addr(usb, addr);
    if (slot != NULL) {
        ep_mod_set(usb, num, false, false);
        ep_set_tx_raw(usb, num, 0u, UEP_T_RES_NAK);
        ep_set_rx_raw(usb, num, 0u, UEP_R_RES_NAK);
        slot->enabled = 0u;
        slot->busy = 0u;
        slot->stalled = 0u;
        slot->zlp_stage = 0u;
        slot->ctr_rx = 0u;
        slot->ctr_tx = 0u;
        slot->out_buf = NULL;
        slot->in_buf = NULL;
        slot->in_len = 0u;
        slot->in_off = 0u;
        slot->in_chunk = 0u;
    }
    usb->port.exit_critical(usb->port.ctx);
}

static nyausb_status_t op_ep_set_stall(void *ctx, uint8_t addr, bool stall)
{
    nyausb_wch_usbfs_t *usb = (nyausb_wch_usbfs_t *)ctx;
    nyausb_wch_usbfs_ep_slot_t *slot;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);
    bool is_in = NYAUSB_EP_ADDR_IS_IN(addr);

    if (usb == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    usb->port.enter_critical(usb->port.ctx);
    slot = slot_by_addr(usb, addr);
    if (slot == NULL || slot->enabled == 0u) {
        usb->port.exit_critical(usb->port.ctx);
        return NYAUSB_ERR_NOT_FOUND;
    }
    slot->busy = 0u;
    slot->zlp_stage = 0u;
    slot->ctr_rx = 0u;
    slot->ctr_tx = 0u;
    slot->in_buf = NULL;
    slot->in_len = 0u;
    slot->in_off = 0u;
    slot->in_chunk = 0u;
    if (stall) {
        slot->stalled = 1u;
        if (is_in) {
            ep_set_tx_raw(usb, num, slot->tx_tog, UEP_T_RES_STALL);
        } else {
            ep_set_rx_raw(usb, num, slot->rx_tog, UEP_R_RES_STALL);
        }
    } else {
        slot->stalled = 0u;
        if (is_in) {
            slot->tx_tog = 0u;
            ep_set_tx_raw(usb, num, 0u, UEP_T_RES_NAK);
        } else {
            slot->rx_tog = 0u;
            ep_set_rx_raw(usb, num, 0u, UEP_R_RES_NAK);
        }
    }
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep_start_xfer(void *ctx, uint8_t addr, void *buf,
                                        uint16_t len, uint32_t flags)
{
    nyausb_wch_usbfs_t *usb = (nyausb_wch_usbfs_t *)ctx;
    nyausb_wch_usbfs_ep_slot_t *slot;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);
    bool is_in = NYAUSB_EP_ADDR_IS_IN(addr);

    if (usb == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    usb->port.enter_critical(usb->port.ctx);
    slot = slot_by_addr(usb, addr);
    if (slot == NULL || slot->enabled == 0u) {
        usb->port.exit_critical(usb->port.ctx);
        return NYAUSB_ERR_STATE;
    }
    if (slot->busy != 0u) {
        usb->port.exit_critical(usb->port.ctx);
        return NYAUSB_ERR_BUSY;
    }
    if (slot->stalled != 0u) {
        usb->port.exit_critical(usb->port.ctx);
        return NYAUSB_ERR_STATE;
    }
    if (len > 0u && buf == NULL) {
        usb->port.exit_critical(usb->port.ctx);
        return NYAUSB_ERR_INVALID;
    }

    if (is_in) {
        uint16_t chunk = len;
        if (chunk > slot->spec.max_packet) {
            chunk = slot->spec.max_packet;
        }
        if (chunk > 0u) {
            memcpy(slot_buf(usb, num), buf, chunk);
        }
        slot->in_buf = (const uint8_t *)buf;
        slot->in_len = len;
        slot->in_off = 0u;
        slot->in_chunk = chunk;
        wr16(usb, WCH_REG_UEP_TX_LEN(num), chunk);
        slot->xfer_len = len;
        slot->actual = len;
        slot->zlp_stage =
            ((flags & NYAUSB_XFER_ZLP) != 0u && len > 0u) ? 1u : 0u;
        slot->ctr_tx = 0u;
        slot->busy = 1u;
        ep_set_tx_raw(usb, num, slot->tx_tog, UEP_T_RES_ACK);
    } else {
        slot->out_buf = (uint8_t *)buf;
        slot->xfer_len = len;
        slot->actual = 0u;
        slot->zlp_stage = 0u;
        slot->ctr_rx = 0u;
        slot->busy = 1u;
        ep_set_rx_raw(usb, num, slot->rx_tog, UEP_R_RES_ACK);
    }
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep0_send_packet(void *ctx, const void *data,
                                          uint8_t len)
{
    nyausb_wch_usbfs_t *usb = (nyausb_wch_usbfs_t *)ctx;

    if (usb == NULL || len > NYAUSB_WCH_USBFS_MAX_PACKET ||
        (len > 0u && data == NULL)) {
        return NYAUSB_ERR_INVALID;
    }
    usb->port.enter_critical(usb->port.ctx);
    if (len > 0u) {
        memcpy(usb->ep0_buf, data, len);
    }
    wr16(usb, WCH_REG_UEP_TX_LEN(0u), len);
    usb->ep0_in_kind = EP0_IN_DATA;
    usb->ep0_tx_pending = 0u;
    ep_set_tx_raw(usb, 0u, usb->ep0_tx_tog, UEP_T_RES_ACK);
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep0_status_in(void *ctx)
{
    nyausb_wch_usbfs_t *usb = (nyausb_wch_usbfs_t *)ctx;

    if (usb == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    usb->port.enter_critical(usb->port.ctx);
    wr16(usb, WCH_REG_UEP_TX_LEN(0u), 0u);
    usb->ep0_in_kind = EP0_IN_STATUS;
    usb->ep0_tx_pending = 0u;
    ep_set_tx_raw(usb, 0u, usb->ep0_tx_tog, UEP_T_RES_ACK);
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep0_recv_packet(void *ctx, void *buf,
                                          uint8_t max_len)
{
    nyausb_wch_usbfs_t *usb = (nyausb_wch_usbfs_t *)ctx;

    if (usb == NULL || buf == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (max_len > NYAUSB_WCH_USBFS_MAX_PACKET) {
        max_len = (uint8_t)NYAUSB_WCH_USBFS_MAX_PACKET;
    }
    usb->port.enter_critical(usb->port.ctx);
    usb->ep0_out_buf = (uint8_t *)buf;
    usb->ep0_out_max = max_len;
    usb->ep0_out_kind = EP0_OUT_DATA;
    usb->ep0_out_pending = 0u;
    ep_set_rx_raw(usb, 0u, usb->ep0_rx_tog, UEP_R_RES_ACK);
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep0_status_out(void *ctx)
{
    nyausb_wch_usbfs_t *usb = (nyausb_wch_usbfs_t *)ctx;

    if (usb == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    usb->port.enter_critical(usb->port.ctx);
    usb->ep0_out_buf = NULL;
    usb->ep0_out_max = 0u;
    usb->ep0_out_kind = EP0_OUT_STATUS;
    usb->ep0_out_pending = 0u;
    usb->ep0_rx_tog = 1u;
    ep_set_rx_raw(usb, 0u, 1u, UEP_R_RES_ACK);
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static void op_ep0_stall(void *ctx)
{
    nyausb_wch_usbfs_t *usb = (nyausb_wch_usbfs_t *)ctx;

    if (usb == NULL) {
        return;
    }
    usb->port.enter_critical(usb->port.ctx);
    usb->ep0_in_kind = EP0_IN_NONE;
    usb->ep0_out_kind = EP0_OUT_NONE;
    usb->ep0_tx_pending = 0u;
    usb->ep0_out_pending = 0u;
    ep_set_tx_raw(usb, 0u, 1u, UEP_T_RES_STALL);
    ep_set_rx_raw(usb, 0u, 1u, UEP_R_RES_STALL);
    usb->port.exit_critical(usb->port.ctx);
}

static void op_set_address(void *ctx, uint8_t addr)
{
    nyausb_wch_usbfs_t *usb = (nyausb_wch_usbfs_t *)ctx;

    if (usb == NULL) {
        return;
    }
    usb->port.enter_critical(usb->port.ctx);
    wr8(usb, WCH_REG_DEV_ADDR,
        (uint8_t)((rd8(usb, WCH_REG_DEV_ADDR) & UDA_GP_BIT) |
                  (addr & UDA_ADDR_MASK)));
    usb->port.exit_critical(usb->port.ctx);
}

static const nyausb_backend_ops_t g_wch_usbfs_ops = {
    op_init,
    op_deinit,
    op_info,
    op_set_connected,
    op_poll_event,
    op_ep_reserve,
    op_ep_release,
    op_ep_enable,
    op_ep_disable,
    op_ep_set_stall,
    op_ep_start_xfer,
    op_ep0_send_packet,
    op_ep0_recv_packet,
    op_ep0_status_in,
    op_ep0_status_out,
    op_ep0_stall,
    op_set_address,
    NULL
};

nyausb_backend_t nyausb_wch_usbfs_backend(nyausb_wch_usbfs_t *usb)
{
    nyausb_backend_t backend;

    backend.ops = &g_wch_usbfs_ops;
    backend.ctx = usb;
    return backend;
}

/* ------------------------------------------------------------------------- */
/* Interrupt handler                                                         */
/* ------------------------------------------------------------------------- */

void nyausb_wch_usbfs_isr(nyausb_wch_usbfs_t *usb)
{
    uint8_t intflag;
    uint8_t intst;

    if (usb == NULL || usb->initialized == 0u) {
        return;
    }
    intflag = rd8(usb, WCH_REG_INT_FG);
    intst = rd8(usb, WCH_REG_INT_ST);

    if ((intflag & UIF_TRANSFER) != 0u) {
        uint8_t token = (uint8_t)(intst & UIS_TOKEN_MASK);
        uint8_t ep = (uint8_t)(intst & UIS_ENDP_MASK);

        if (token == UIS_TOKEN_SETUP) {
            nyausb_event_t ev;
            uint8_t i;

            wr8(usb, WCH_REG_UEP_TX_CTRL(0u),
                (uint8_t)(UEP_T_TOG | UEP_T_RES_NAK));
            wr8(usb, WCH_REG_UEP_RX_CTRL(0u),
                (uint8_t)(UEP_R_TOG | UEP_R_RES_NAK));
            usb->ep0_tx_tog = 1u;
            usb->ep0_rx_tog = 1u;
            usb->ep0_in_kind = EP0_IN_NONE;
            usb->ep0_out_kind = EP0_OUT_NONE;
            usb->ep0_tx_pending = 0u;
            usb->ep0_out_pending = 0u;
            memset(&ev, 0, sizeof(ev));
            ev.type = NYAUSB_EVENT_SETUP;
            for (i = 0u; i < 8u; i++) {
                ev.u.setup.setup[i] = usb->ep0_buf[i];
            }
            queue_push(usb, &ev);
        } else if (token == UIS_TOKEN_IN) {
            if (ep == 0u) {
                wr8(usb, WCH_REG_UEP_TX_CTRL(0u),
                    (uint8_t)((usb->ep0_tx_tog ? UEP_T_TOG : 0u) |
                              UEP_T_RES_NAK));
                usb->ep0_tx_pending = 1u;
            } else {
                nyausb_wch_usbfs_ep_slot_t *slot = slot_by_num(usb, ep);
                if (slot != NULL) {
                    ep_set_tx_raw(usb, ep, slot->tx_tog, UEP_T_RES_NAK);
                    slot->ctr_tx = 1u;
                }
            }
        } else if (token == UIS_TOKEN_OUT) {
            if (ep == 0u) {
                usb->ep0_rx_len = rd16(usb, WCH_REG_RX_LEN);
                wr8(usb, WCH_REG_UEP_RX_CTRL(0u),
                    (uint8_t)((usb->ep0_rx_tog ? UEP_R_TOG : 0u) |
                              UEP_R_RES_NAK));
                usb->ep0_out_pending = 1u;
            } else {
                nyausb_wch_usbfs_ep_slot_t *slot = slot_by_num(usb, ep);
                if (slot != NULL) {
                    slot->rx_len = rd16(usb, WCH_REG_RX_LEN);
                    ep_set_rx_raw(usb, ep, slot->rx_tog, UEP_R_RES_NAK);
                    slot->ctr_rx = 1u;
                }
            }
        } else if (token == UIS_TOKEN_SOF) {
            nyausb_event_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.type = NYAUSB_EVENT_SOF;
            ev.u.sof.frame = 0u;
            queue_push(usb, &ev);
        }
        wr8(usb, WCH_REG_INT_FG, UIF_TRANSFER);
    }

    if ((intflag & UIF_BUS_RST) != 0u) {
        nyausb_event_t ev;
        wr8(usb, WCH_REG_INT_FG, UIF_BUS_RST);
        queue_clear(usb);
        bus_reset_hw(usb);
        memset(&ev, 0, sizeof(ev));
        ev.type = NYAUSB_EVENT_RESET;
        queue_push(usb, &ev);
    }

    if ((intflag & UIF_SUSPEND) != 0u) {
        nyausb_event_t ev;
        wr8(usb, WCH_REG_INT_FG, UIF_SUSPEND);
        if ((rd8(usb, WCH_REG_MIS_ST) & UMS_SUSPEND) != 0u) {
            if (usb->suspended == 0u) {
                usb->suspended = 1u;
                memset(&ev, 0, sizeof(ev));
                ev.type = NYAUSB_EVENT_SUSPEND;
                queue_push(usb, &ev);
            }
        } else if (usb->suspended != 0u) {
            usb->suspended = 0u;
            memset(&ev, 0, sizeof(ev));
            ev.type = NYAUSB_EVENT_RESUME;
            queue_push(usb, &ev);
        }
    }

    if ((intflag & (UIF_FIFO_OV | UIF_HST_SOF)) != 0u) {
        wr8(usb, WCH_REG_INT_FG,
            (uint8_t)(intflag & (UIF_FIFO_OV | UIF_HST_SOF)));
    }
}
