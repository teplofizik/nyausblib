/*
 * nyausb - AVR8 USB device-controller backend (single-bank, polling FIFO).
 *
 * Register usage follows the ATmega32U4/AT90USB USB controller:
 *   EP0  : control, 64-byte single bank.
 *   EP1..: bulk/interrupt, one direction per endpoint number, single bank.
 *   UEINTX flags are cleared by writing zero bits.
 *
 * FIFO transfers are pumped from op_poll_event() in task context; the USB
 * ISRs only collect SETUP/general events for the pull-based event queue.
 */
#include <stddef.h>
#include <string.h>

#include <avr/io.h>

#include "nyausb_avr_usb.h"

#define AVR_EP0_SIZE 64u
#define AVR_EP0_SIZE_CODE 3u /* EPSIZE code: 3 -> 64 bytes */

#define AVR_EP0_IN_NONE 0u
#define AVR_EP0_IN_DATA 1u
#define AVR_EP0_IN_STATUS 2u

#define AVR_EP0_OUT_NONE 0u
#define AVR_EP0_OUT_DATA 1u
#define AVR_EP0_OUT_STATUS 2u

/* ------------------------------------------------------------------------- */
/* Small helpers                                                             */
/* ------------------------------------------------------------------------- */

static nyausb_avr_usb_ep_slot_t *slot_by_num(nyausb_avr_usb_t *avr, uint8_t num)
{
    if (num == 0u || num > NYAUSB_AVR_USB_MAX_EPS) {
        return NULL;
    }
    return &avr->eps[num - 1u];
}

static nyausb_avr_usb_ep_slot_t *slot_by_addr(nyausb_avr_usb_t *avr,
                                               uint8_t addr)
{
    nyausb_avr_usb_ep_slot_t *slot;

    slot = slot_by_num(avr, NYAUSB_EP_ADDR_NUM(addr));
    if (slot == NULL || slot->used == 0u || slot->addr != addr) {
        return NULL;
    }
    return slot;
}

static uint8_t ep_size_code(uint16_t max_packet)
{
    if (max_packet <= 8u) {
        return 0u;
    }
    if (max_packet <= 16u) {
        return 1u;
    }
    if (max_packet <= 32u) {
        return 2u;
    }
    if (max_packet <= 64u) {
        return 3u;
    }
    return 0xFFu;
}

static void queue_push(nyausb_avr_usb_t *avr, const nyausb_event_t *event)
{
    uint8_t next;

    if (avr->event_count >= NYAUSB_AVR_USB_EVENT_QUEUE_SIZE) {
        avr->event_overflow++;
        return;
    }
    avr->events[avr->event_head] = *event;
    next = (uint8_t)(avr->event_head + 1u);
    if (next >= NYAUSB_AVR_USB_EVENT_QUEUE_SIZE) {
        next = 0u;
    }
    avr->event_head = next;
    avr->event_count++;
}

static void queue_clear(nyausb_avr_usb_t *avr)
{
    avr->event_head = 0u;
    avr->event_tail = 0u;
    avr->event_count = 0u;
}

/* ------------------------------------------------------------------------- */
/* Endpoint hardware                                                         */
/* ------------------------------------------------------------------------- */

static void ep_hw_disable(uint8_t num)
{
    UENUM = num;
    UEIENX = 0u;
    UECONX &= (uint8_t)~(1u << EPEN);
    UECFG1X = 0u;
}

static bool ep_hw_config(const nyausb_avr_usb_ep_slot_t *slot, uint8_t num)
{
    uint8_t code = ep_size_code(slot->spec.max_packet);
    uint8_t cfg0;
    uint8_t cfg1;

    if (code == 0xFFu) {
        return false;
    }
    cfg0 = (uint8_t)((slot->spec.type << 6) |
                     (NYAUSB_EP_ADDR_IS_IN(slot->addr) ? 0x01u : 0x00u));
    cfg1 = (uint8_t)((1u << ALLOC) | (code << 4));

    UENUM = num;
    UECONX &= (uint8_t)~(1u << EPEN);
    UECFG1X = 0u;
    UECONX = (uint8_t)(1u << EPEN);
    UECFG0X = cfg0;
    UECFG1X = cfg1;
    if ((UESTA0X & (1u << CFGOK)) == 0u) {
        return false;
    }
    UERST = (uint8_t)(1u << num);
    UERST = 0u;
    UEIENX = 0u;
    return true;
}

