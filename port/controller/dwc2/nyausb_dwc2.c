/*
 * nyausb - portable Synopsys DWC2 device-controller core (slave mode).
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "nyausb_dwc2.h"

/* ------------------------------------------------------------------------- */
/* DWC2 register map                                                         */
/* ------------------------------------------------------------------------- */

#define DWC2_OFF_GOTGCTL 0x000u
#define DWC2_OFF_GOTGINT 0x004u
#define DWC2_OFF_GAHBCFG 0x008u
#define DWC2_OFF_GUSBCFG 0x00Cu
#define DWC2_OFF_GRSTCTL 0x010u
#define DWC2_OFF_GINTSTS 0x014u
#define DWC2_OFF_GINTMSK 0x018u
#define DWC2_OFF_GRXSTSP 0x020u
#define DWC2_OFF_GRXFSIZ 0x024u
#define DWC2_OFF_GNPTXFSIZ 0x028u
#define DWC2_OFF_GDFIFOCFG 0x05Cu
#define DWC2_OFF_DIEPTXF(n) (0x100u + (4u * (uint32_t)(n)))
#define DWC2_OFF_DCFG 0x800u
#define DWC2_OFF_DCTL 0x804u
#define DWC2_OFF_DSTS 0x808u
#define DWC2_OFF_DIEPMSK 0x810u
#define DWC2_OFF_DOEPMSK 0x814u
#define DWC2_OFF_DAINT 0x818u
#define DWC2_OFF_DAINTMSK 0x81Cu
#define DWC2_OFF_PCGCCTL 0xE00u
#define DWC2_OFF_DIEPCTL(n)                                                   \
    (((n) == 0u) ? 0x900u : (0x920u + (0x20u * (uint32_t)((n) - 1u))))
#define DWC2_OFF_DIEPINT(n) (DWC2_OFF_DIEPCTL(n) + 0x08u)
#define DWC2_OFF_DIEPTSIZ(n) (DWC2_OFF_DIEPCTL(n) + 0x10u)
#define DWC2_OFF_DOEPCTL(n)                                                   \
    (((n) == 0u) ? 0xB00u : (0xB20u + (0x20u * (uint32_t)((n) - 1u))))
#define DWC2_OFF_DOEPINT(n) (DWC2_OFF_DOEPCTL(n) + 0x08u)
#define DWC2_OFF_DOEPTSIZ(n) (DWC2_OFF_DOEPCTL(n) + 0x10u)

/* FIFO access: EP0/RX at base+0x1000, IN endpoint n at base+0x1000*(n+1). */
#define DWC2_FIFO(dwc, epnum)                                                 \
    ((volatile uint32_t *)((dwc)->port.base +                                    \
                           (0x1000u * ((uintptr_t)(epnum) + 1u))))

/* GOTGCTL */
#define DWC2_GOTGCTL_AVALOEN (1u << 4)
#define DWC2_GOTGCTL_BVALOEN (1u << 6)
#define DWC2_GOTGCTL_BVALOVAL (1u << 7)
/* GAHBCFG */
#define DWC2_GAHBCFG_GINT (1u << 0)
/* GUSBCFG */
#define DWC2_GUSBCFG_TOCAL_MASK 0x7u
#define DWC2_GUSBCFG_PHYSEL (1u << 6)
#define DWC2_GUSBCFG_TRDT_SHIFT 10u
#define DWC2_GUSBCFG_TRDT_MASK (0xFu << DWC2_GUSBCFG_TRDT_SHIFT)
#define DWC2_GUSBCFG_FHMOD (1u << 29)
#define DWC2_GUSBCFG_FDMOD (1u << 30)
/* GRSTCTL */
#define DWC2_GRSTCTL_CSRST (1u << 0)
#define DWC2_GRSTCTL_RXFFLSH (1u << 4)
#define DWC2_GRSTCTL_TXFFLSH (1u << 5)
#define DWC2_GRSTCTL_TXFNUM_SHIFT 6u
#define DWC2_GRSTCTL_AHBIDL (1u << 31)
/* GINTSTS / GINTMSK */
#define DWC2_GINT_OTGINT (1u << 2)
#define DWC2_GINT_SOF (1u << 3)
#define DWC2_GINT_RXFLVL (1u << 4)
#define DWC2_GINT_GOUTNAKEFF (1u << 7)
#define DWC2_GINT_USBSUSP (1u << 11)
#define DWC2_GINT_USBRST (1u << 12)
#define DWC2_GINT_ENUMDONE (1u << 13)
#define DWC2_GINT_IEPINT (1u << 18)
#define DWC2_GINT_WKUPINT (1u << 31)
/* DCFG */
#define DWC2_DCFG_DSPD_MASK 0x3u
#define DWC2_DCFG_NZLSOHSK (1u << 2)
#define DWC2_DCFG_DAD_SHIFT 4u
#define DWC2_DCFG_DAD_MASK (0x7Fu << DWC2_DCFG_DAD_SHIFT)
/* DCTL */
#define DWC2_DCTL_RWUSIG (1u << 0)
#define DWC2_DCTL_SDIS (1u << 1)
#define DWC2_DCTL_SGONAK (1u << 9)
#define DWC2_DCTL_CGONAK (1u << 10)
/* DSTS */
#define DWC2_DSTS_SUSPSTS (1u << 0)
#define DWC2_DSTS_SOFFN_SHIFT 8u
#define DWC2_DSTS_SOFFN_MASK (0x3FFFu << DWC2_DSTS_SOFFN_SHIFT)
/* Endpoint control */
#define DWC2_EPCTL_MPS_MASK 0x7FFu
#define DWC2_EPCTL_MPS0_MASK 0x3u
#define DWC2_EPCTL_USBAEP (1u << 15)
#define DWC2_EPCTL_EPTYPE_SHIFT 18u
#define DWC2_EPCTL_STALL (1u << 21)
#define DWC2_EPCTL_TXFNUM_SHIFT 22u
#define DWC2_EPCTL_CNAK (1u << 26)
#define DWC2_EPCTL_SNAK (1u << 27)
#define DWC2_EPCTL_SD0PID (1u << 28)
#define DWC2_EPCTL_SETODDFR (1u << 29)
#define DWC2_EPCTL_EPDIS (1u << 30)
#define DWC2_EPCTL_EPENA (1u << 31)
/* Endpoint interrupts */
#define DWC2_EPINT_XFRC (1u << 0)
#define DWC2_EPINT_EPDISD (1u << 1)
#define DWC2_EPINT_SETUP (1u << 3)
#define DWC2_EPINT_INEPNE (1u << 6)
#define DWC2_EPINT_NAK (1u << 13)
/* Endpoint transfer size */
#define DWC2_TSIZ_XFERSIZE_SHIFT 0u
#define DWC2_TSIZ_XFERSIZE_MASK 0x7FFFFu
#define DWC2_TSIZ_PKTCNT_SHIFT 19u
#define DWC2_TSIZ_MC_SHIFT 29u
#define DWC2_TSIZ_MC_ONE (1u << DWC2_TSIZ_MC_SHIFT)
#define DWC2_TSIZ_PKTCNT_MASK (0x3FFu << DWC2_TSIZ_PKTCNT_SHIFT)
#define DWC2_TSIZ0_XFERSIZE_MASK 0x7Fu
#define DWC2_TSIZ0_PKTCNT (1u << 19)
#define DWC2_TSIZ0_SUPCNT_SHIFT 29u
#define DWC2_TSIZ0_SUPCNT_MASK (0x3u << DWC2_TSIZ0_SUPCNT_SHIFT)
/* GRXSTSP */
#define DWC2_GRXSTSP_CHNUM_MASK 0xFu
#define DWC2_GRXSTSP_BCNT_SHIFT 4u
#define DWC2_GRXSTSP_BCNT_MASK (0x7FFu << DWC2_GRXSTSP_BCNT_SHIFT)
#define DWC2_GRXSTSP_PKTSTS_SHIFT 17u
#define DWC2_GRXSTSP_PKTSTS_MASK (0xFu << DWC2_GRXSTSP_PKTSTS_SHIFT)

#define DWC2_PKTSTS_GLOBAL_OUT_NAK 1u
#define DWC2_PKTSTS_RX_DATA 2u
#define DWC2_PKTSTS_RX_COMPLETE 3u
#define DWC2_PKTSTS_SETUP_DONE 4u
#define DWC2_PKTSTS_SETUP_RX 6u

#define DWC2_EP0_MPS 64u

enum {
    EP0_OUT_NONE = 0,
    EP0_OUT_DATA = 1,
    EP0_OUT_STATUS = 2
};

enum {
    EP0_IN_NONE = 0,
    EP0_IN_DATA = 1,
    EP0_IN_STATUS = 2
};

