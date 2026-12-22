/*
 * nyausb - STM32 USB FS device controller backend.
 *
 * Raw register access only (no CMSIS/SPL): the USB register block is a set of
 * 16-bit registers spaced 4 bytes apart; the PMA is at base + 0x400 and uses
 * 16-bit words spaced 4 bytes apart (address field value is the PMA byte
 * offset divided by 2).
 */
#include <stddef.h>
#include <string.h>

#include "nyausb_stm32_usb_fs.h"

/* ------------------------------------------------------------------------- */
/* Register definitions                                                      */
/* ------------------------------------------------------------------------- */

#define USB_REG_CNTR 0x40u
#define USB_REG_ISTR 0x44u
#define USB_REG_FNR 0x48u
#define USB_REG_DADDR 0x4Cu
#define USB_REG_BTABLE 0x50u
#define USB_REG_EPR(n) (0x00u + 4u * (uint32_t)(n))
#define USB_PMA_OFFSET 0x400u

#define USB_CNTR_CTRM 0x8000u
#define USB_CNTR_DOVRM 0x4000u
#define USB_CNTR_ERRM 0x2000u
#define USB_CNTR_WKUPM 0x1000u
#define USB_CNTR_SUSPM 0x0800u
#define USB_CNTR_RESETM 0x0400u
#define USB_CNTR_SOFM 0x0200u
#define USB_CNTR_ESOFM 0x0100u
#define USB_CNTR_FSUSP 0x0008u
#define USB_CNTR_PDWN 0x0002u
#define USB_CNTR_FRES 0x0001u

#define USB_ISTR_CTR 0x8000u
#define USB_ISTR_DOVR 0x4000u
#define USB_ISTR_ERR 0x2000u
#define USB_ISTR_WKUP 0x1000u
#define USB_ISTR_SUSP 0x0800u
#define USB_ISTR_RESET 0x0400u
#define USB_ISTR_SOF 0x0200u
#define USB_ISTR_ESOF 0x0100u
#define USB_ISTR_EP_ID 0x000Fu

#define USB_DADDR_EF 0x0080u

#define EP_CTR_RX 0x8000u
#define EP_DTOG_RX 0x4000u
#define EP_STAT_RX 0x3000u
#define EP_SETUP 0x0800u
#define EP_TYPE 0x0600u
#define EP_KIND 0x0100u
#define EP_CTR_TX 0x0080u
#define EP_DTOG_TX 0x0040u
#define EP_STAT_TX 0x0030u
#define EP_ADDR 0x000Fu

#define EP_TYPE_BULK 0x0000u
#define EP_TYPE_CONTROL 0x0200u
#define EP_TYPE_ISO 0x0400u
#define EP_TYPE_INTERRUPT 0x0600u

#define EP_TX_DIS 0x0000u
#define EP_TX_STALL 0x0010u
#define EP_TX_NAK 0x0020u
#define EP_TX_VALID 0x0030u

#define EP_RX_DIS 0x0000u
#define EP_RX_STALL 0x1000u
#define EP_RX_NAK 0x2000u
#define EP_RX_VALID 0x3000u

/* Non-toggle register fields (CTR bits are preserved by writing one). */
#define EP_CFG_MASK                                                        \
    (EP_CTR_RX | EP_SETUP | EP_TYPE | EP_KIND | EP_CTR_TX | EP_ADDR)

#define EP0_RX_ADDR 0x40u
#define EP0_TX_ADDR 0x80u
#define EP0_PMA_END 0xC0u

#define EP0_IN_NONE 0u
#define EP0_IN_DATA 1u
#define EP0_IN_STATUS 2u

#define EP0_OUT_NONE 0u
#define EP0_OUT_DATA 1u
#define EP0_OUT_STATUS 2u

/* ------------------------------------------------------------------------- */
/* Register and PMA helpers                                                  */
/* ------------------------------------------------------------------------- */

static uint8_t pma_access_units(const nyausb_stm32_usb_fs_t *usb)
{
    return (usb->port.pma_access == 1u) ? 1u : 2u;
}

static uint16_t usb_rd(const nyausb_stm32_usb_fs_t *usb, uint32_t off)
{
    if (pma_access_units(usb) == 1u) {
        return *(volatile uint16_t *)(usb->port.base + off);
    }
    return (uint16_t)(*(volatile uint32_t *)(usb->port.base + off) & 0xFFFFu);
}

static void usb_wr(nyausb_stm32_usb_fs_t *usb, uint32_t off, uint16_t val)
{
    if (pma_access_units(usb) == 1u) {
        *(volatile uint16_t *)(usb->port.base + off) = val;
    } else {
        *(volatile uint32_t *)(usb->port.base + off) = (uint32_t)val;
    }
}

static uintptr_t pma_ptr(const nyausb_stm32_usb_fs_t *usb, uint32_t off)
{
    return usb->port.base + USB_PMA_OFFSET + off;
}

static void pma_wr32(const nyausb_stm32_usb_fs_t *usb, uint32_t off,
                     uint32_t val)
{
    *(volatile uint32_t *)pma_ptr(usb, off) = val;
}

static uint32_t pma_rd32(const nyausb_stm32_usb_fs_t *usb, uint32_t off)
{
    return *(volatile uint32_t *)pma_ptr(usb, off);
}