/*
 * Reconfigure allocated endpoints from first..MAX in ascending order.
 * AVR USB endpoint memory is allocated in endpoint-number order; LUFA uses
 * the same sequence when an endpoint is added or removed.
 */
static nyausb_status_t reconfigure_from(nyausb_avr_usb_t *avr, uint8_t first)
{
    uint8_t num;

    for (num = first; num <= NYAUSB_AVR_USB_MAX_EPS; num++) {
        nyausb_avr_usb_ep_slot_t *slot = slot_by_num(avr, num);
        if (slot == NULL || slot->used == 0u || slot->enabled == 0u) {
            continue;
        }
        if (!ep_hw_config(slot, num)) {
            return NYAUSB_ERR_IO;
        }
    }
    return NYAUSB_OK;
}

static void ep0_hw_config(void)
{
    UENUM = 0u;
    UECONX &= (uint8_t)~(1u << EPEN);
    UECFG1X = 0u;
    UECONX = (uint8_t)(1u << EPEN);
    UECFG0X = 0u; /* control, OUT/IN handled by hardware */
    UECFG1X = (uint8_t)((1u << ALLOC) | (AVR_EP0_SIZE_CODE << 4));
    UERST = 0x01u;
    UERST = 0u;
    UEIENX = (uint8_t)(1u << RXSTPE);
}

static void bus_reset_hw(nyausb_avr_usb_t *avr)
{
    uint8_t num;

    for (num = 0u; num <= NYAUSB_AVR_USB_MAX_EPS; num++) {
        ep_hw_disable(num);
    }
    for (num = 0u; num < NYAUSB_AVR_USB_MAX_EPS; num++) {
        nyausb_avr_usb_ep_slot_t *slot = &avr->eps[num];
        slot->enabled = 0u;
        slot->stalled = 0u;
        slot->busy = 0u;
        slot->zlp_stage = 0u;
        slot->xfer_len = 0u;
        slot->actual = 0u;
        slot->out_buf = NULL;
    }
    avr->ep0_in_kind = AVR_EP0_IN_NONE;
    avr->ep0_out_kind = AVR_EP0_OUT_NONE;
    avr->ep0_out_buf = NULL;
    avr->ep0_out_max = 0u;
    avr->suspended = 0u;
    UDADDR = 0u;
    ep0_hw_config();
}

/* ------------------------------------------------------------------------- */
/* Task-context FIFO pump                                                    */
/* ------------------------------------------------------------------------- */