/* ------------------------------------------------------------------------- */
/* Register and FIFO helpers                                                 */
/* ------------------------------------------------------------------------- */

static inline uint32_t reg_rd(const nyausb_dwc2_t *dwc, uint32_t off)
{
    return *(volatile uint32_t *)(dwc->port.base + (uintptr_t)off);
}

static inline void reg_wr(nyausb_dwc2_t *dwc, uint32_t off, uint32_t val)
{
    *(volatile uint32_t *)(dwc->port.base + (uintptr_t)off) = val;
}

static inline void reg_set(nyausb_dwc2_t *dwc, uint32_t off, uint32_t bits)
{
    reg_wr(dwc, off, reg_rd(dwc, off) | bits);
}

static inline void reg_clear(nyausb_dwc2_t *dwc, uint32_t off, uint32_t bits)
{
    reg_wr(dwc, off, reg_rd(dwc, off) & ~bits);
}

static void fifo_write(nyausb_dwc2_t *dwc, uint8_t epnum,
                       const uint8_t *data, uint16_t len)
{
    volatile uint32_t *fifo = DWC2_FIFO(dwc, epnum);
    uint16_t words = (uint16_t)((len + 3u) >> 2);
    uint16_t w;

    for (w = 0u; w < words; w++) {
        uint32_t v = 0u;
        uint16_t base = (uint16_t)(w * 4u);
        uint16_t b;
        for (b = 0u; b < 4u; b++) {
            if ((uint16_t)(base + b) < len) {
                v |= ((uint32_t)data[base + b]) << (8u * b);
            }
        }
        fifo[w] = v;
    }
}

static void fifo_read(nyausb_dwc2_t *dwc, uint8_t *dst, uint16_t len)
{
    volatile uint32_t *fifo = DWC2_FIFO(dwc, 0u);
    uint16_t words = (uint16_t)((len + 3u) >> 2);
    uint16_t w;

    for (w = 0u; w < words; w++) {
        uint32_t v = fifo[w];
        uint16_t base = (uint16_t)(w * 4u);
        uint16_t b;
        for (b = 0u; b < 4u; b++) {
            uint16_t idx = (uint16_t)(base + b);
            if (idx < len && dst != NULL) {
                dst[idx] = (uint8_t)((v >> (8u * b)) & 0xFFu);
            }
        }
    }
}

static void flush_tx_fifo(nyausb_dwc2_t *dwc, uint8_t fnum)
{
    uint32_t i;
    uint32_t v = reg_rd(dwc, DWC2_OFF_GRSTCTL);
    v &= ~((0x1Fu << DWC2_GRSTCTL_TXFNUM_SHIFT) | DWC2_GRSTCTL_TXFFLSH);
    v |= ((uint32_t)fnum << DWC2_GRSTCTL_TXFNUM_SHIFT) |
         DWC2_GRSTCTL_TXFFLSH;
    reg_wr(dwc, DWC2_OFF_GRSTCTL, v);
    for (i = 0u; i < 200000u; i++) {
        if ((reg_rd(dwc, DWC2_OFF_GRSTCTL) & DWC2_GRSTCTL_TXFFLSH) == 0u) {
            break;
        }
    }
}

static void flush_rx_fifo(nyausb_dwc2_t *dwc)
{
    uint32_t i;
    reg_set(dwc, DWC2_OFF_GRSTCTL, DWC2_GRSTCTL_RXFFLSH);
    for (i = 0u; i < 200000u; i++) {
        if ((reg_rd(dwc, DWC2_OFF_GRSTCTL) & DWC2_GRSTCTL_RXFFLSH) == 0u) {
            break;
        }
    }
}

static void core_reset(nyausb_dwc2_t *dwc)
{
    uint32_t i;

    for (i = 0u; i < 200000u; i++) {
        if ((reg_rd(dwc, DWC2_OFF_GRSTCTL) & DWC2_GRSTCTL_AHBIDL) != 0u) {
            break;
        }
    }
    reg_set(dwc, DWC2_OFF_GRSTCTL, DWC2_GRSTCTL_CSRST);
    for (i = 0u; i < 200000u; i++) {
        if ((reg_rd(dwc, DWC2_OFF_GRSTCTL) & DWC2_GRSTCTL_CSRST) == 0u) {
            break;
        }
    }
    for (i = 0u; i < 200000u; i++) {
        if ((reg_rd(dwc, DWC2_OFF_GRSTCTL) & DWC2_GRSTCTL_AHBIDL) != 0u) {
            break;
        }
    }
}

static uint32_t txfifo_reg_value(uint16_t start, uint16_t words)
{
    return ((uint32_t)words << 16) | (uint32_t)start;
}

static nyausb_status_t fifo_config(nyausb_dwc2_t *dwc)
{
    uint16_t rx = dwc->port.rx_fifo_words;
    uint16_t tx = dwc->port.tx_fifo_words;
    uint16_t sizes[NYAUSB_DWC2_MAX_EPS + 1u];
    uint16_t start = rx;
    uint32_t total = rx;
    uint8_t i;

    if (rx == 0u || tx == 0u) {
        return NYAUSB_ERR_INVALID;
    }
    /*
     * Most endpoints use the default TX FIFO size, but an isochronous IN
     * endpoint needs its full max-packet in the dedicated TX FIFO. Endpoints
     * are reserved during descriptor building; on bus reset this function is
     * called again and sees their final specs.
     */
    for (i = 0u; i <= NYAUSB_DWC2_MAX_EPS; i++) {
        uint16_t words = tx;
        if (i != 0u && dwc->in_slots[i].used != 0u &&
            dwc->in_slots[i].spec.type == NYAUSB_EP_TYPE_ISO) {
            uint16_t need = (uint16_t)((dwc->in_slots[i].spec.max_packet + 3u) / 4u);
            if (need > words) {
                words = need;
            }
        }
        sizes[i] = words;
        total += (uint32_t)words;
    }
    if (total > (uint32_t)dwc->port.fifo_total_words) {
        return NYAUSB_ERR_INVALID;
    }
    reg_wr(dwc, DWC2_OFF_GRXFSIZ, (uint32_t)rx);
    reg_wr(dwc, DWC2_OFF_GNPTXFSIZ, txfifo_reg_value(start, sizes[0]));
    start = (uint16_t)(start + sizes[0]);
    for (i = 1u; i <= NYAUSB_DWC2_MAX_EPS; i++) {
        reg_wr(dwc, DWC2_OFF_DIEPTXF(i), txfifo_reg_value(start, sizes[i]));
        start = (uint16_t)(start + sizes[i]);
    }
    if (dwc->port.has_gdfifocfg != 0u) {
        uint32_t totalw = dwc->port.fifo_total_words;
        reg_wr(dwc, DWC2_OFF_GDFIFOCFG, (totalw << 16) | totalw);
    }
    return NYAUSB_OK;
}

static void daintmsk_set(nyausb_dwc2_t *dwc, uint8_t num, bool is_in,
                         bool enable)
{
    uint32_t bit = is_in ? (1u << num) : (1u << (16u + num));
    uint32_t mask = reg_rd(dwc, DWC2_OFF_DAINTMSK);
    if (enable) {
        mask |= bit;
    } else {
        mask &= ~bit;
    }
    reg_wr(dwc, DWC2_OFF_DAINTMSK, mask);
}

/* ------------------------------------------------------------------------- */
/* Event queue                                                               */
/* ------------------------------------------------------------------------- */

static void queue_push_unlocked(nyausb_dwc2_t *dwc,
                                const nyausb_event_t *event, bool droppable)
{
    if (dwc->event_count >= NYAUSB_DWC2_EVENT_QUEUE_SIZE) {
        if (!droppable) {
            dwc->event_overflow++;
        }
        return;
    }
    dwc->events[dwc->event_head] = *event;
    dwc->event_head =
        (uint8_t)((dwc->event_head + 1u) % NYAUSB_DWC2_EVENT_QUEUE_SIZE);
    dwc->event_count++;
}

static void queue_push_isr(nyausb_dwc2_t *dwc, const nyausb_event_t *event,
                           bool droppable)
{
    dwc->port.enter_critical_isr(dwc->port.ctx);
    queue_push_unlocked(dwc, event, droppable);
    dwc->port.exit_critical_isr(dwc->port.ctx);
}

static void event_reset_isr(nyausb_dwc2_t *dwc)
{
    nyausb_event_t ev;

    memset(&ev, 0, sizeof(ev));
    ev.type = NYAUSB_EVENT_RESET;
    dwc->port.enter_critical_isr(dwc->port.ctx);
    dwc->event_head = 0u;
    dwc->event_tail = 0u;
    dwc->event_count = 0u;
    queue_push_unlocked(dwc, &ev, false);
    dwc->port.exit_critical_isr(dwc->port.ctx);
}