/* Offset of a BTABLE descriptor field from the PMA base (CPU address). */
static uint32_t ep_field_off(const nyausb_stm32_usb_fs_t *usb, uint8_t ep,
                             uint8_t field)
{
    return ((uint32_t)ep * 8u + (uint32_t)field) *
           (uint32_t)pma_access_units(usb);
}

static void ep_field_wr(const nyausb_stm32_usb_fs_t *usb, uint8_t ep,
                        uint8_t field, uint16_t val)
{
    uint32_t off = ep_field_off(usb, ep, field);

    if (pma_access_units(usb) == 1u) {
        *(volatile uint16_t *)pma_ptr(usb, off) = val;
    } else {
        pma_wr32(usb, off, (uint32_t)val);
    }
}

static uint16_t ep_field_rd(const nyausb_stm32_usb_fs_t *usb, uint8_t ep,
                            uint8_t field)
{
    uint32_t off = ep_field_off(usb, ep, field);

    if (pma_access_units(usb) == 1u) {
        return *(volatile uint16_t *)pma_ptr(usb, off);
    }
    return (uint16_t)(pma_rd32(usb, off) & 0xFFFFu);
}

/* Copies len bytes between linear memory and PMA at address-field addr. */
static void pma_write_data(const nyausb_stm32_usb_fs_t *usb, uint16_t addr,
                           const uint8_t *src, uint16_t len)
{
    uint32_t bytes = (uint32_t)addr * (uint32_t)pma_access_units(usb);
    uintptr_t base = pma_ptr(usb, bytes);
    uint32_t stride = (uint32_t)pma_access_units(usb) * 2u;
    uint16_t words = (uint16_t)((len + 1u) >> 1);
    uint16_t i;

    for (i = 0u; i < words; i++) {
        uint16_t lo = src[(uint16_t)(i * 2u)];
        uint16_t hi = ((uint16_t)(i * 2u) + 1u < len)
                          ? src[(uint16_t)(i * 2u) + 1u]
                          : 0u;
        *(volatile uint16_t *)(base + stride * (uint32_t)i) =
            (uint16_t)(lo | (uint16_t)(hi << 8));
    }
}

static void pma_read_data(const nyausb_stm32_usb_fs_t *usb, uint16_t addr,
                          uint8_t *dst, uint16_t len)
{
    uint32_t bytes = (uint32_t)addr * (uint32_t)pma_access_units(usb);
    uintptr_t base = pma_ptr(usb, bytes);
    uint32_t stride = (uint32_t)pma_access_units(usb) * 2u;
    uint16_t words = (uint16_t)((len + 1u) >> 1);
    uint16_t i;

    for (i = 0u; i < words; i++) {
        uint16_t v = *(volatile uint16_t *)(base + stride * (uint32_t)i);
        uint16_t idx = (uint16_t)(i * 2u);
        dst[idx] = (uint8_t)(v & 0xFFu);
        if ((uint16_t)(idx + 1u) < len) {
            dst[idx + 1u] = (uint8_t)(v >> 8);
        }
    }
}

static void ep_set_tx_addr(const nyausb_stm32_usb_fs_t *usb, uint8_t ep,
                           uint16_t addr)
{
    ep_field_wr(usb, ep, 0u, (uint16_t)(addr & 0xFFFEu));
}

static void ep_set_rx_addr(const nyausb_stm32_usb_fs_t *usb, uint8_t ep,
                           uint16_t addr)
{
    ep_field_wr(usb, ep, 4u, (uint16_t)(addr & 0xFFFEu));
}

static void ep_set_tx_count(const nyausb_stm32_usb_fs_t *usb, uint8_t ep,
                            uint16_t count)
{
    ep_field_wr(usb, ep, 2u, (uint16_t)(count & 0x03FFu));
}

static uint16_t ep_get_rx_count(const nyausb_stm32_usb_fs_t *usb, uint8_t ep)
{
    return (uint16_t)(ep_field_rd(usb, ep, 6u) & 0x03FFu);
}

/* Encodes the RX buffer size into COUNT_RX (BL_SIZE + NUM_BLOCK). */
static uint16_t rx_count_enc(uint16_t mps)
{
    uint16_t nb;

    if (mps > 62u) {
        nb = (uint16_t)(mps >> 5);
        if ((mps & 31u) == 0u) {
            nb--;
        }
        return (uint16_t)(0x8000u | (uint16_t)(nb << 10));
    }
    nb = (uint16_t)(mps >> 1);
    if ((mps & 1u) != 0u) {
        nb++;
    }
    return (uint16_t)(nb << 10);
}

static void ep_set_rx_count(const nyausb_stm32_usb_fs_t *usb, uint8_t ep,
                            uint16_t mps)
{
    ep_field_wr(usb, ep, 6u, rx_count_enc(mps));
}

/* ------------------------------------------------------------------------- */
/* Endpoint register helpers (toggle bits / rc_w0 CTR bits)                  */
/* ------------------------------------------------------------------------- */

static uint16_t ep_read(const nyausb_stm32_usb_fs_t *usb, uint8_t ep)
{
    return usb_rd(usb, USB_REG_EPR(ep));
}

static void ep_write(nyausb_stm32_usb_fs_t *usb, uint8_t ep, uint16_t val)
{
    usb_wr(usb, USB_REG_EPR(ep), val);
}