static void pump_ep0(nyausb_avr_usb_t *avr)
{
    nyausb_event_t ev;

    if (avr->ep0_in_kind != AVR_EP0_IN_NONE) {
        UENUM = 0u;
        if ((UEINTX & (1u << TXINI)) != 0u) {
            uint8_t kind = avr->ep0_in_kind;
            avr->ep0_in_kind = AVR_EP0_IN_NONE;
            memset(&ev, 0, sizeof(ev));
            ev.type = (kind == AVR_EP0_IN_DATA)
                          ? NYAUSB_EVENT_EP0_TX_DONE
                          : NYAUSB_EVENT_EP0_STATUS_DONE;
            queue_push(avr, &ev);
        }
    }

    if (avr->ep0_out_kind != AVR_EP0_OUT_NONE) {
        UENUM = 0u;
        if ((UEINTX & (1u << RXOUTI)) != 0u) {
            uint8_t kind = avr->ep0_out_kind;
            uint8_t bcnt = UEBCLX;
            uint8_t copy;
            uint8_t i;

            if (kind == AVR_EP0_OUT_DATA) {
                uint8_t max = avr->ep0_out_max;
                copy = (bcnt < max) ? bcnt : max;
                for (i = 0u; i < copy; i++) {
                    avr->ep0_out_buf[i] = UEDATX;
                }
                for (i = copy; i < bcnt; i++) {
                    (void)UEDATX;
                }
                UEINTX &= (uint8_t)~((1u << RXOUTI) | (1u << FIFOCON));
                avr->ep0_out_kind = AVR_EP0_OUT_NONE;
                avr->ep0_out_buf = NULL;
                memset(&ev, 0, sizeof(ev));
                ev.type = NYAUSB_EVENT_EP0_RX_DONE;
                ev.u.ep0_rx.len = copy;
                queue_push(avr, &ev);
            } else {
                for (i = 0u; i < bcnt; i++) {
                    (void)UEDATX;
                }
                UEINTX &= (uint8_t)~((1u << RXOUTI) | (1u << FIFOCON));
                avr->ep0_out_kind = AVR_EP0_OUT_NONE;
                memset(&ev, 0, sizeof(ev));
                ev.type = NYAUSB_EVENT_EP0_STATUS_DONE;
                queue_push(avr, &ev);
            }
        }
    }
}