/* ------------------------------------------------------------------------- */
/* EP0 helpers                                                               */
/* ------------------------------------------------------------------------- */

static void ep0_ctl_reset_in(nyausb_dwc2_t *dwc)
{
    uint32_t c = DWC2_EPCTL_USBAEP; /* mps=64 encoded as 0, eptype=control */
    reg_wr(dwc, DWC2_OFF_DIEPCTL(0u), c);
}

static void ep0_arm_setup(nyausb_dwc2_t *dwc)
{
    dwc->dbg_ep0_arm_setup_count++;
    /* Clear pending EP0 OUT interrupt flags (W1C). */
    reg_wr(dwc, DWC2_OFF_DOEPINT(0u), reg_rd(dwc, DWC2_OFF_DOEPINT(0u)));
    reg_wr(dwc, DWC2_OFF_DOEPTSIZ(0u),
           (DWC2_TSIZ0_SUPCNT_MASK));
    reg_wr(dwc, DWC2_OFF_DOEPCTL(0u),
           DWC2_EPCTL_USBAEP | DWC2_EPCTL_CNAK | DWC2_EPCTL_EPENA);
}

/* Keep EP0 OUT quiet while the next control stage is being prepared. */
static void ep0_out_dormant(nyausb_dwc2_t *dwc)
{
    reg_wr(dwc, DWC2_OFF_DOEPTSIZ(0u), 0u);
    reg_wr(dwc, DWC2_OFF_DOEPCTL(0u),
           DWC2_EPCTL_USBAEP | DWC2_EPCTL_SNAK);
}

static void ep0_arm_out(nyausb_dwc2_t *dwc, uint16_t len)
{
    dwc->dbg_ep0_arm_out_count++;
    reg_wr(dwc, DWC2_OFF_DOEPTSIZ(0u),
           DWC2_TSIZ0_PKTCNT | ((uint32_t)len & DWC2_TSIZ0_XFERSIZE_MASK));
    reg_wr(dwc, DWC2_OFF_DOEPCTL(0u),
           DWC2_EPCTL_USBAEP | DWC2_EPCTL_CNAK | DWC2_EPCTL_EPENA);
}

static void ep0_arm_in(nyausb_dwc2_t *dwc, const uint8_t *data, uint16_t len)
{
    reg_wr(dwc, DWC2_OFF_DIEPTSIZ(0u),
           DWC2_TSIZ0_PKTCNT | ((uint32_t)len & DWC2_TSIZ0_XFERSIZE_MASK));
    reg_wr(dwc, DWC2_OFF_DIEPCTL(0u),
           DWC2_EPCTL_USBAEP | DWC2_EPCTL_CNAK | DWC2_EPCTL_EPENA);
    if (len > 0u) {
        fifo_write(dwc, 0u, data, len);
    }
}

static void ep0_in_abort(nyausb_dwc2_t *dwc)
{
    uint32_t c = reg_rd(dwc, DWC2_OFF_DIEPCTL(0u));
    uint32_t i;

    if ((c & DWC2_EPCTL_EPENA) != 0u) {
        reg_set(dwc, DWC2_OFF_DIEPCTL(0u), DWC2_EPCTL_SNAK);
        for (i = 0u; i < 20000u; i++) {
            if ((reg_rd(dwc, DWC2_OFF_DIEPINT(0u)) & DWC2_EPINT_INEPNE) != 0u) {
                break;
            }
        }
        reg_set(dwc, DWC2_OFF_DIEPCTL(0u), DWC2_EPCTL_EPDIS);
        for (i = 0u; i < 20000u; i++) {
            if ((reg_rd(dwc, DWC2_OFF_DIEPINT(0u)) & DWC2_EPINT_EPDISD) != 0u) {
                break;
            }
        }
    }
    reg_wr(dwc, DWC2_OFF_DIEPINT(0u), reg_rd(dwc, DWC2_OFF_DIEPINT(0u)));
    flush_tx_fifo(dwc, 0u);
    ep0_ctl_reset_in(dwc);
}

static uint32_t in_ctl_make(const nyausb_ep_spec_t *spec, uint8_t num,
                            bool reset_toggle, bool enable)
{
    uint32_t c = ((uint32_t)spec->max_packet & DWC2_EPCTL_MPS_MASK) |
                 DWC2_EPCTL_USBAEP |
                 ((uint32_t)spec->type << DWC2_EPCTL_EPTYPE_SHIFT) |
                 ((uint32_t)num << DWC2_EPCTL_TXFNUM_SHIFT);

    if (reset_toggle) {
        c |= DWC2_EPCTL_SD0PID;
    }
    if (enable) {
        c |= DWC2_EPCTL_CNAK | DWC2_EPCTL_EPENA;
    }
    return c;
}

static uint32_t out_ctl_make(const nyausb_ep_spec_t *spec, bool reset_toggle,
                             bool enable)
{
    uint32_t c = ((uint32_t)spec->max_packet & DWC2_EPCTL_MPS_MASK) |
                 DWC2_EPCTL_USBAEP |
                 ((uint32_t)spec->type << DWC2_EPCTL_EPTYPE_SHIFT);

    if (reset_toggle) {
        c |= DWC2_EPCTL_SD0PID;
    }
    if (enable) {
        c |= DWC2_EPCTL_CNAK | DWC2_EPCTL_EPENA;
    }
    return c;
}