static void ep_set_tx_status(nyausb_stm32_usb_fs_t *usb, uint8_t ep,
                             uint16_t stat)
{
    uint16_t cur = ep_read(usb, ep);
    uint16_t w = (uint16_t)((cur & (EP_CFG_MASK | EP_STAT_TX)) |
                            EP_CTR_RX | EP_CTR_TX);
    w ^= (uint16_t)(stat & EP_STAT_TX);
    ep_write(usb, ep, w);
}

static void ep_set_rx_status(nyausb_stm32_usb_fs_t *usb, uint8_t ep,
                             uint16_t stat)
{
    uint16_t cur = ep_read(usb, ep);
    uint16_t w = (uint16_t)((cur & (EP_CFG_MASK | EP_STAT_RX)) |
                            EP_CTR_RX | EP_CTR_TX);
    w ^= (uint16_t)(stat & EP_STAT_RX);
    ep_write(usb, ep, w);
}

static void ep_configure(nyausb_stm32_usb_fs_t *usb, uint8_t ep,
                         uint16_t type_reg)
{
    uint16_t cur = ep_read(usb, ep);
    uint16_t w = (uint16_t)(type_reg | (uint16_t)(ep & EP_ADDR) |
                            (cur & EP_SETUP) | EP_CTR_RX | EP_CTR_TX);
    ep_write(usb, ep, w);
}

static void ep_clear_ctr(nyausb_stm32_usb_fs_t *usb, uint8_t ep,
                         uint16_t mask)
{
    uint16_t cur = ep_read(usb, ep);
    uint16_t w = (uint16_t)((cur & EP_CFG_MASK) | EP_CTR_RX | EP_CTR_TX);
    w &= (uint16_t)~mask;
    ep_write(usb, ep, w);
}

static void ep_clear_dtog(nyausb_stm32_usb_fs_t *usb, uint8_t ep,
                          uint16_t dtog_mask)
{
    uint16_t cur = ep_read(usb, ep);
    uint16_t w = (uint16_t)((cur & EP_CFG_MASK) | EP_CTR_RX | EP_CTR_TX);
    if ((cur & dtog_mask) != 0u) {
        w |= (uint16_t)(dtog_mask & (EP_DTOG_TX | EP_DTOG_RX));
    }
    ep_write(usb, ep, w);
}

/* ------------------------------------------------------------------------- */
/* Endpoint slots and event queue                                            */
/* ------------------------------------------------------------------------- */

static nyausb_stm32_usb_fs_ep_slot_t *slot_by_num(nyausb_stm32_usb_fs_t *usb,
                                                   uint8_t num)
{
    if (num == 0u || num > NYAUSB_STM32_USB_FS_MAX_EPS) {
        return NULL;
    }
    return &usb->eps[num - 1u];
}

static nyausb_stm32_usb_fs_ep_slot_t *slot_by_addr(nyausb_stm32_usb_fs_t *usb,
                                                    uint8_t addr)
{
    nyausb_stm32_usb_fs_ep_slot_t *slot;

    slot = slot_by_num(usb, NYAUSB_EP_ADDR_NUM(addr));
    if (slot == NULL || slot->used == 0u || slot->addr != addr) {
        return NULL;
    }
    return slot;
}

static void queue_push(nyausb_stm32_usb_fs_t *usb, const nyausb_event_t *ev)
{
    uint8_t next;

    if (usb->event_count >= NYAUSB_STM32_USB_FS_EVENT_QUEUE_SIZE) {
        usb->event_overflow++;
        return;
    }
    usb->events[usb->event_head] = *ev;
    next = (uint8_t)(usb->event_head + 1u);
    if (next >= NYAUSB_STM32_USB_FS_EVENT_QUEUE_SIZE) {
        next = 0u;
    }
    usb->event_head = next;
    usb->event_count++;
}

static void queue_clear(nyausb_stm32_usb_fs_t *usb)
{
    usb->event_head = 0u;
    usb->event_tail = 0u;
    usb->event_count = 0u;
}

/* ------------------------------------------------------------------------- */
/* Hardware reset / EP0 setup                                                */
/* ------------------------------------------------------------------------- */

static uint16_t ep_type_reg(uint8_t spec_type)
{
    switch (spec_type) {
    case NYAUSB_EP_TYPE_BULK:
        return EP_TYPE_BULK;
    case NYAUSB_EP_TYPE_INTERRUPT:
        return EP_TYPE_INTERRUPT;
    case NYAUSB_EP_TYPE_ISO:
        return EP_TYPE_ISO;
    default:
        return EP_TYPE_CONTROL;
    }
}

static void ep0_hw_setup(nyausb_stm32_usb_fs_t *usb)
{
    ep_set_rx_addr(usb, 0u, EP0_RX_ADDR);
    ep_set_tx_addr(usb, 0u, EP0_TX_ADDR);
    ep_configure(usb, 0u, EP_TYPE_CONTROL);
    ep_clear_dtog(usb, 0u, (uint16_t)(EP_DTOG_TX | EP_DTOG_RX));
    ep_set_tx_count(usb, 0u, 0u);
    ep_set_rx_count(usb, 0u, NYAUSB_STM32_USB_FS_MAX_PACKET);
    ep_set_tx_status(usb, 0u, EP_TX_NAK);
    ep_set_rx_status(usb, 0u, EP_RX_VALID);
}