static void pump_endpoints(nyausb_avr_usb_t *avr)
{
    uint8_t num;

    for (num = 1u; num <= NYAUSB_AVR_USB_MAX_EPS; num++) {
        nyausb_avr_usb_ep_slot_t *slot = slot_by_num(avr, num);
        nyausb_event_t ev;

        if (slot->used == 0u || slot->enabled == 0u ||
            slot->busy == 0u || slot->stalled != 0u) {
            continue;
        }
        UENUM = num;

        if (NYAUSB_EP_ADDR_IS_IN(slot->addr)) {
            if ((UEINTX & (1u << TXINI)) == 0u) {
                continue;
            }
            if (slot->zlp_stage != 0u) {
                slot->zlp_stage = 0u;
                UEINTX &= (uint8_t)~((1u << TXINI) | (1u << FIFOCON));
                continue;
            }
            slot->busy = 0u;
            memset(&ev, 0, sizeof(ev));
            ev.type = NYAUSB_EVENT_EP_COMPLETE;
            ev.u.ep_complete.addr = slot->addr;
            ev.u.ep_complete.status = NYAUSB_XFER_OK;
            ev.u.ep_complete.transferred = slot->xfer_len;
            queue_push(avr, &ev);
        } else {
            if ((UEINTX & (1u << RXOUTI)) == 0u) {
                continue;
            }
            {
                uint8_t bcnt = UEBCLX;
                uint8_t mps = (uint8_t)slot->spec.max_packet;
                uint16_t remaining =
                    (slot->actual < slot->xfer_len)
                        ? (uint16_t)(slot->xfer_len - slot->actual)
                        : 0u;
                uint16_t copy = (bcnt < remaining) ? bcnt : remaining;
                uint16_t i;

                for (i = 0u; i < copy; i++) {
                    slot->out_buf[slot->actual + i] = UEDATX;
                }
                for (i = copy; i < bcnt; i++) {
                    (void)UEDATX;
                }
                slot->actual = (uint16_t)(slot->actual + copy);
                if (bcnt < mps || slot->actual >= slot->xfer_len) {
                    uint16_t actual = slot->actual;
                    slot->busy = 0u;
                    /*
                     * Keep RXOUTI/FIFOCON set: the AVR controller otherwise
                     * accepts the next OUT packet into the empty bank even
                     * though the function has not armed another transfer.
                     * The bank is released by op_ep_start_xfer() on the next
                     * NYAUSB_EP_READ (or by reset/disable), giving proper
                     * NAK backpressure meanwhile.
                     */
                    memset(&ev, 0, sizeof(ev));
                    ev.type = NYAUSB_EVENT_EP_COMPLETE;
                    ev.u.ep_complete.addr = slot->addr;
                    ev.u.ep_complete.status = NYAUSB_XFER_OK;
                    ev.u.ep_complete.transferred = actual;
                    queue_push(avr, &ev);
                } else {
                    UEINTX &= (uint8_t)~((1u << RXOUTI) | (1u << FIFOCON));
                }
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Backend operations                                                        */
/* ------------------------------------------------------------------------- */

static nyausb_status_t op_init(void *ctx)
{
    nyausb_avr_usb_t *avr = (nyausb_avr_usb_t *)ctx;
    nyausb_status_t status;

    if (avr == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (avr->initialized != 0u) {
        return NYAUSB_OK;
    }
    if (avr->port.hw_init == NULL || avr->port.hw_deinit == NULL ||
        avr->port.hw_connect == NULL || avr->port.enter_critical == NULL ||
        avr->port.exit_critical == NULL) {
        return NYAUSB_ERR_INVALID;
    }

    memset(avr->eps, 0, sizeof(avr->eps));
    queue_clear(avr);
    avr->event_overflow = 0u;
    avr->ep0_max_packet = (uint8_t)AVR_EP0_SIZE;
    avr->ep0_in_kind = AVR_EP0_IN_NONE;
    avr->ep0_out_kind = AVR_EP0_OUT_NONE;
    avr->ep0_out_buf = NULL;
    avr->ep0_out_max = 0u;
    avr->suspended = 0u;

    status = avr->port.hw_init(avr->port.ctx);
    if (status != NYAUSB_OK) {
        return status;
    }

    avr->port.enter_critical(avr->port.ctx);
    UDIEN = 0u;
    {
        uint8_t num;
        for (num = 0u; num <= NYAUSB_AVR_USB_MAX_EPS; num++) {
            ep_hw_disable(num);
        }
    }
    ep0_hw_config();
    UDINT = 0u;
    UDIEN = (uint8_t)((1u << EORSTE) | (1u << SOFE) |
                      (1u << SUSPE) | (1u << WAKEUPE));
    avr->port.hw_connect(avr->port.ctx, false);
    avr->port.exit_critical(avr->port.ctx);

    avr->initialized = 1u;
    avr->connected = 0u;
    return NYAUSB_OK;
}

static void op_deinit(void *ctx)
{
    nyausb_avr_usb_t *avr = (nyausb_avr_usb_t *)ctx;
    uint8_t num;

    if (avr == NULL || avr->initialized == 0u) {
        return;
    }
    avr->port.enter_critical(avr->port.ctx);
    UDIEN = 0u;
    avr->port.hw_connect(avr->port.ctx, false);
    for (num = 0u; num <= NYAUSB_AVR_USB_MAX_EPS; num++) {
        ep_hw_disable(num);
    }
    queue_clear(avr);
    avr->port.exit_critical(avr->port.ctx);
    avr->port.hw_deinit(avr->port.ctx);
    avr->initialized = 0u;
    avr->connected = 0u;
}

static nyausb_status_t op_info(const void *ctx, nyausb_backend_info_t *info)
{
    const nyausb_avr_usb_t *avr = (const nyausb_avr_usb_t *)ctx;

    if (info == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    info->caps = NYAUSB_BACKEND_CAP_FULL_SPEED;
    info->ep0_max_packet = avr->ep0_max_packet;
    return NYAUSB_OK;
}

static nyausb_status_t op_set_connected(void *ctx, bool connected)
{
    nyausb_avr_usb_t *avr = (nyausb_avr_usb_t *)ctx;

    if (avr == NULL || avr->initialized == 0u) {
        return NYAUSB_ERR_STATE;
    }
    avr->port.enter_critical(avr->port.ctx);
    if (connected) {
        queue_clear(avr);
        avr->ep0_in_kind = AVR_EP0_IN_NONE;
        avr->ep0_out_kind = AVR_EP0_OUT_NONE;
        avr->suspended = 0u;
    }
    avr->port.hw_connect(avr->port.ctx, connected);
    avr->connected = connected ? 1u : 0u;
    avr->port.exit_critical(avr->port.ctx);
    return NYAUSB_OK;
}

static bool op_poll_event(void *ctx, nyausb_event_t *event)
{
    nyausb_avr_usb_t *avr = (nyausb_avr_usb_t *)ctx;
    bool have = false;

    if (avr == NULL || avr->initialized == 0u) {
        return false;
    }
    avr->port.enter_critical(avr->port.ctx);
    pump_ep0(avr);
    pump_endpoints(avr);
    if (avr->event_count > 0u) {
        *event = avr->events[avr->event_tail];
        avr->event_tail++;
        if (avr->event_tail >= NYAUSB_AVR_USB_EVENT_QUEUE_SIZE) {
            avr->event_tail = 0u;
        }
        avr->event_count--;
        have = true;
    }
    avr->port.exit_critical(avr->port.ctx);
    return have;
}

static nyausb_status_t op_ep_reserve(void *ctx, const nyausb_ep_spec_t *spec,
                                     uint8_t *addr)
{
    nyausb_avr_usb_t *avr = (nyausb_avr_usb_t *)ctx;
    uint8_t num;

    if (avr == NULL || spec == NULL || addr == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (spec->direction != NYAUSB_EP_DIR_IN &&
        spec->direction != NYAUSB_EP_DIR_OUT) {
        return NYAUSB_ERR_INVALID;
    }
    if (spec->type != NYAUSB_EP_TYPE_BULK &&
        spec->type != NYAUSB_EP_TYPE_INTERRUPT) {
        return (spec->type == NYAUSB_EP_TYPE_ISO) ? NYAUSB_ERR_UNSUPPORTED
                                                  : NYAUSB_ERR_INVALID;
    }
    if (spec->max_packet == 0u || spec->max_packet > 64u) {
        return NYAUSB_ERR_INVALID;
    }

    avr->port.enter_critical(avr->port.ctx);
    for (num = 1u; num <= NYAUSB_AVR_USB_MAX_EPS; num++) {
        nyausb_avr_usb_ep_slot_t *slot = slot_by_num(avr, num);
        if (slot->used == 0u) {
            memset(slot, 0, sizeof(*slot));
            slot->used = 1u;
            slot->spec = *spec;
            slot->addr = (uint8_t)(num | spec->direction);
            *addr = slot->addr;
            avr->port.exit_critical(avr->port.ctx);
            return NYAUSB_OK;
        }
    }
    avr->port.exit_critical(avr->port.ctx);
    return NYAUSB_ERR_NO_MEMORY;
}

static void op_ep_release(void *ctx, uint8_t addr)
{
    nyausb_avr_usb_t *avr = (nyausb_avr_usb_t *)ctx;
    nyausb_avr_usb_ep_slot_t *slot;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);

    if (avr == NULL) {
        return;
    }
    avr->port.enter_critical(avr->port.ctx);
    slot = slot_by_addr(avr, addr);
    if (slot != NULL) {
        if (slot->enabled != 0u) {
            ep_hw_disable(num);
            slot->enabled = 0u;
            (void)reconfigure_from(avr, (uint8_t)(num + 1u));
        }
        memset(slot, 0, sizeof(*slot));
    }
    avr->port.exit_critical(avr->port.ctx);
}

static nyausb_status_t op_ep_enable(void *ctx, uint8_t addr)
{
    nyausb_avr_usb_t *avr = (nyausb_avr_usb_t *)ctx;
    nyausb_avr_usb_ep_slot_t *slot;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);
    nyausb_status_t status;

    if (avr == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    avr->port.enter_critical(avr->port.ctx);
    slot = slot_by_addr(avr, addr);
    if (slot == NULL) {
        avr->port.exit_critical(avr->port.ctx);
        return NYAUSB_ERR_NOT_FOUND;
    }
    slot->enabled = 1u;
    slot->stalled = 0u;
    slot->busy = 0u;
    slot->zlp_stage = 0u;
    slot->xfer_len = 0u;
    slot->actual = 0u;
    slot->out_buf = NULL;
    status = reconfigure_from(avr, num);
    if (status != NYAUSB_OK) {
        slot->enabled = 0u;
    }
    avr->port.exit_critical(avr->port.ctx);
    return status;
}

static void op_ep_disable(void *ctx, uint8_t addr)
{
    nyausb_avr_usb_t *avr = (nyausb_avr_usb_t *)ctx;
    nyausb_avr_usb_ep_slot_t *slot;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);

    if (avr == NULL) {
        return;
    }
    avr->port.enter_critical(avr->port.ctx);
    slot = slot_by_addr(avr, addr);
    if (slot != NULL) {
        if (slot->enabled != 0u) {
            ep_hw_disable(num);
            slot->enabled = 0u;
            (void)reconfigure_from(avr, (uint8_t)(num + 1u));
        }
        slot->busy = 0u;
        slot->zlp_stage = 0u;
        slot->stalled = 0u;
        slot->out_buf = NULL;
    }
    avr->port.exit_critical(avr->port.ctx);
}

static nyausb_status_t op_ep_set_stall(void *ctx, uint8_t addr, bool stall)
{
    nyausb_avr_usb_t *avr = (nyausb_avr_usb_t *)ctx;
    nyausb_avr_usb_ep_slot_t *slot;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);

    if (avr == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    avr->port.enter_critical(avr->port.ctx);
    slot = slot_by_addr(avr, addr);
    if (slot == NULL || slot->enabled == 0u) {
        avr->port.exit_critical(avr->port.ctx);
        return NYAUSB_ERR_NOT_FOUND;
    }
    UENUM = num;
    if (stall) {
        UECONX |= (uint8_t)(1u << STALLRQ);
        slot->busy = 0u;
        slot->zlp_stage = 0u;
        slot->stalled = 1u;
    } else {
        UECONX |= (uint8_t)(1u << STALLRQC);
        UECONX |= (uint8_t)(1u << RSTDT);
        UERST = (uint8_t)(1u << num);
        UERST = 0u;
        slot->stalled = 0u;
        slot->busy = 0u;
    }
    avr->port.exit_critical(avr->port.ctx);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep_start_xfer(void *ctx, uint8_t addr, void *buf,
                                        uint16_t len, uint32_t flags)
{
    nyausb_avr_usb_t *avr = (nyausb_avr_usb_t *)ctx;
    nyausb_avr_usb_ep_slot_t *slot;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);
    bool is_in = NYAUSB_EP_ADDR_IS_IN(addr);

    if (avr == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    avr->port.enter_critical(avr->port.ctx);
    slot = slot_by_addr(avr, addr);
    if (slot == NULL || slot->enabled == 0u) {
        avr->port.exit_critical(avr->port.ctx);
        return NYAUSB_ERR_STATE;
    }
    if (slot->busy != 0u) {
        avr->port.exit_critical(avr->port.ctx);
        return NYAUSB_ERR_BUSY;
    }
    if (slot->stalled != 0u) {
        avr->port.exit_critical(avr->port.ctx);
        return NYAUSB_ERR_STATE;
    }
    if (len > 0u && buf == NULL) {
        avr->port.exit_critical(avr->port.ctx);
        return NYAUSB_ERR_INVALID;
    }

    if (is_in) {
        const uint8_t *src = (const uint8_t *)buf;
        uint16_t i;

        if (len > slot->spec.max_packet) {
            avr->port.exit_critical(avr->port.ctx);
            return NYAUSB_ERR_UNSUPPORTED;
        }
        UENUM = num;
        for (i = 0u; i < len; i++) {
            UEDATX = src[i];
        }
        slot->xfer_len = len;
        slot->actual = len;
        slot->zlp_stage =
            ((flags & NYAUSB_XFER_ZLP) != 0u && len > 0u) ? 1u : 0u;
        slot->busy = 1u;
        UEINTX &= (uint8_t)~((1u << TXINI) | (1u << FIFOCON));
    } else {
        /* Release the bank held from the previous completed OUT packet. */
        UENUM = num;
        UEINTX &= (uint8_t)~((1u << RXOUTI) | (1u << FIFOCON));
        slot->out_buf = (uint8_t *)buf;
        slot->xfer_len = len;
        slot->actual = 0u;
        slot->zlp_stage = 0u;
        slot->busy = 1u;
    }
    avr->port.exit_critical(avr->port.ctx);
    return NYAUSB_OK;
}

static nyausb_status_t ep0_wait_txini(void)
{
    uint16_t guard = 1000u;

    while ((UEINTX & (1u << TXINI)) == 0u) {
        if (--guard == 0u) {
            return NYAUSB_ERR_IO;
        }
    }
    return NYAUSB_OK;
}

static nyausb_status_t op_ep0_send_packet(void *ctx, const void *data,
                                          uint8_t len)
{
    nyausb_avr_usb_t *avr = (nyausb_avr_usb_t *)ctx;
    const uint8_t *src = (const uint8_t *)data;
    nyausb_status_t status;
    uint8_t i;

    if (avr == NULL || len > AVR_EP0_SIZE || (len > 0u && data == NULL)) {
        return NYAUSB_ERR_INVALID;
    }
    avr->port.enter_critical(avr->port.ctx);
    UENUM = 0u;
    status = ep0_wait_txini();
    if (status != NYAUSB_OK) {
        avr->port.exit_critical(avr->port.ctx);
        return status;
    }
    for (i = 0u; i < len; i++) {
        UEDATX = src[i];
    }
    avr->ep0_in_kind = AVR_EP0_IN_DATA;
    UEINTX &= (uint8_t)~((1u << TXINI) | (1u << FIFOCON));
    avr->port.exit_critical(avr->port.ctx);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep0_status_in(void *ctx)
{
    nyausb_avr_usb_t *avr = (nyausb_avr_usb_t *)ctx;
    nyausb_status_t status;

    if (avr == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    avr->port.enter_critical(avr->port.ctx);
    UENUM = 0u;
    status = ep0_wait_txini();
    if (status != NYAUSB_OK) {
        avr->port.exit_critical(avr->port.ctx);
        return status;
    }
    avr->ep0_in_kind = AVR_EP0_IN_STATUS;
    UEINTX &= (uint8_t)~((1u << TXINI) | (1u << FIFOCON));
    avr->port.exit_critical(avr->port.ctx);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep0_recv_packet(void *ctx, void *buf,
                                          uint8_t max_len)
{
    nyausb_avr_usb_t *avr = (nyausb_avr_usb_t *)ctx;

    if (avr == NULL || buf == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (max_len > AVR_EP0_SIZE) {
        max_len = AVR_EP0_SIZE;
    }
    avr->port.enter_critical(avr->port.ctx);
    avr->ep0_out_buf = (uint8_t *)buf;
    avr->ep0_out_max = max_len;
    avr->ep0_out_kind = AVR_EP0_OUT_DATA;
    avr->port.exit_critical(avr->port.ctx);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep0_status_out(void *ctx)
{
    nyausb_avr_usb_t *avr = (nyausb_avr_usb_t *)ctx;

    if (avr == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    avr->port.enter_critical(avr->port.ctx);
    avr->ep0_out_buf = NULL;
    avr->ep0_out_max = 0u;
    avr->ep0_out_kind = AVR_EP0_OUT_STATUS;
    avr->port.exit_critical(avr->port.ctx);
    return NYAUSB_OK;
}

static void op_ep0_stall(void *ctx)
{
    nyausb_avr_usb_t *avr = (nyausb_avr_usb_t *)ctx;

    if (avr == NULL) {
        return;
    }
    avr->port.enter_critical(avr->port.ctx);
    UENUM = 0u;
    UECONX |= (uint8_t)(1u << STALLRQ);
    avr->ep0_in_kind = AVR_EP0_IN_NONE;
    avr->ep0_out_kind = AVR_EP0_OUT_NONE;
    avr->port.exit_critical(avr->port.ctx);
}

static void op_set_address_prepare(void *ctx, uint8_t addr)
{
    nyausb_avr_usb_t *avr = (nyausb_avr_usb_t *)ctx;

    if (avr == NULL) {
        return;
    }
    avr->port.enter_critical(avr->port.ctx);
    UDADDR = (uint8_t)((UDADDR & (1u << ADDEN)) | (addr & 0x7Fu));
    avr->port.exit_critical(avr->port.ctx);
}

static void op_set_address(void *ctx, uint8_t addr)
{
    nyausb_avr_usb_t *avr = (nyausb_avr_usb_t *)ctx;

    if (avr == NULL) {
        return;
    }
    avr->port.enter_critical(avr->port.ctx);
    UDADDR = (uint8_t)((addr & 0x7Fu) | (1u << ADDEN));
    avr->port.exit_critical(avr->port.ctx);
}

static const nyausb_backend_ops_t g_avr_usb_ops = {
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
    op_set_address_prepare
};

nyausb_backend_t nyausb_avr_usb_backend(nyausb_avr_usb_t *avr)
{
    nyausb_backend_t backend;

    backend.ops = &g_avr_usb_ops;
    backend.ctx = avr;
    return backend;
}

/* ------------------------------------------------------------------------- */
/* Interrupt handlers                                                        */
/* ------------------------------------------------------------------------- */

void nyausb_avr_usb_isr_gen(nyausb_avr_usb_t *avr)
{
    uint8_t udint;
    nyausb_event_t ev;

    if (avr == NULL || avr->initialized == 0u) {
        return;
    }
    udint = UDINT;

    if ((udint & (1u << EORSTI)) != 0u) {
        UDINT &= (uint8_t)~(1u << EORSTI);
        queue_clear(avr);
        bus_reset_hw(avr);
        memset(&ev, 0, sizeof(ev));
        ev.type = NYAUSB_EVENT_RESET;
        queue_push(avr, &ev);
    }
    if ((udint & (1u << SOFI)) != 0u) {
        UDINT &= (uint8_t)~(1u << SOFI);
        memset(&ev, 0, sizeof(ev));
        ev.type = NYAUSB_EVENT_SOF;
        ev.u.sof.frame = UDFNUM;
        queue_push(avr, &ev);
    }
    if ((udint & (1u << SUSPI)) != 0u) {
        UDINT &= (uint8_t)~(1u << SUSPI);
        if (avr->suspended == 0u) {
            avr->suspended = 1u;
            memset(&ev, 0, sizeof(ev));
            ev.type = NYAUSB_EVENT_SUSPEND;
            queue_push(avr, &ev);
        }
    }
    if ((udint & (1u << WAKEUPI)) != 0u) {
        UDINT &= (uint8_t)~(1u << WAKEUPI);
        if (avr->suspended != 0u) {
            avr->suspended = 0u;
            memset(&ev, 0, sizeof(ev));
            ev.type = NYAUSB_EVENT_RESUME;
            queue_push(avr, &ev);
        }
    }
}

void nyausb_avr_usb_isr_com(nyausb_avr_usb_t *avr)
{
    if (avr == NULL || avr->initialized == 0u) {
        return;
    }
    UENUM = 0u;
    if ((UEINTX & (1u << RXSTPI)) != 0u) {
        nyausb_event_t ev;
        uint8_t i;

        memset(&ev, 0, sizeof(ev));
        ev.type = NYAUSB_EVENT_SETUP;
        for (i = 0u; i < 8u; i++) {
            ev.u.setup.setup[i] = UEDATX;
        }
        UEINTX &= (uint8_t)~((1u << RXSTPI) | (1u << RXOUTI) |
                             (1u << TXINI));
        UECONX |= (uint8_t)(1u << STALLRQC);
        avr->ep0_in_kind = AVR_EP0_IN_NONE;
        avr->ep0_out_kind = AVR_EP0_OUT_NONE;
        queue_push(avr, &ev);
    }
}