static void ep_disable_hw(nyausb_dwc2_t *dwc, uint8_t num, bool is_in,
                          bool stall)
{
    uint32_t i;

    if (num == 0u || num > NYAUSB_DWC2_MAX_EPS) {
        return;
    }
    if (is_in) {
        uint32_t ctl_off = DWC2_OFF_DIEPCTL(num);
        uint32_t int_off = DWC2_OFF_DIEPINT(num);
        uint32_t c = reg_rd(dwc, ctl_off);
        if ((c & DWC2_EPCTL_EPENA) == 0u) {
            c |= DWC2_EPCTL_SNAK;
            if (stall) {
                c |= DWC2_EPCTL_STALL;
            } else {
                c &= ~DWC2_EPCTL_USBAEP;
            }
            reg_wr(dwc, ctl_off, c);
        } else {
            reg_set(dwc, ctl_off, DWC2_EPCTL_SNAK);
            for (i = 0u; i < 20000u; i++) {
                if ((reg_rd(dwc, int_off) & DWC2_EPINT_INEPNE) != 0u) {
                    break;
                }
            }
            c = reg_rd(dwc, ctl_off) | DWC2_EPCTL_EPDIS;
            if (stall) {
                c |= DWC2_EPCTL_STALL;
            }
            reg_wr(dwc, ctl_off, c);
            for (i = 0u; i < 20000u; i++) {
                if ((reg_rd(dwc, int_off) & DWC2_EPINT_EPDISD) != 0u) {
                    break;
                }
            }
            reg_wr(dwc, int_off, reg_rd(dwc, int_off));
        }
        flush_tx_fifo(dwc, num);
    } else {
        uint32_t ctl_off = DWC2_OFF_DOEPCTL(num);
        uint32_t int_off = DWC2_OFF_DOEPINT(num);
        uint32_t c = reg_rd(dwc, ctl_off);
        if ((c & DWC2_EPCTL_EPENA) == 0u) {
            if (stall) {
                c |= DWC2_EPCTL_STALL;
            } else {
                c &= ~DWC2_EPCTL_USBAEP;
            }
            reg_wr(dwc, ctl_off, c);
        } else {
            reg_set(dwc, DWC2_OFF_DCTL, DWC2_DCTL_SGONAK);
            for (i = 0u; i < 20000u; i++) {
                if ((reg_rd(dwc, DWC2_OFF_GINTSTS) & DWC2_GINT_GOUTNAKEFF) != 0u) {
                    break;
                }
            }
            c = reg_rd(dwc, ctl_off) | DWC2_EPCTL_EPDIS;
            if (stall) {
                c |= DWC2_EPCTL_STALL;
            }
            reg_wr(dwc, ctl_off, c);
            for (i = 0u; i < 20000u; i++) {
                if ((reg_rd(dwc, int_off) & DWC2_EPINT_EPDISD) != 0u) {
                    break;
                }
            }
            reg_wr(dwc, int_off, reg_rd(dwc, int_off));
            reg_set(dwc, DWC2_OFF_DCTL, DWC2_DCTL_CGONAK);
            if (!stall) {
                c = reg_rd(dwc, ctl_off) & ~DWC2_EPCTL_USBAEP;
                reg_wr(dwc, ctl_off, c);
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Bus reset / ISR                                                           */
/* ------------------------------------------------------------------------- */

static void bus_reset_hw(nyausb_dwc2_t *dwc)
{
    uint8_t i;
    uint32_t v;

    for (i = 0u; i <= NYAUSB_DWC2_MAX_EPS; i++) {
        dwc->out_slots[i].busy = 0u;
        dwc->in_slots[i].busy = 0u;
        dwc->out_slots[i].stalled = 0u;
        dwc->in_slots[i].stalled = 0u;
        dwc->out_slots[i].zlp_stage = 0u;
        dwc->in_slots[i].zlp_stage = 0u;
    }
    dwc->ep0_out_kind = EP0_OUT_NONE;
    dwc->ep0_in_kind = EP0_IN_NONE;
    dwc->ep0_out_actual = 0u;

    flush_tx_fifo(dwc, 0x10u);
    flush_rx_fifo(dwc);
    (void)fifo_config(dwc);

    v = reg_rd(dwc, DWC2_OFF_DCFG);
    v &= ~DWC2_DCFG_DAD_MASK;
    reg_wr(dwc, DWC2_OFF_DCFG, v);

    reg_wr(dwc, DWC2_OFF_DAINTMSK, 0u);
    reg_wr(dwc, DWC2_OFF_DIEPMSK, DWC2_EPINT_XFRC);
    reg_wr(dwc, DWC2_OFF_DOEPMSK, DWC2_EPINT_XFRC | DWC2_EPINT_SETUP);
    daintmsk_set(dwc, 0u, true, true);
    daintmsk_set(dwc, 0u, false, true);

    ep0_ctl_reset_in(dwc);
    ep0_arm_setup(dwc);

    v = reg_rd(dwc, DWC2_OFF_GINTMSK);
    v |= DWC2_GINT_OTGINT | DWC2_GINT_USBRST | DWC2_GINT_ENUMDONE |
         DWC2_GINT_USBSUSP | DWC2_GINT_WKUPINT | DWC2_GINT_SOF |
         DWC2_GINT_IEPINT | DWC2_GINT_RXFLVL;
    reg_wr(dwc, DWC2_OFF_GINTMSK, v);
}

static void handle_ep0_in_complete_isr(nyausb_dwc2_t *dwc)
{
    uint8_t kind = dwc->ep0_in_kind;
    nyausb_event_t ev;

    dwc->ep0_in_kind = EP0_IN_NONE;
    memset(&ev, 0, sizeof(ev));
    if (kind == EP0_IN_DATA) {
        dwc->dbg_ep0_in_done++;
        ev.type = NYAUSB_EVENT_EP0_TX_DONE;
    } else if (kind == EP0_IN_STATUS) {
        dwc->dbg_ep0_status_done++;
        ep0_arm_setup(dwc);
        ev.type = NYAUSB_EVENT_EP0_STATUS_DONE;
    } else {
        return;
    }
    queue_push_isr(dwc, &ev, false);
}

static void handle_in_ep_complete_isr(nyausb_dwc2_t *dwc, uint8_t num)
{
    nyausb_dwc2_ep_slot_t *slot = &dwc->in_slots[num];
    nyausb_event_t ev;

    if (slot->used == 0u || slot->busy == 0u) {
        return;
    }
    if (slot->zlp_stage != 0u) {
        slot->zlp_stage = 0u;
        reg_wr(dwc, DWC2_OFF_DIEPTSIZ(num),
               DWC2_TSIZ_PKTCNT_MASK & (1u << DWC2_TSIZ_PKTCNT_SHIFT));
        reg_wr(dwc, DWC2_OFF_DIEPCTL(num),
               in_ctl_make(&slot->spec, num, false, true));
        return;
    }
    slot->busy = 0u;
    memset(&ev, 0, sizeof(ev));
    ev.type = NYAUSB_EVENT_EP_COMPLETE;
    ev.u.ep_complete.addr = (uint8_t)(0x80u | num);
    ev.u.ep_complete.status = NYAUSB_XFER_OK;
    ev.u.ep_complete.transferred = slot->actual;
    queue_push_isr(dwc, &ev, false);
}

/*
 * Isochronous IN token arrived while no data was ready (underrun). The core
 * answered with a zero-length packet and raised NAK. Stop the endpoint,
 * flush its TX FIFO, and report a zero-length completion so the function can
 * refill and re-arm the endpoint.
 */
static void handle_iso_in_nak_isr(nyausb_dwc2_t *dwc, uint8_t num)
{
    nyausb_dwc2_ep_slot_t *slot = &dwc->in_slots[num];
    nyausb_event_t ev;
    uint32_t c;
    uint32_t i;

    if (slot->used == 0u || slot->spec.type != NYAUSB_EP_TYPE_ISO) {
        return;
    }
    c = reg_rd(dwc, DWC2_OFF_DIEPCTL(num));
    if ((c & DWC2_EPCTL_EPENA) != 0u) {
        reg_wr(dwc, DWC2_OFF_DIEPCTL(num),
               c | DWC2_EPCTL_EPDIS | DWC2_EPCTL_SNAK);
        for (i = 0u; i < 1000u; i++) {
            if ((reg_rd(dwc, DWC2_OFF_DIEPINT(num)) & DWC2_EPINT_EPDISD) != 0u) {
                break;
            }
        }
        reg_wr(dwc, DWC2_OFF_DIEPINT(num), DWC2_EPINT_EPDISD);
    }
    flush_tx_fifo(dwc, num);
    if (slot->busy != 0u) {
        slot->busy = 0u;
        memset(&ev, 0, sizeof(ev));
        ev.type = NYAUSB_EVENT_EP_COMPLETE;
        ev.u.ep_complete.addr = (uint8_t)(0x80u | num);
        ev.u.ep_complete.status = NYAUSB_XFER_OK;
        ev.u.ep_complete.transferred = 0u;
        queue_push_isr(dwc, &ev, false);
    }
}

static void handle_setup_done_isr(nyausb_dwc2_t *dwc)
{
    nyausb_event_t ev;

    ep0_in_abort(dwc);
    dwc->ep0_in_kind = EP0_IN_NONE;
    dwc->ep0_out_kind = EP0_OUT_NONE;
    dwc->ep0_out_actual = 0u;

    reg_wr(dwc, DWC2_OFF_DOEPINT(0u), reg_rd(dwc, DWC2_OFF_DOEPINT(0u)));
    ep0_out_dormant(dwc);

    dwc->dbg_setup_count++;
    {
        uint8_t hi = (uint8_t)(dwc->dbg_setup_hist_idx & 7u);
        memcpy(dwc->dbg_setup_hist[hi], dwc->setup_tmp, 8u);
        dwc->dbg_setup_hist_idx = (uint8_t)(hi + 1u);
    }
    memset(&ev, 0, sizeof(ev));
    ev.type = NYAUSB_EVENT_SETUP;
    memcpy(ev.u.setup.setup, dwc->setup_tmp, 8u);
    queue_push_isr(dwc, &ev, false);
}

static void handle_rx_data_isr(nyausb_dwc2_t *dwc, uint8_t num, uint16_t bcnt)
{
    if (num == 0u) {
        dwc->dbg_ep0_rx_data_count++;
        if (dwc->ep0_out_kind == EP0_OUT_DATA) {
            uint16_t max = dwc->ep0_out_max;
            uint16_t actual = dwc->ep0_out_actual;
            uint16_t remain = (actual < max) ? (uint16_t)(max - actual) : 0u;
            uint16_t copy = (bcnt < remain) ? bcnt : remain;
            if (copy > 0u && dwc->ep0_out_buf != NULL) {
                fifo_read(dwc, dwc->ep0_out_buf + actual, copy);
                dwc->ep0_out_actual = (uint16_t)(actual + copy);
            }
            if (bcnt > copy) {
                fifo_read(dwc, NULL, (uint16_t)(bcnt - copy));
            }
        } else {
            fifo_read(dwc, NULL, bcnt);
        }
    } else if (num <= NYAUSB_DWC2_MAX_EPS) {
        nyausb_dwc2_ep_slot_t *slot = &dwc->out_slots[num];
        if (slot->busy != 0u) {
            uint16_t remain =
                (slot->actual < slot->xfer_len)
                    ? (uint16_t)(slot->xfer_len - slot->actual)
                    : 0u;
            uint16_t copy = (bcnt < remain) ? bcnt : remain;
            if (copy > 0u && slot->out_buf != NULL) {
                fifo_read(dwc, slot->out_buf + slot->actual, copy);
                slot->actual = (uint16_t)(slot->actual + copy);
            }
            if (bcnt > copy) {
                fifo_read(dwc, NULL, (uint16_t)(bcnt - copy));
            }
        } else {
            fifo_read(dwc, NULL, bcnt);
        }
    } else {
        fifo_read(dwc, NULL, bcnt);
    }
}

static void handle_rx_complete_isr(nyausb_dwc2_t *dwc, uint8_t num)
{
    nyausb_event_t ev;

    memset(&ev, 0, sizeof(ev));
    if (num == 0u) {
        dwc->dbg_ep0_rx_complete_count++;
        reg_wr(dwc, DWC2_OFF_DOEPINT(0u), reg_rd(dwc, DWC2_OFF_DOEPINT(0u)));
        if (dwc->ep0_out_kind == EP0_OUT_DATA) {
            uint16_t actual = dwc->ep0_out_actual;
            dwc->ep0_out_kind = EP0_OUT_NONE;
            dwc->dbg_ep0_out_done++;
            ev.type = NYAUSB_EVENT_EP0_RX_DONE;
            ev.u.ep0_rx.len = actual;
            queue_push_isr(dwc, &ev, false);
        } else if (dwc->ep0_out_kind == EP0_OUT_STATUS) {
            dwc->ep0_out_kind = EP0_OUT_NONE;
            dwc->dbg_ep0_status_done++;
            ep0_arm_setup(dwc);
            ev.type = NYAUSB_EVENT_EP0_STATUS_DONE;
            queue_push_isr(dwc, &ev, false);
        }
    } else if (num <= NYAUSB_DWC2_MAX_EPS) {
        nyausb_dwc2_ep_slot_t *slot = &dwc->out_slots[num];
        reg_wr(dwc, DWC2_OFF_DOEPINT(num),
               reg_rd(dwc, DWC2_OFF_DOEPINT(num)));
        if (slot->used != 0u && slot->busy != 0u) {
            slot->busy = 0u;
            ev.type = NYAUSB_EVENT_EP_COMPLETE;
            ev.u.ep_complete.addr = num;
            ev.u.ep_complete.status = NYAUSB_XFER_OK;
            ev.u.ep_complete.transferred = slot->actual;
            queue_push_isr(dwc, &ev, false);
        }
    }
}

static void handle_rxflvl_isr(nyausb_dwc2_t *dwc)
{
    uint32_t guard = 0u;

    reg_clear(dwc, DWC2_OFF_GINTMSK, DWC2_GINT_RXFLVL);
    while ((reg_rd(dwc, DWC2_OFF_GINTSTS) & DWC2_GINT_RXFLVL) != 0u &&
           guard < 1000u) {
        uint32_t st = reg_rd(dwc, DWC2_OFF_GRXSTSP);
        uint8_t pktsts = (uint8_t)((st & DWC2_GRXSTSP_PKTSTS_MASK) >>
                                   DWC2_GRXSTSP_PKTSTS_SHIFT);
        uint8_t num = (uint8_t)(st & DWC2_GRXSTSP_CHNUM_MASK);
        uint16_t bcnt = (uint16_t)((st & DWC2_GRXSTSP_BCNT_MASK) >>
                                   DWC2_GRXSTSP_BCNT_SHIFT);
        guard++;

        {
            uint8_t hi = (uint8_t)(dwc->dbg_rx_hist_idx & 15u);
            dwc->dbg_rx_hist[hi] =
                ((uint32_t)pktsts << 16) |
                ((uint32_t)num << 12) |
                (uint32_t)(bcnt & 0x0FFFu);
            dwc->dbg_rx_hist_idx = (uint8_t)(hi + 1u);
        }

        switch (pktsts) {
        case DWC2_PKTSTS_SETUP_RX:
            fifo_read(dwc, dwc->setup_tmp, 8u);
            break;
        case DWC2_PKTSTS_SETUP_DONE:
            handle_setup_done_isr(dwc);
            break;
        case DWC2_PKTSTS_RX_DATA:
            handle_rx_data_isr(dwc, num, bcnt);
            break;
        case DWC2_PKTSTS_RX_COMPLETE:
            handle_rx_complete_isr(dwc, num);
            break;
        case DWC2_PKTSTS_GLOBAL_OUT_NAK:
        default:
            break;
        }
    }
    reg_set(dwc, DWC2_OFF_GINTMSK, DWC2_GINT_RXFLVL);
}

static void handle_in_irq_isr(nyausb_dwc2_t *dwc)
{
    uint32_t daint = reg_rd(dwc, DWC2_OFF_DAINT);
    uint8_t num;

    for (num = 0u; num <= NYAUSB_DWC2_MAX_EPS; num++) {
        if ((daint & (1u << num)) == 0u) {
            continue;
        }
        {
            uint32_t v = reg_rd(dwc, DWC2_OFF_DIEPINT(num));
            reg_wr(dwc, DWC2_OFF_DIEPINT(num), v);
            if ((v & DWC2_EPINT_XFRC) != 0u) {
                if (num == 0u) {
                    handle_ep0_in_complete_isr(dwc);
                } else {
                    handle_in_ep_complete_isr(dwc, num);
                }
            }
            if ((v & DWC2_EPINT_NAK) != 0u && num != 0u) {
                handle_iso_in_nak_isr(dwc, num);
            }
        }
    }
}

void nyausb_dwc2_isr(nyausb_dwc2_t *dwc)
{
    uint32_t active;

    if (dwc == NULL || dwc->initialized == 0u) {
        return;
    }
    dwc->dbg_isr_count++;
    active = reg_rd(dwc, DWC2_OFF_GINTSTS) & reg_rd(dwc, DWC2_OFF_GINTMSK);

    if ((active & DWC2_GINT_USBRST) != 0u) {
        reg_wr(dwc, DWC2_OFF_GINTSTS, DWC2_GINT_USBRST);
        dwc->dbg_reset_count++;
        bus_reset_hw(dwc);
        event_reset_isr(dwc);
        return;
    }

    if ((active & DWC2_GINT_ENUMDONE) != 0u) {
        reg_wr(dwc, DWC2_OFF_GINTSTS, DWC2_GINT_ENUMDONE | DWC2_GINT_USBSUSP);
        reg_set(dwc, DWC2_OFF_GINTMSK, DWC2_GINT_USBSUSP);
    }

    if ((active & DWC2_GINT_USBSUSP) != 0u) {
        reg_wr(dwc, DWC2_OFF_GINTSTS, DWC2_GINT_USBSUSP);
        if ((reg_rd(dwc, DWC2_OFF_DSTS) & DWC2_DSTS_SUSPSTS) != 0u) {
            nyausb_event_t ev;
            reg_clear(dwc, DWC2_OFF_GINTMSK, DWC2_GINT_USBSUSP);
            memset(&ev, 0, sizeof(ev));
            ev.type = NYAUSB_EVENT_SUSPEND;
            queue_push_isr(dwc, &ev, false);
        }
    }

    if ((active & DWC2_GINT_WKUPINT) != 0u) {
        nyausb_event_t ev;
        reg_wr(dwc, DWC2_OFF_GINTSTS, DWC2_GINT_WKUPINT);
        reg_set(dwc, DWC2_OFF_GINTMSK, DWC2_GINT_USBSUSP);
        memset(&ev, 0, sizeof(ev));
        ev.type = NYAUSB_EVENT_RESUME;
        queue_push_isr(dwc, &ev, false);
    }

    if ((active & DWC2_GINT_SOF) != 0u) {
        nyausb_event_t ev;
        uint32_t dsts;
        reg_wr(dwc, DWC2_OFF_GINTSTS, DWC2_GINT_SOF);
        dsts = reg_rd(dwc, DWC2_OFF_DSTS);
        memset(&ev, 0, sizeof(ev));
        ev.type = NYAUSB_EVENT_SOF;
        ev.u.sof.frame =
            (uint16_t)((dsts & DWC2_DSTS_SOFFN_MASK) >> DWC2_DSTS_SOFFN_SHIFT);
        queue_push_isr(dwc, &ev, true);
    }

    if ((active & DWC2_GINT_OTGINT) != 0u) {
        reg_wr(dwc, DWC2_OFF_GOTGINT, reg_rd(dwc, DWC2_OFF_GOTGINT));
    }

    if ((active & DWC2_GINT_IEPINT) != 0u) {
        dwc->dbg_iep_count++;
        handle_in_irq_isr(dwc);
    }

    if ((reg_rd(dwc, DWC2_OFF_GINTSTS) & DWC2_GINT_RXFLVL) != 0u) {
        dwc->dbg_rxflvl_count++;
        handle_rxflvl_isr(dwc);
    }
}

/* ------------------------------------------------------------------------- */
/* Backend operations                                                        */
/* ------------------------------------------------------------------------- */

static void hw_disconnect(nyausb_dwc2_t *dwc)
{
    reg_set(dwc, DWC2_OFF_DCTL, DWC2_DCTL_SDIS);
    if (dwc->port.hw_connect != NULL) {
        dwc->port.hw_connect(dwc->port.ctx, false);
    }
}

static void hw_connect(nyausb_dwc2_t *dwc)
{
    if (dwc->port.hw_connect != NULL) {
        dwc->port.hw_connect(dwc->port.ctx, true);
    }
    reg_clear(dwc, DWC2_OFF_DCTL, DWC2_DCTL_SDIS);
}

static nyausb_status_t op_init(void *ctx)
{
    nyausb_dwc2_t *dwc = (nyausb_dwc2_t *)ctx;
    nyausb_status_t status;
    uint32_t gusb;
    uint32_t gahb;
    uint32_t v;
    uint8_t i;

    if (dwc->initialized != 0u) {
        return NYAUSB_OK;
    }
    if (dwc->port.base == 0u || dwc->port.hw_init == NULL ||
        dwc->port.hw_deinit == NULL || dwc->port.enter_critical == NULL ||
        dwc->port.exit_critical == NULL ||
        dwc->port.enter_critical_isr == NULL ||
        dwc->port.exit_critical_isr == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    dwc->ep0_max_packet = DWC2_EP0_MPS;

    status = dwc->port.hw_init(dwc->port.ctx);
    if (status != NYAUSB_OK) {
        return status;
    }

    /* Start disconnected. */
    hw_disconnect(dwc);

    /* Core initialization: slave mode, full-speed serial PHY. */
    reg_clear(dwc, DWC2_OFF_GAHBCFG, DWC2_GAHBCFG_GINT);
    reg_set(dwc, DWC2_OFF_GUSBCFG, DWC2_GUSBCFG_PHYSEL);

    core_reset(dwc);

    gusb = reg_rd(dwc, DWC2_OFF_GUSBCFG);
    gusb &= ~(DWC2_GUSBCFG_TRDT_MASK | DWC2_GUSBCFG_TOCAL_MASK);
    gusb |= ((uint32_t)(dwc->port.trdt != 0u ? dwc->port.trdt : 5u)
             << DWC2_GUSBCFG_TRDT_SHIFT);
    gusb |= (7u << 0);
    gusb |= DWC2_GUSBCFG_FDMOD;
    gusb &= ~DWC2_GUSBCFG_FHMOD;
    reg_wr(dwc, DWC2_OFF_GUSBCFG, gusb);

    reg_wr(dwc, DWC2_OFF_PCGCCTL, 0u);

    flush_tx_fifo(dwc, 0x10u);
    flush_rx_fifo(dwc);
    reg_wr(dwc, DWC2_OFF_GINTSTS, 0xFFFFFFFFu);
    reg_wr(dwc, DWC2_OFF_GOTGINT, 0xFFFFFFFFu);
    reg_wr(dwc, DWC2_OFF_GINTMSK, 0u);

    status = fifo_config(dwc);
    if (status != NYAUSB_OK) {
        dwc->port.hw_deinit(dwc->port.ctx);
        return status;
    }

    /* Force device mode and fake VBUS valid (bus-powered device). */
    v = reg_rd(dwc, DWC2_OFF_GOTGCTL);
    v &= ~DWC2_GOTGCTL_AVALOEN;
    v |= DWC2_GOTGCTL_BVALOEN | DWC2_GOTGCTL_BVALOVAL;
    reg_wr(dwc, DWC2_OFF_GOTGCTL, v);

    reg_wr(dwc, DWC2_OFF_DCFG,
           (3u << 0) | DWC2_DCFG_NZLSOHSK); /* full speed, addr 0 */

    reg_set(dwc, DWC2_OFF_DCTL, DWC2_DCTL_SDIS);

    reg_wr(dwc, DWC2_OFF_DIEPMSK, DWC2_EPINT_XFRC);
    reg_wr(dwc, DWC2_OFF_DOEPMSK, DWC2_EPINT_XFRC | DWC2_EPINT_SETUP);
    reg_wr(dwc, DWC2_OFF_DAINTMSK, 0u);

    for (i = 0u; i <= NYAUSB_DWC2_MAX_EPS; i++) {
        memset(&dwc->out_slots[i], 0, sizeof(dwc->out_slots[i]));
        memset(&dwc->in_slots[i], 0, sizeof(dwc->in_slots[i]));
        dwc->out_slots[i].addr = i;
        dwc->in_slots[i].addr = (uint8_t)(0x80u | i);
    }

    ep0_ctl_reset_in(dwc);
    ep0_arm_setup(dwc);
    daintmsk_set(dwc, 0u, true, true);
    daintmsk_set(dwc, 0u, false, true);

    v = DWC2_GINT_OTGINT | DWC2_GINT_USBRST | DWC2_GINT_ENUMDONE |
        DWC2_GINT_USBSUSP | DWC2_GINT_WKUPINT | DWC2_GINT_SOF |
        DWC2_GINT_IEPINT | DWC2_GINT_RXFLVL;
    reg_wr(dwc, DWC2_OFF_GINTMSK, v);

    gahb = reg_rd(dwc, DWC2_OFF_GAHBCFG);
    gahb |= DWC2_GAHBCFG_GINT;
    gahb &= ~(1u << 5); /* slave mode, no DMA */
    reg_wr(dwc, DWC2_OFF_GAHBCFG, gahb);

    dwc->initialized = 1u;
    dwc->connected = 0u;
    return NYAUSB_OK;
}

static void op_deinit(void *ctx)
{
    nyausb_dwc2_t *dwc = (nyausb_dwc2_t *)ctx;

    if (dwc->initialized == 0u) {
        return;
    }
    hw_disconnect(dwc);
    reg_clear(dwc, DWC2_OFF_GAHBCFG, DWC2_GAHBCFG_GINT);
    reg_wr(dwc, DWC2_OFF_DAINTMSK, 0u);
    reg_wr(dwc, DWC2_OFF_GINTMSK, 0u);
    core_reset(dwc);
    if (dwc->port.hw_deinit != NULL) {
        dwc->port.hw_deinit(dwc->port.ctx);
    }
    dwc->initialized = 0u;
    dwc->connected = 0u;
}

static nyausb_status_t op_info(const void *ctx, nyausb_backend_info_t *info)
{
    const nyausb_dwc2_t *dwc = (const nyausb_dwc2_t *)ctx;

    if (info == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    info->caps = NYAUSB_BACKEND_CAP_FULL_SPEED | NYAUSB_BACKEND_CAP_ISO;
    info->ep0_max_packet = dwc->ep0_max_packet;
    return NYAUSB_OK;
}

static nyausb_status_t op_set_connected(void *ctx, bool connected)
{
    nyausb_dwc2_t *dwc = (nyausb_dwc2_t *)ctx;

    if (dwc->initialized == 0u) {
        return NYAUSB_ERR_STATE;
    }
    if (connected) {
        hw_connect(dwc);
    } else {
        hw_disconnect(dwc);
    }
    dwc->connected = connected ? 1u : 0u;
    return NYAUSB_OK;
}

static bool op_poll_event(void *ctx, nyausb_event_t *event)
{
    nyausb_dwc2_t *dwc = (nyausb_dwc2_t *)ctx;
    bool have = false;

    dwc->port.enter_critical(dwc->port.ctx);
    if (dwc->event_count > 0u) {
        *event = dwc->events[dwc->event_tail];
        dwc->event_tail =
            (uint8_t)((dwc->event_tail + 1u) % NYAUSB_DWC2_EVENT_QUEUE_SIZE);
        dwc->event_count--;
        have = true;
    }
    dwc->port.exit_critical(dwc->port.ctx);
    return have;
}

static nyausb_status_t op_ep_reserve(void *ctx, const nyausb_ep_spec_t *spec,
                                     uint8_t *addr)
{
    nyausb_dwc2_t *dwc = (nyausb_dwc2_t *)ctx;
    bool is_in;
    nyausb_dwc2_ep_slot_t *slots;
    uint8_t num;

    if (spec == NULL || addr == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (spec->direction != NYAUSB_EP_DIR_IN &&
        spec->direction != NYAUSB_EP_DIR_OUT) {
        return NYAUSB_ERR_INVALID;
    }
    if (spec->type == NYAUSB_EP_TYPE_ISO) {
        if (spec->max_packet == 0u || spec->max_packet > 1023u ||
            spec->interval == 0u) {
            return NYAUSB_ERR_INVALID;
        }
    } else if (spec->type == NYAUSB_EP_TYPE_BULK ||
               spec->type == NYAUSB_EP_TYPE_INTERRUPT) {
        if (spec->max_packet == 0u || spec->max_packet > 64u) {
            return NYAUSB_ERR_INVALID;
        }
    } else {
        return NYAUSB_ERR_INVALID;
    }
    is_in = (spec->direction == NYAUSB_EP_DIR_IN);
    slots = is_in ? dwc->in_slots : dwc->out_slots;
    for (num = 1u; num <= NYAUSB_DWC2_MAX_EPS; num++) {
        if (slots[num].used == 0u) {
            memset(&slots[num], 0, sizeof(slots[num]));
            slots[num].used = 1u;
            slots[num].spec = *spec;
            slots[num].addr = is_in ? (uint8_t)(0x80u | num) : num;
            *addr = slots[num].addr;
            return NYAUSB_OK;
        }
    }
    return NYAUSB_ERR_NO_MEMORY;
}

static void op_ep_release(void *ctx, uint8_t addr)
{
    nyausb_dwc2_t *dwc = (nyausb_dwc2_t *)ctx;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);
    bool is_in = NYAUSB_EP_ADDR_IS_IN(addr);

    if (num == 0u || num > NYAUSB_DWC2_MAX_EPS) {
        return;
    }
    if (is_in) {
        memset(&dwc->in_slots[num], 0, sizeof(dwc->in_slots[num]));
    } else {
        memset(&dwc->out_slots[num], 0, sizeof(dwc->out_slots[num]));
    }
}

static nyausb_status_t op_ep_enable(void *ctx, uint8_t addr)
{
    nyausb_dwc2_t *dwc = (nyausb_dwc2_t *)ctx;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);
    bool is_in = NYAUSB_EP_ADDR_IS_IN(addr);
    nyausb_dwc2_ep_slot_t *slot;

    if (num == 0u || num > NYAUSB_DWC2_MAX_EPS) {
        return NYAUSB_ERR_NOT_FOUND;
    }
    slot = is_in ? &dwc->in_slots[num] : &dwc->out_slots[num];
    if (slot->used == 0u) {
        return NYAUSB_ERR_NOT_FOUND;
    }
    slot->enabled = 1u;
    slot->busy = 0u;
    slot->stalled = 0u;
    slot->zlp_stage = 0u;
    slot->reset_toggle = (slot->spec.type == NYAUSB_EP_TYPE_ISO) ? 0u : 1u;
    if (is_in) {
        reg_wr(dwc, DWC2_OFF_DIEPCTL(num),
               in_ctl_make(&slot->spec, num, slot->reset_toggle != 0u, false));
        reg_wr(dwc, DWC2_OFF_DIEPINT(num),
               reg_rd(dwc, DWC2_OFF_DIEPINT(num)));
    } else {
        reg_wr(dwc, DWC2_OFF_DOEPCTL(num),
               out_ctl_make(&slot->spec, slot->reset_toggle != 0u, false));
        reg_wr(dwc, DWC2_OFF_DOEPINT(num),
               reg_rd(dwc, DWC2_OFF_DOEPINT(num)));
    }
    daintmsk_set(dwc, num, is_in, true);
    return NYAUSB_OK;
}

static void op_ep_disable(void *ctx, uint8_t addr)
{
    nyausb_dwc2_t *dwc = (nyausb_dwc2_t *)ctx;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);
    bool is_in = NYAUSB_EP_ADDR_IS_IN(addr);
    nyausb_dwc2_ep_slot_t *slot;

    if (num == 0u || num > NYAUSB_DWC2_MAX_EPS) {
        return;
    }
    slot = is_in ? &dwc->in_slots[num] : &dwc->out_slots[num];
    ep_disable_hw(dwc, num, is_in, false);
    daintmsk_set(dwc, num, is_in, false);
    slot->busy = 0u;
    slot->enabled = 0u;
    slot->stalled = 0u;
    slot->zlp_stage = 0u;
}

static nyausb_status_t op_ep_set_stall(void *ctx, uint8_t addr, bool stall)
{
    nyausb_dwc2_t *dwc = (nyausb_dwc2_t *)ctx;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);
    bool is_in = NYAUSB_EP_ADDR_IS_IN(addr);
    nyausb_dwc2_ep_slot_t *slot;

    if (num == 0u || num > NYAUSB_DWC2_MAX_EPS) {
        return NYAUSB_ERR_NOT_FOUND;
    }
    slot = is_in ? &dwc->in_slots[num] : &dwc->out_slots[num];
    if (slot->used == 0u) {
        return NYAUSB_ERR_NOT_FOUND;
    }
    if (stall) {
        ep_disable_hw(dwc, num, is_in, true);
        slot->busy = 0u;
        slot->zlp_stage = 0u;
        slot->stalled = 1u;
    } else {
        uint32_t off = is_in ? DWC2_OFF_DIEPCTL(num) : DWC2_OFF_DOEPCTL(num);
        uint32_t c = reg_rd(dwc, off);
        if (slot->spec.type == NYAUSB_EP_TYPE_ISO) {
            c &= ~DWC2_EPCTL_STALL;
            slot->reset_toggle = 0u;
        } else {
            c &= ~(DWC2_EPCTL_STALL | DWC2_EPCTL_SD0PID);
            c |= DWC2_EPCTL_SD0PID;
            slot->reset_toggle = 1u;
        }
        reg_wr(dwc, off, c);
        slot->stalled = 0u;
    }
    return NYAUSB_OK;
}

static nyausb_status_t op_ep_start_xfer(void *ctx, uint8_t addr, void *buf,
                                        uint16_t len, uint32_t flags)
{
    nyausb_dwc2_t *dwc = (nyausb_dwc2_t *)ctx;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);
    bool is_in = NYAUSB_EP_ADDR_IS_IN(addr);
    nyausb_dwc2_ep_slot_t *slot;

    if (num == 0u || num > NYAUSB_DWC2_MAX_EPS) {
        return NYAUSB_ERR_NOT_FOUND;
    }
    slot = is_in ? &dwc->in_slots[num] : &dwc->out_slots[num];
    if (slot->used == 0u || slot->enabled == 0u) {
        return NYAUSB_ERR_STATE;
    }
    if (slot->busy != 0u) {
        return NYAUSB_ERR_BUSY;
    }
    if (slot->stalled != 0u) {
        return NYAUSB_ERR_STATE;
    }
    if (len > 0u && buf == NULL) {
        return NYAUSB_ERR_INVALID;
    }

    if (is_in) {
        uint16_t mps = slot->spec.max_packet;
        uint32_t c;
        if (len > mps) {
            return NYAUSB_ERR_UNSUPPORTED;
        }
        slot->in_buf = (const uint8_t *)buf;
        slot->xfer_len = len;
        slot->actual = len;
        slot->zlp_stage = 0u;
        slot->busy = 1u;

        if (slot->spec.type == NYAUSB_EP_TYPE_ISO) {
            uint16_t frame = (uint16_t)(
                (reg_rd(dwc, DWC2_OFF_DSTS) & DWC2_DSTS_SOFFN_MASK) >>
                DWC2_DSTS_SOFFN_SHIFT);
            /*
             * Isochronous IN needs Multi Count = 1 for one transaction per
             * frame (full speed) in addition to PKTCNT = 1.
             */
            reg_wr(dwc, DWC2_OFF_DIEPTSIZ(num),
                   DWC2_TSIZ_MC_ONE |
                   (1u << DWC2_TSIZ_PKTCNT_SHIFT) |
                   ((uint32_t)len & DWC2_TSIZ_XFERSIZE_MASK));
            c = in_ctl_make(&slot->spec, num, false, false);
            /* ISO uses the parity bit for the frame of the next packet. */
            if (((frame + 1u) & 1u) == 0u) {
                c |= DWC2_EPCTL_SD0PID;    /* even frame */
            } else {
                c |= DWC2_EPCTL_SETODDFR;  /* odd frame */
            }
            c |= DWC2_EPCTL_CNAK | DWC2_EPCTL_EPENA;
            reg_wr(dwc, DWC2_OFF_DIEPCTL(num), c);
            /* Slave mode: load the TX FIFO after the endpoint is enabled. */
            if (len > 0u) {
                fifo_write(dwc, num, slot->in_buf, len);
            }
        } else {
            slot->zlp_stage =
                ((flags & NYAUSB_XFER_ZLP) != 0u && len > 0u) ? 1u : 0u;
            reg_wr(dwc, DWC2_OFF_DIEPTSIZ(num),
                   (1u << DWC2_TSIZ_PKTCNT_SHIFT) |
                   ((uint32_t)len & DWC2_TSIZ_XFERSIZE_MASK));
            c = in_ctl_make(&slot->spec, num, slot->reset_toggle != 0u, true);
            reg_wr(dwc, DWC2_OFF_DIEPCTL(num), c);
            slot->reset_toggle = 0u;
            if (len > 0u) {
                fifo_write(dwc, num, slot->in_buf, len);
            }
        }
    } else {
        uint16_t mps = slot->spec.max_packet;
        uint32_t packets;
        uint32_t c;
        packets = (len == 0u) ? 1u : ((uint32_t)len + mps - 1u) / mps;
        if (packets > 1023u) {
            return NYAUSB_ERR_UNSUPPORTED;
        }
        slot->out_buf = (uint8_t *)buf;
        slot->xfer_len = len;
        slot->actual = 0u;
        slot->busy = 1u;

        reg_wr(dwc, DWC2_OFF_DOEPTSIZ(num),
               (packets << DWC2_TSIZ_PKTCNT_SHIFT) |
               ((uint32_t)len & DWC2_TSIZ_XFERSIZE_MASK));
        if (slot->spec.type == NYAUSB_EP_TYPE_ISO) {
            uint16_t frame = (uint16_t)(
                (reg_rd(dwc, DWC2_OFF_DSTS) & DWC2_DSTS_SOFFN_MASK) >>
                DWC2_DSTS_SOFFN_SHIFT);
            c = out_ctl_make(&slot->spec, false, false);
            /* Same next-frame parity selection as for isochronous IN. */
            if (((frame + 1u) & 1u) == 0u) {
                c |= DWC2_EPCTL_SD0PID;    /* even frame */
            } else {
                c |= DWC2_EPCTL_SETODDFR;  /* odd frame */
            }
            c |= DWC2_EPCTL_CNAK | DWC2_EPCTL_EPENA;
            reg_wr(dwc, DWC2_OFF_DOEPCTL(num), c);
        } else {
            c = out_ctl_make(&slot->spec, slot->reset_toggle != 0u, true);
            reg_wr(dwc, DWC2_OFF_DOEPCTL(num), c);
        }
        slot->reset_toggle = 0u;
    }
    return NYAUSB_OK;
}

static nyausb_status_t op_ep0_send_packet(void *ctx, const void *data,
                                          uint8_t len)
{
    nyausb_dwc2_t *dwc = (nyausb_dwc2_t *)ctx;

    if (len > DWC2_EP0_MPS) {
        return NYAUSB_ERR_INVALID;
    }
    dwc->ep0_in_kind = EP0_IN_DATA;
    ep0_arm_in(dwc, (const uint8_t *)data, len);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep0_recv_packet(void *ctx, void *buf,
                                          uint8_t max_len)
{
    nyausb_dwc2_t *dwc = (nyausb_dwc2_t *)ctx;

    if (max_len > DWC2_EP0_MPS) {
        max_len = DWC2_EP0_MPS;
    }
    dwc->ep0_out_buf = (uint8_t *)buf;
    dwc->ep0_out_max = max_len;
    dwc->ep0_out_actual = 0u;
    dwc->ep0_out_kind = EP0_OUT_DATA;
    ep0_arm_out(dwc, max_len);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep0_status_in(void *ctx)
{
    nyausb_dwc2_t *dwc = (nyausb_dwc2_t *)ctx;

    dwc->ep0_in_kind = EP0_IN_STATUS;
    ep0_arm_in(dwc, NULL, 0u);
    return NYAUSB_OK;
}

static nyausb_status_t op_ep0_status_out(void *ctx)
{
    nyausb_dwc2_t *dwc = (nyausb_dwc2_t *)ctx;

    dwc->ep0_out_buf = NULL;
    dwc->ep0_out_max = 0u;
    dwc->ep0_out_actual = 0u;
    dwc->ep0_out_kind = EP0_OUT_STATUS;
    ep0_arm_out(dwc, 0u);
    return NYAUSB_OK;
}

static void op_ep0_stall(void *ctx)
{
    nyausb_dwc2_t *dwc = (nyausb_dwc2_t *)ctx;

    reg_set(dwc, DWC2_OFF_DIEPCTL(0u), DWC2_EPCTL_STALL);
    reg_wr(dwc, DWC2_OFF_DOEPTSIZ(0u), DWC2_TSIZ0_SUPCNT_MASK);
    reg_wr(dwc, DWC2_OFF_DOEPCTL(0u),
           DWC2_EPCTL_USBAEP | DWC2_EPCTL_STALL | DWC2_EPCTL_EPENA);
    dwc->dbg_ep0_arm_setup_count++;
    dwc->ep0_in_kind = EP0_IN_NONE;
    dwc->ep0_out_kind = EP0_OUT_NONE;
}

static void op_set_address(void *ctx, uint8_t addr)
{
    nyausb_dwc2_t *dwc = (nyausb_dwc2_t *)ctx;
    uint32_t v = reg_rd(dwc, DWC2_OFF_DCFG);
    v = (v & ~DWC2_DCFG_DAD_MASK) |
        (((uint32_t)addr & 0x7Fu) << DWC2_DCFG_DAD_SHIFT);
    reg_wr(dwc, DWC2_OFF_DCFG, v);
}

static void op_set_address_prepare(void *ctx, uint8_t addr)
{
    op_set_address(ctx, addr);
}

static const nyausb_backend_ops_t g_dwc2_ops = {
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

nyausb_backend_t nyausb_dwc2_backend(nyausb_dwc2_t *dwc)
{
    nyausb_backend_t backend;

    backend.ops = &g_dwc2_ops;
    backend.ctx = dwc;
    return backend;
}

void nyausb_dwc2_get_debug(const nyausb_dwc2_t *dwc, nyausb_dwc2_debug_t *out)
{
    if (dwc == NULL || out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->isr_count = dwc->dbg_isr_count;
    out->reset_count = dwc->dbg_reset_count;
    out->setup_count = dwc->dbg_setup_count;
    out->ep0_in_done = dwc->dbg_ep0_in_done;
    out->ep0_out_done = dwc->dbg_ep0_out_done;
    out->ep0_status_done = dwc->dbg_ep0_status_done;
    out->iep_count = dwc->dbg_iep_count;
    out->rxflvl_count = dwc->dbg_rxflvl_count;
    out->event_overflow = dwc->event_overflow;
    out->ep0_arm_setup_count = dwc->dbg_ep0_arm_setup_count;
    out->ep0_arm_out_count = dwc->dbg_ep0_arm_out_count;
    out->ep0_rx_data_count = dwc->dbg_ep0_rx_data_count;
    out->ep0_rx_complete_count = dwc->dbg_ep0_rx_complete_count;

    out->gintsts = reg_rd(dwc, DWC2_OFF_GINTSTS);
    out->gintmsk = reg_rd(dwc, DWC2_OFF_GINTMSK);
    out->dsts = reg_rd(dwc, DWC2_OFF_DSTS);
    out->dctl = reg_rd(dwc, DWC2_OFF_DCTL);
    out->dcfg = reg_rd(dwc, DWC2_OFF_DCFG);
    out->doepctl0 = reg_rd(dwc, DWC2_OFF_DOEPCTL(0u));
    out->doepint0 = reg_rd(dwc, DWC2_OFF_DOEPINT(0u));
    out->doeptsiz0 = reg_rd(dwc, DWC2_OFF_DOEPTSIZ(0u));
    out->diepctl0 = reg_rd(dwc, DWC2_OFF_DIEPCTL(0u));
    out->diepint0 = reg_rd(dwc, DWC2_OFF_DIEPINT(0u));
    out->daint = reg_rd(dwc, DWC2_OFF_DAINT);
    out->daintmsk = reg_rd(dwc, DWC2_OFF_DAINTMSK);
    out->doepctl1 = reg_rd(dwc, DWC2_OFF_DOEPCTL(1u));
    out->doepint1 = reg_rd(dwc, DWC2_OFF_DOEPINT(1u));
    out->doeptsiz1 = reg_rd(dwc, DWC2_OFF_DOEPTSIZ(1u));
    out->diepctl1 = reg_rd(dwc, DWC2_OFF_DIEPCTL(1u));
    out->diepint1 = reg_rd(dwc, DWC2_OFF_DIEPINT(1u));
    out->grxfsiz = reg_rd(dwc, DWC2_OFF_GRXFSIZ);
    out->gnptxfsiz = reg_rd(dwc, DWC2_OFF_GNPTXFSIZ);
    out->gdfifocfg = reg_rd(dwc, DWC2_OFF_GDFIFOCFG);
    out->ep0_in_kind = dwc->ep0_in_kind;
    out->ep0_out_kind = dwc->ep0_out_kind;
    out->ep0_out_actual = dwc->ep0_out_actual;
    out->ep0_out_max = dwc->ep0_out_max;
    memcpy(out->last_setup, dwc->setup_tmp, 8u);
    {
        uint8_t i;
        for (i = 0u; i < 16u; i++) {
            out->rx_hist[i] = dwc->dbg_rx_hist[i];
        }
        out->rx_hist_idx = dwc->dbg_rx_hist_idx;
        memcpy(out->setup_hist, dwc->dbg_setup_hist, sizeof(out->setup_hist));
        out->setup_hist_idx = dwc->dbg_setup_hist_idx;
    }
}