static void bus_reset_hw(nyausb_stm32_usb_fs_t *usb)
{
    uint8_t n;

    for (n = 1u; n <= NYAUSB_STM32_USB_FS_MAX_EPS; n++) {
        nyausb_stm32_usb_fs_ep_slot_t *slot = slot_by_num(usb, n);
        slot->enabled = 0u;
        slot->stalled = 0u;
        slot->busy = 0u;
        slot->zlp_stage = 0u;
        slot->ctr_rx = 0u;
        slot->ctr_tx = 0u;
        slot->xfer_len = 0u;
        slot->actual = 0u;
        slot->out_buf = NULL;
        ep_set_tx_status(usb, n, EP_TX_DIS);
        ep_set_rx_status(usb, n, EP_RX_DIS);
        ep_clear_ctr(usb, n, (uint16_t)(EP_CTR_RX | EP_CTR_TX));
    }
    usb->ep0_in_kind = EP0_IN_NONE;
    usb->ep0_out_kind = EP0_OUT_NONE;
    usb->ep0_out_buf = NULL;
    usb->ep0_out_max = 0u;
    usb->ep0_tx_pending = 0u;
    usb->ep0_out_pending = 0u;
    usb->suspended = 0u;

    usb_wr(usb, USB_REG_BTABLE, 0u);
    ep0_hw_setup(usb);
    usb_wr(usb, USB_REG_DADDR, USB_DADDR_EF);
}

/* ------------------------------------------------------------------------- */
/* Task-context FIFO pump                                                    */
/* ------------------------------------------------------------------------- */

static void pump_ep0(nyausb_stm32_usb_fs_t *usb)
{
    nyausb_event_t ev;

    if (usb->ep0_tx_pending != 0u) {
        uint8_t kind = usb->ep0_in_kind;
        usb->ep0_tx_pending = 0u;
        if (kind != EP0_IN_NONE) {
            usb->ep0_in_kind = EP0_IN_NONE;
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
            uint16_t count = ep_get_rx_count(usb, 0u);
            uint16_t copy = (count < usb->ep0_out_max)
                                ? count
                                : usb->ep0_out_max;
            if (copy > 0u && usb->ep0_out_buf != NULL) {
                pma_read_data(usb, EP0_RX_ADDR, usb->ep0_out_buf, copy);
            }
            usb->ep0_out_kind = EP0_OUT_NONE;
            usb->ep0_out_buf = NULL;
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

static void pump_endpoints(nyausb_stm32_usb_fs_t *usb)
{
    uint8_t num;

    for (num = 1u; num <= NYAUSB_STM32_USB_FS_MAX_EPS; num++) {
        nyausb_stm32_usb_fs_ep_slot_t *slot = slot_by_num(usb, num);
        nyausb_event_t ev;

        if (slot->used == 0u || slot->enabled == 0u ||
            slot->busy == 0u || slot->stalled != 0u) {
            continue;
        }

        if (NYAUSB_EP_ADDR_IS_IN(slot->addr)) {
            if (slot->ctr_tx == 0u) {
                continue;
            }
            slot->ctr_tx = 0u;
            if (slot->zlp_stage != 0u) {
                slot->zlp_stage = 0u;
                ep_set_tx_count(usb, num, 0u);
                ep_set_tx_status(usb, num, EP_TX_VALID);
                continue;
            }
            slot->busy = 0u;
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
            count = ep_get_rx_count(usb, num);
            remaining = (slot->actual < slot->xfer_len)
                            ? (uint16_t)(slot->xfer_len - slot->actual)
                            : 0u;
            copy = (count < remaining) ? count : remaining;
            if (copy > 0u && slot->out_buf != NULL) {
                pma_read_data(usb, slot->buf_addr, slot->out_buf + slot->actual,
                              copy);
            }
            slot->actual = (uint16_t)(slot->actual + copy);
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
                ep_set_rx_count(usb, num, mps);
                ep_set_rx_status(usb, num, EP_RX_VALID);
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Backend operations                                                        */
/* ------------------------------------------------------------------------- */

static nyausb_status_t op_init(void *ctx)
{
    nyausb_stm32_usb_fs_t *usb = (nyausb_stm32_usb_fs_t *)ctx;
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
    if (usb->port.pma_size == 0u) {
        usb->port.pma_size = (uint16_t)NYAUSB_STM32_USB_FS_PMA_SIZE;
    }

    memset(usb->eps, 0, sizeof(usb->eps));
    queue_clear(usb);
    usb->event_overflow = 0u;
    usb->ep0_max_packet = (uint8_t)NYAUSB_STM32_USB_FS_MAX_PACKET;
    usb->ep0_in_kind = EP0_IN_NONE;
    usb->ep0_out_kind = EP0_OUT_NONE;
    usb->ep0_out_buf = NULL;
    usb->ep0_out_max = 0u;
    usb->ep0_tx_pending = 0u;
    usb->ep0_out_pending = 0u;
    usb->pma_next = EP0_PMA_END;
    usb->suspended = 0u;

    status = usb->port.hw_init(usb->port.ctx);
    if (status != NYAUSB_OK) {
        return status;
    }

    usb->port.enter_critical(usb->port.ctx);
    usb_wr(usb, USB_REG_CNTR, USB_CNTR_FRES);
    usb_wr(usb, USB_REG_CNTR, 0u);
    usb_wr(usb, USB_REG_ISTR, 0u);
    usb_wr(usb, USB_REG_BTABLE, 0u);
    ep0_hw_setup(usb);
    usb_wr(usb, USB_REG_DADDR, USB_DADDR_EF);
    usb_wr(usb, USB_REG_CNTR, 0u);
    usb->port.exit_critical(usb->port.ctx);

    usb->initialized = 1u;
    usb->connected = 0u;
    return NYAUSB_OK;
}

static void op_deinit(void *ctx)
{
    nyausb_stm32_usb_fs_t *usb = (nyausb_stm32_usb_fs_t *)ctx;
    uint8_t n;

    if (usb == NULL || usb->initialized == 0u) {
        return;
    }
    usb->port.enter_critical(usb->port.ctx);
    usb_wr(usb, USB_REG_CNTR, (uint16_t)(USB_CNTR_FRES | USB_CNTR_PDWN));
    for (n = 0u; n <= NYAUSB_STM32_USB_FS_MAX_EPS; n++) {
        ep_set_tx_status(usb, n, EP_TX_DIS);
        ep_set_rx_status(usb, n, EP_RX_DIS);
    }
    queue_clear(usb);
    usb->port.exit_critical(usb->port.ctx);
    usb->port.hw_deinit(usb->port.ctx);
    usb->initialized = 0u;
    usb->connected = 0u;
}

static nyausb_status_t op_info(const void *ctx, nyausb_backend_info_t *info)
{
    const nyausb_stm32_usb_fs_t *usb = (const nyausb_stm32_usb_fs_t *)ctx;

    if (info == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    info->caps = NYAUSB_BACKEND_CAP_FULL_SPEED;
    info->ep0_max_packet = usb->ep0_max_packet;
    return NYAUSB_OK;
}

static nyausb_status_t op_set_connected(void *ctx, bool connected)
{
    nyausb_stm32_usb_fs_t *usb = (nyausb_stm32_usb_fs_t *)ctx;
    const uint16_t mask =
        (uint16_t)(USB_CNTR_CTRM | USB_CNTR_RESETM | USB_CNTR_SOFM |
                   USB_CNTR_SUSPM | USB_CNTR_WKUPM);

    if (usb == NULL || usb->initialized == 0u) {
        return NYAUSB_ERR_STATE;
    }
    usb->port.enter_critical(usb->port.ctx);
    if (connected) {
        queue_clear(usb);
        usb_wr(usb, USB_REG_CNTR, USB_CNTR_FRES);
        usb_wr(usb, USB_REG_CNTR, 0u);
        usb_wr(usb, USB_REG_ISTR, 0u);
        usb_wr(usb, USB_REG_CNTR, mask);
    } else {
        usb_wr(usb, USB_REG_CNTR,
               (uint16_t)(USB_CNTR_FRES | USB_CNTR_PDWN));
    }
    usb->connected = connected ? 1u : 0u;
    if (usb->port.hw_connect != NULL) {
        usb->port.hw_connect(usb->port.ctx, connected);
    }
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static bool op_poll_event(void *ctx, nyausb_event_t *event)
{
    nyausb_stm32_usb_fs_t *usb = (nyausb_stm32_usb_fs_t *)ctx;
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
        if (usb->event_tail >= NYAUSB_STM32_USB_FS_EVENT_QUEUE_SIZE) {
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
    nyausb_stm32_usb_fs_t *usb = (nyausb_stm32_usb_fs_t *)ctx;
    uint8_t num;
    uint16_t need;
    nyausb_stm32_usb_fs_ep_slot_t *chosen = NULL;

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
        spec->max_packet > NYAUSB_STM32_USB_FS_MAX_PACKET) {
        return NYAUSB_ERR_INVALID;
    }

    need = (uint16_t)((spec->max_packet + 1u) & (uint16_t)~1u);
    usb->port.enter_critical(usb->port.ctx);
    for (num = 1u; num <= NYAUSB_STM32_USB_FS_MAX_EPS; num++) {
        nyausb_stm32_usb_fs_ep_slot_t *slot = slot_by_num(usb, num);
        if (slot->used == 0u) {
            chosen = slot;
            break;
        }
    }
    if (chosen == NULL ||
        (uint32_t)usb->pma_next + (uint32_t)need > usb->port.pma_size) {
        usb->port.exit_critical(usb->port.ctx);
        return NYAUSB_ERR_NO_MEMORY;
    }
    memset(chosen, 0, sizeof(*chosen));
    chosen->used = 1u;
    chosen->spec = *spec;
    chosen->addr = (uint8_t)(num | spec->direction);
    chosen->buf_addr = usb->pma_next;
    usb->pma_next = (uint16_t)(usb->pma_next + need);
    *addr = chosen->addr;
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static void op_ep_release(void *ctx, uint8_t addr)
{
    nyausb_stm32_usb_fs_t *usb = (nyausb_stm32_usb_fs_t *)ctx;
    nyausb_stm32_usb_fs_ep_slot_t *slot;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);

    if (usb == NULL) {
        return;
    }
    usb->port.enter_critical(usb->port.ctx);
    slot = slot_by_addr(usb, addr);
    if (slot != NULL) {
        if (slot->enabled != 0u) {
            ep_set_tx_status(usb, num, EP_TX_DIS);
            ep_set_rx_status(usb, num, EP_RX_DIS);
        }
        memset(slot, 0, sizeof(*slot));
    }
    usb->port.exit_critical(usb->port.ctx);
}

static nyausb_status_t op_ep_enable(void *ctx, uint8_t addr)
{
    nyausb_stm32_usb_fs_t *usb = (nyausb_stm32_usb_fs_t *)ctx;
    nyausb_stm32_usb_fs_ep_slot_t *slot;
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
    ep_configure(usb, num, ep_type_reg(slot->spec.type));
    ep_clear_dtog(usb, num, (uint16_t)(EP_DTOG_TX | EP_DTOG_RX));
    ep_clear_ctr(usb, num, (uint16_t)(EP_CTR_RX | EP_CTR_TX));
    if (is_in) {
        ep_set_tx_addr(usb, num, slot->buf_addr);
        ep_set_tx_count(usb, num, 0u);
        ep_set_rx_addr(usb, num, 0u);
        ep_set_tx_status(usb, num, EP_TX_NAK);
        ep_set_rx_status(usb, num, EP_RX_DIS);
    } else {
        ep_set_rx_addr(usb, num, slot->buf_addr);
        ep_set_tx_addr(usb, num, 0u);
        ep_set_tx_count(usb, num, 0u);
        ep_set_tx_status(usb, num, EP_TX_DIS);
        ep_set_rx_status(usb, num, EP_RX_NAK);
    }
    slot->stalled = 0u;
    slot->busy = 0u;
    slot->zlp_stage = 0u;
    slot->xfer_len = 0u;
    slot->actual = 0u;
    slot->out_buf = NULL;
    slot->ctr_rx = 0u;
    slot->ctr_tx = 0u;
    slot->enabled = 1u;
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static void op_ep_disable(void *ctx, uint8_t addr)
{
    nyausb_stm32_usb_fs_t *usb = (nyausb_stm32_usb_fs_t *)ctx;
    nyausb_stm32_usb_fs_ep_slot_t *slot;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);

    if (usb == NULL) {
        return;
    }
    usb->port.enter_critical(usb->port.ctx);
    slot = slot_by_addr(usb, addr);
    if (slot != NULL) {
        ep_set_tx_status(usb, num, EP_TX_DIS);
        ep_set_rx_status(usb, num, EP_RX_DIS);
        ep_clear_ctr(usb, num, (uint16_t)(EP_CTR_RX | EP_CTR_TX));
        slot->enabled = 0u;
        slot->busy = 0u;
        slot->stalled = 0u;
        slot->zlp_stage = 0u;
        slot->ctr_rx = 0u;
        slot->ctr_tx = 0u;
        slot->out_buf = NULL;
    }
    usb->port.exit_critical(usb->port.ctx);
}

static nyausb_status_t op_ep_set_stall(void *ctx, uint8_t addr, bool stall)
{
    nyausb_stm32_usb_fs_t *usb = (nyausb_stm32_usb_fs_t *)ctx;
    nyausb_stm32_usb_fs_ep_slot_t *slot;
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
    ep_clear_ctr(usb, num, (uint16_t)(EP_CTR_RX | EP_CTR_TX));
    if (stall) {
        slot->stalled = 1u;
        if (is_in) {
            ep_set_tx_status(usb, num, EP_TX_STALL);
        } else {
            ep_set_rx_status(usb, num, EP_RX_STALL);
        }
    } else {
        slot->stalled = 0u;
        if (is_in) {
            ep_clear_dtog(usb, num, EP_DTOG_TX);
            ep_set_tx_status(usb, num, EP_TX_NAK);
        } else {
            ep_clear_dtog(usb, num, EP_DTOG_RX);
            ep_set_rx_status(usb, num, EP_RX_NAK);
        }
    }
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep_start_xfer(void *ctx, uint8_t addr, void *buf,
                                        uint16_t len, uint32_t flags)
{
    nyausb_stm32_usb_fs_t *usb = (nyausb_stm32_usb_fs_t *)ctx;
    nyausb_stm32_usb_fs_ep_slot_t *slot;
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
        if (len > slot->spec.max_packet) {
            usb->port.exit_critical(usb->port.ctx);
            return NYAUSB_ERR_UNSUPPORTED;
        }
        pma_write_data(usb, slot->buf_addr, (const uint8_t *)buf, len);
        ep_set_tx_count(usb, num, len);
        slot->xfer_len = len;
        slot->actual = len;
        slot->zlp_stage =
            ((flags & NYAUSB_XFER_ZLP) != 0u && len > 0u) ? 1u : 0u;
        slot->ctr_tx = 0u;
        slot->busy = 1u;
        ep_set_tx_status(usb, num, EP_TX_VALID);
    } else {
        slot->out_buf = (uint8_t *)buf;
        slot->xfer_len = len;
        slot->actual = 0u;
        slot->zlp_stage = 0u;
        slot->ctr_rx = 0u;
        slot->busy = 1u;
        ep_set_rx_count(usb, num, slot->spec.max_packet);
        ep_set_rx_status(usb, num, EP_RX_VALID);
    }
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep0_send_packet(void *ctx, const void *data,
                                          uint8_t len)
{
    nyausb_stm32_usb_fs_t *usb = (nyausb_stm32_usb_fs_t *)ctx;

    if (usb == NULL || len > NYAUSB_STM32_USB_FS_MAX_PACKET ||
        (len > 0u && data == NULL)) {
        return NYAUSB_ERR_INVALID;
    }
    usb->port.enter_critical(usb->port.ctx);
    if (len > 0u) {
        pma_write_data(usb, EP0_TX_ADDR, (const uint8_t *)data, len);
    }
    ep_set_tx_count(usb, 0u, len);
    usb->ep0_in_kind = EP0_IN_DATA;
    usb->ep0_tx_pending = 0u;
    ep_set_tx_status(usb, 0u, EP_TX_VALID);
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep0_status_in(void *ctx)
{
    nyausb_stm32_usb_fs_t *usb = (nyausb_stm32_usb_fs_t *)ctx;

    if (usb == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    usb->port.enter_critical(usb->port.ctx);
    ep_set_tx_count(usb, 0u, 0u);
    usb->ep0_in_kind = EP0_IN_STATUS;
    usb->ep0_tx_pending = 0u;
    ep_set_tx_status(usb, 0u, EP_TX_VALID);
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep0_recv_packet(void *ctx, void *buf,
                                          uint8_t max_len)
{
    nyausb_stm32_usb_fs_t *usb = (nyausb_stm32_usb_fs_t *)ctx;

    if (usb == NULL || buf == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (max_len > NYAUSB_STM32_USB_FS_MAX_PACKET) {
        max_len = (uint8_t)NYAUSB_STM32_USB_FS_MAX_PACKET;
    }
    usb->port.enter_critical(usb->port.ctx);
    usb->ep0_out_buf = (uint8_t *)buf;
    usb->ep0_out_max = max_len;
    usb->ep0_out_kind = EP0_OUT_DATA;
    usb->ep0_out_pending = 0u;
    ep_set_rx_count(usb, 0u, NYAUSB_STM32_USB_FS_MAX_PACKET);
    ep_set_rx_status(usb, 0u, EP_RX_VALID);
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep0_status_out(void *ctx)
{
    nyausb_stm32_usb_fs_t *usb = (nyausb_stm32_usb_fs_t *)ctx;

    if (usb == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    usb->port.enter_critical(usb->port.ctx);
    usb->ep0_out_buf = NULL;
    usb->ep0_out_max = 0u;
    usb->ep0_out_kind = EP0_OUT_STATUS;
    usb->ep0_out_pending = 0u;
    ep_set_rx_count(usb, 0u, NYAUSB_STM32_USB_FS_MAX_PACKET);
    ep_set_rx_status(usb, 0u, EP_RX_VALID);
    usb->port.exit_critical(usb->port.ctx);
    return NYAUSB_OK;
}

static void op_ep0_stall(void *ctx)
{
    nyausb_stm32_usb_fs_t *usb = (nyausb_stm32_usb_fs_t *)ctx;

    if (usb == NULL) {
        return;
    }
    usb->port.enter_critical(usb->port.ctx);
    usb->ep0_in_kind = EP0_IN_NONE;
    usb->ep0_out_kind = EP0_OUT_NONE;
    usb->ep0_tx_pending = 0u;
    usb->ep0_out_pending = 0u;
    ep_set_tx_status(usb, 0u, EP_TX_STALL);
    ep_set_rx_status(usb, 0u, EP_RX_STALL);
    usb->port.exit_critical(usb->port.ctx);
}

static void op_set_address(void *ctx, uint8_t addr)
{
    nyausb_stm32_usb_fs_t *usb = (nyausb_stm32_usb_fs_t *)ctx;

    if (usb == NULL) {
        return;
    }
    usb->port.enter_critical(usb->port.ctx);
    usb_wr(usb, USB_REG_DADDR,
           (uint16_t)((addr & 0x7Fu) | USB_DADDR_EF));
    usb->port.exit_critical(usb->port.ctx);
}

static const nyausb_backend_ops_t g_stm32_usb_fs_ops = {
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

nyausb_backend_t nyausb_stm32_usb_fs_backend(nyausb_stm32_usb_fs_t *usb)
{
    nyausb_backend_t backend;

    backend.ops = &g_stm32_usb_fs_ops;
    backend.ctx = usb;
    return backend;
}

/* ------------------------------------------------------------------------- */
/* Interrupt handler                                                         */
/* ------------------------------------------------------------------------- */

void nyausb_stm32_usb_fs_isr(nyausb_stm32_usb_fs_t *usb)
{
    uint16_t istr;
    uint16_t guard;

    if (usb == NULL || usb->initialized == 0u) {
        return;
    }
    istr = usb_rd(usb, USB_REG_ISTR);

    if ((istr & USB_ISTR_RESET) != 0u) {
        nyausb_event_t ev;
        usb_wr(usb, USB_REG_ISTR, (uint16_t)~USB_ISTR_RESET);
        queue_clear(usb);
        bus_reset_hw(usb);
        memset(&ev, 0, sizeof(ev));
        ev.type = NYAUSB_EVENT_RESET;
        queue_push(usb, &ev);
    }

    if ((istr & USB_ISTR_SOF) != 0u) {
        nyausb_event_t ev;
        usb_wr(usb, USB_REG_ISTR, (uint16_t)~USB_ISTR_SOF);
        memset(&ev, 0, sizeof(ev));
        ev.type = NYAUSB_EVENT_SOF;
        ev.u.sof.frame = (uint16_t)(usb_rd(usb, USB_REG_FNR) & 0x07FFu);
        queue_push(usb, &ev);
    }

    if ((istr & USB_ISTR_SUSP) != 0u) {
        nyausb_event_t ev;
        uint16_t cntr = usb_rd(usb, USB_REG_CNTR);
        usb_wr(usb, USB_REG_CNTR, (uint16_t)(cntr | USB_CNTR_FSUSP));
        usb_wr(usb, USB_REG_ISTR, (uint16_t)~USB_ISTR_SUSP);
        if (usb->suspended == 0u) {
            usb->suspended = 1u;
            memset(&ev, 0, sizeof(ev));
            ev.type = NYAUSB_EVENT_SUSPEND;
            queue_push(usb, &ev);
        }
    }

    if ((istr & USB_ISTR_WKUP) != 0u) {
        nyausb_event_t ev;
        uint16_t cntr = usb_rd(usb, USB_REG_CNTR);
        usb_wr(usb, USB_REG_CNTR,
               (uint16_t)(cntr & (uint16_t)~USB_CNTR_FSUSP));
        usb_wr(usb, USB_REG_ISTR, (uint16_t)~USB_ISTR_WKUP);
        if (usb->suspended != 0u) {
            usb->suspended = 0u;
            memset(&ev, 0, sizeof(ev));
            ev.type = NYAUSB_EVENT_RESUME;
            queue_push(usb, &ev);
        }
    }

    if ((istr & (USB_ISTR_ERR | USB_ISTR_DOVR | USB_ISTR_ESOF)) != 0u) {
        usb_wr(usb, USB_REG_ISTR,
               (uint16_t)~(istr & (USB_ISTR_ERR | USB_ISTR_DOVR |
                                   USB_ISTR_ESOF)));
    }

    guard = 64u;
    while ((usb_rd(usb, USB_REG_ISTR) & USB_ISTR_CTR) != 0u &&
           guard-- != 0u) {
        uint16_t cur_istr = usb_rd(usb, USB_REG_ISTR);
        uint8_t epnum = (uint8_t)(cur_istr & USB_ISTR_EP_ID);
        uint16_t epr = ep_read(usb, epnum);

        if (epnum == 0u) {
            if ((epr & EP_CTR_RX) != 0u) {
                if ((epr & EP_SETUP) != 0u) {
                    nyausb_event_t ev;
                    uint8_t raw[8];
                    uint8_t i;

                    ep_clear_ctr(usb, 0u, EP_CTR_RX);
                    ep_set_tx_status(usb, 0u, EP_TX_NAK);
                    ep_set_rx_status(usb, 0u, EP_RX_NAK);
                    ep_set_rx_count(usb, 0u,
                                    (uint16_t)NYAUSB_STM32_USB_FS_MAX_PACKET);
                    pma_read_data(usb, EP0_RX_ADDR, raw, 8u);
                    usb->ep0_in_kind = EP0_IN_NONE;
                    usb->ep0_out_kind = EP0_OUT_NONE;
                    usb->ep0_tx_pending = 0u;
                    usb->ep0_out_pending = 0u;
                    memset(&ev, 0, sizeof(ev));
                    ev.type = NYAUSB_EVENT_SETUP;
                    for (i = 0u; i < 8u; i++) {
                        ev.u.setup.setup[i] = raw[i];
                    }
                    queue_push(usb, &ev);
                } else {
                    ep_clear_ctr(usb, 0u, EP_CTR_RX);
                    ep_set_rx_status(usb, 0u, EP_RX_NAK);
                    usb->ep0_out_pending = 1u;
                }
            }
            if ((epr & EP_CTR_TX) != 0u) {
                ep_clear_ctr(usb, 0u, EP_CTR_TX);
                ep_set_tx_status(usb, 0u, EP_TX_NAK);
                usb->ep0_tx_pending = 1u;
            }
        } else {
            nyausb_stm32_usb_fs_ep_slot_t *slot = slot_by_num(usb, epnum);
            if ((epr & EP_CTR_RX) != 0u) {
                ep_clear_ctr(usb, epnum, EP_CTR_RX);
                ep_set_rx_status(usb, epnum, EP_RX_NAK);
                if (slot != NULL) {
                    slot->ctr_rx = 1u;
                }
            }
            if ((epr & EP_CTR_TX) != 0u) {
                ep_clear_ctr(usb, epnum, EP_CTR_TX);
                ep_set_tx_status(usb, epnum, EP_TX_NAK);
                if (slot != NULL) {
                    slot->ctr_tx = 1u;
                }
            }
        }
    }
    if ((usb_rd(usb, USB_REG_ISTR) & USB_ISTR_CTR) != 0u) {
        usb_wr(usb, USB_REG_ISTR, (uint16_t)~USB_ISTR_CTR);
    }
}
