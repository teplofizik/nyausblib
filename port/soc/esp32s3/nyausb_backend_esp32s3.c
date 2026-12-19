/*
 * nyausb - ESP32-S3 backend (DWC2 USB OTG, full-speed device, slave mode).
 *
 * The ESP-IDF usb_phy driver handles the internal PHY, clocks and PHY pin
 * routing. The DWC2 controller is driven directly through the register
 * bitfields from soc/usb_dwc_struct.h. No DMA is used; all endpoint data goes
 * through the DWC2 FIFOs.
 *
 * Limitations of this initial port:
 *   - full speed only, no isochronous endpoints;
 *   - up to 4 IN + 4 OUT endpoints besides EP0 (DWC2 on ESP32-S3 has 5 IN
 *     FIFOs including EP0);
 *   - non-control IN transfers are limited to one packet (max_packet bytes);
 *     ZLP is supported as a second phase of the same transfer;
 *   - OUT transfers may span multiple packets.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_err.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "esp_private/usb_phy.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "soc/interrupts.h"
#include "soc/usb_dwc_struct.h"
#include "soc/usb_struct.h"
#include "soc/usb_wrap_struct.h"

#include "nyausb_backend_esp32s3.h"

#define DWC2_MAX_EP 4u
#define DWC2_EP0_MPS 64u
#define DWC2_EVENT_QUEUE_SIZE 64u

/*
 * ESP32-S3 DWC2 reports GHWCFG3.dfifodepth = 200 words (800 bytes).
 * Layout: RX FIFO + five 64-byte TX FIFOs (EP0, IN1..IN4) = 160 words.
 */
#define DWC2_RX_FIFO_WORDS 80u
#define DWC2_TX_FIFO_WORDS 16u
#define DWC2_TX_FIFO0_START DWC2_RX_FIFO_WORDS
#define DWC2_TX_FIFO_STRIDE DWC2_TX_FIFO_WORDS
#define DWC2_TX_FIFO1_START (DWC2_TX_FIFO0_START + DWC2_TX_FIFO_STRIDE)
#define DWC2_TX_FIFO2_START (DWC2_TX_FIFO1_START + DWC2_TX_FIFO_STRIDE)
#define DWC2_TX_FIFO3_START (DWC2_TX_FIFO2_START + DWC2_TX_FIFO_STRIDE)
#define DWC2_FIFO_TOTAL_WORDS 200u

/* RX FIFO packet status values (GRXSTSP.PKTSTS). */
#define DWC2_PKTSTS_GLOBAL_OUT_NAK 1u
#define DWC2_PKTSTS_RX_DATA 2u
#define DWC2_PKTSTS_RX_COMPLETE 3u
#define DWC2_PKTSTS_SETUP_DONE 4u
#define DWC2_PKTSTS_SETUP_RX 6u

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

typedef struct dwc2_ep_slot {
    uint8_t used;
    uint8_t enabled;
    uint8_t busy;
    uint8_t stalled;
    uint8_t zlp_stage;
    uint8_t reset_toggle;
    uint8_t addr;
    nyausb_ep_spec_t spec;
    uint16_t xfer_len;
    uint16_t actual;
    uint8_t *out_buf;
    const uint8_t *in_buf;
} dwc2_ep_slot_t;

typedef struct dwc2_state {
    usb_phy_handle_t phy;
    intr_handle_t intr;
    uint8_t initialized;
    uint8_t connected;
    uint8_t ep0_max_packet;

    /* EP0 state (written by task, read/updated by ISR). */
    volatile uint8_t ep0_out_kind;
    volatile uint8_t ep0_in_kind;
    uint8_t *volatile ep0_out_buf;
    volatile uint16_t ep0_out_max;
    volatile uint16_t ep0_out_actual;
    uint8_t setup_tmp[8];

    dwc2_ep_slot_t out_slots[DWC2_MAX_EP + 1u];
    dwc2_ep_slot_t in_slots[DWC2_MAX_EP + 1u];

    nyausb_event_t events[DWC2_EVENT_QUEUE_SIZE];
    volatile uint8_t event_head;
    volatile uint8_t event_tail;
    volatile uint8_t event_count;
    volatile uint32_t event_overflow;

    volatile uint32_t dbg_isr_count;
    volatile uint32_t dbg_reset_count;
    volatile uint32_t dbg_setup_count;
    volatile uint32_t dbg_ep0_in_done;
    volatile uint32_t dbg_ep0_out_done;
    volatile uint32_t dbg_ep0_status_done;
    volatile uint32_t dbg_iep_count;
    volatile uint32_t dbg_rxflvl_count;
    volatile uint32_t dbg_ep0_arm_setup_count;
    volatile uint32_t dbg_ep0_arm_out_count;
    volatile uint32_t dbg_ep0_rx_data_count;
    volatile uint32_t dbg_ep0_rx_complete_count;
    volatile uint32_t dbg_rx_hist[16];
    volatile uint8_t dbg_rx_hist_idx;
    uint8_t dbg_setup_hist[8][8];
    volatile uint8_t dbg_setup_hist_idx;
} dwc2_state_t;

static const char *TAG = "nyausb_dwc2";
static dwc2_state_t g_dwc;
static portMUX_TYPE g_lock = portMUX_INITIALIZER_UNLOCKED;

/* ------------------------------------------------------------------------- */
/* Event queue                                                               */
/* ------------------------------------------------------------------------- */

static void queue_push_isr(const nyausb_event_t *event, bool droppable)
{
    if (g_dwc.event_count >= DWC2_EVENT_QUEUE_SIZE) {
        if (!droppable) {
            g_dwc.event_overflow++;
        }
        return;
    }
    g_dwc.events[g_dwc.event_head] = *event;
    g_dwc.event_head =
        (uint8_t)((g_dwc.event_head + 1u) % DWC2_EVENT_QUEUE_SIZE);
    g_dwc.event_count++;
}

static void queue_push_task(const nyausb_event_t *event, bool droppable)
{
    portENTER_CRITICAL(&g_lock);
    queue_push_isr(event, droppable);
    portEXIT_CRITICAL(&g_lock);
}

static void event_reset_isr(void)
{
    nyausb_event_t ev;

    memset(&ev, 0, sizeof(ev));
    ev.type = NYAUSB_EVENT_RESET;
    portENTER_CRITICAL_ISR(&g_lock);
    g_dwc.event_head = 0u;
    g_dwc.event_tail = 0u;
    g_dwc.event_count = 0u;
    queue_push_isr(&ev, false);
    portEXIT_CRITICAL_ISR(&g_lock);
}

/* ------------------------------------------------------------------------- */
/* Low-level DWC2 helpers                                                    */
/* ------------------------------------------------------------------------- */

static void fifo_write(uint8_t epnum, const uint8_t *data, uint16_t len)
{
    volatile uint32_t *fifo = &USB0.fifo[epnum][0];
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

static void fifo_read(uint8_t *dst, uint16_t len)
{
    volatile uint32_t *fifo = &USB0.fifo[0][0];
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

static void fifo_drain(uint16_t len)
{
    fifo_read(NULL, len);
}

static void flush_tx_fifo(uint8_t fnum)
{
    uint32_t i;
    usb_dwc_grstctl_reg_t r = USB_DWC.grstctl_reg;
    r.txfnum = fnum;
    r.txfflsh = 1u;
    USB_DWC.grstctl_reg.val = r.val;
    for (i = 0u; i < 200000u; i++) {
        if (USB_DWC.grstctl_reg.txfflsh == 0u) {
            break;
        }
    }
}

static void flush_rx_fifo(void)
{
    uint32_t i;
    usb_dwc_grstctl_reg_t r = USB_DWC.grstctl_reg;
    r.rxfflsh = 1u;
    USB_DWC.grstctl_reg.val = r.val;
    for (i = 0u; i < 200000u; i++) {
        if (USB_DWC.grstctl_reg.rxfflsh == 0u) {
            break;
        }
    }
}

static void core_reset(void)
{
    uint32_t i;
    usb_dwc_grstctl_reg_t r;

    for (i = 0u; i < 200000u; i++) {
        if (USB_DWC.grstctl_reg.ahbidle != 0u) {
            break;
        }
    }
    r = USB_DWC.grstctl_reg;
    r.csftrst = 1u;
    USB_DWC.grstctl_reg.val = r.val;
    for (i = 0u; i < 200000u; i++) {
        if (USB_DWC.grstctl_reg.csftrst == 0u) {
            break;
        }
    }
    for (i = 0u; i < 200000u; i++) {
        if (USB_DWC.grstctl_reg.ahbidle != 0u) {
            break;
        }
    }
}

static void fifo_config(void)
{
    uint8_t i;

    USB_DWC.grxfsiz_reg.rxfdep = DWC2_RX_FIFO_WORDS;

    USB_DWC.gnptxfsiz_reg.val = 0u;
    USB_DWC.gnptxfsiz_reg.nptxfstaddr = DWC2_TX_FIFO0_START;
    USB_DWC.gnptxfsiz_reg.nptxfdep = DWC2_TX_FIFO_WORDS;

    USB_DWC.dieptxf_regs[0].val = 0u;
    USB_DWC.dieptxf_regs[0].inepntxfstaddr = DWC2_TX_FIFO1_START;
    USB_DWC.dieptxf_regs[0].inepntxfdep = DWC2_TX_FIFO_WORDS;
    USB_DWC.dieptxf_regs[1].val = 0u;
    USB_DWC.dieptxf_regs[1].inepntxfstaddr = DWC2_TX_FIFO2_START;
    USB_DWC.dieptxf_regs[1].inepntxfdep = DWC2_TX_FIFO_WORDS;
    USB_DWC.dieptxf_regs[2].val = 0u;
    USB_DWC.dieptxf_regs[2].inepntxfstaddr = DWC2_TX_FIFO3_START;
    USB_DWC.dieptxf_regs[2].inepntxfdep = DWC2_TX_FIFO_WORDS;
    USB_DWC.dieptxf_regs[3].val = 0u;
    USB_DWC.dieptxf_regs[3].inepntxfstaddr =
        (uint16_t)(DWC2_TX_FIFO3_START + DWC2_TX_FIFO_STRIDE);
    USB_DWC.dieptxf_regs[3].inepntxfdep = DWC2_TX_FIFO_WORDS;

    USB_DWC.gdfifocfg_reg.gdfifocfg = DWC2_FIFO_TOTAL_WORDS;
    USB_DWC.gdfifocfg_reg.epinfobaseaddr = DWC2_FIFO_TOTAL_WORDS;

    (void)i;
}

static void ep0_ctl_reset_in(void)
{
    usb_dwc_diepctl0_reg_t c;

    c.val = 0u;
    c.mps = 0u; /* 64 bytes */
    c.usbactep = 1u;
    c.eptype = 0u; /* control */
    c.txfnum = 0u;
    USB_DWC.diepctl0_reg.val = c.val;
}

static void ep0_arm_setup(void)
{
    usb_dwc_doeptsiz0_reg_t ts;
    usb_dwc_doepctl0_reg_t c;

    g_dwc.dbg_ep0_arm_setup_count++;
    /* Clear all pending EP0 OUT interrupt flags (W1C). */
    USB_DWC.doepint0_reg.val = USB_DWC.doepint0_reg.val;

    ts.val = 0u;
    ts.supcnt = 3u;
    USB_DWC.doeptsiz0_reg.val = ts.val;

    c.val = 0u;
    c.mps = 0u;
    c.usbactep = 1u;
    c.eptype = 0u;
    c.cnak = 1u;
    c.epena = 1u;
    USB_DWC.doepctl0_reg.val = c.val;
}

/* Keep EP0 OUT quiet while the next control stage is being prepared. */
static void ep0_out_dormant(void)
{
    usb_dwc_doeptsiz0_reg_t ts;
    usb_dwc_doepctl0_reg_t c;

    ts.val = 0u;
    USB_DWC.doeptsiz0_reg.val = ts.val;

    c.val = 0u;
    c.mps = 0u;
    c.usbactep = 1u;
    c.eptype = 0u;
    c.snak = 1u;
    USB_DWC.doepctl0_reg.val = c.val;
}

static void ep0_arm_out(uint16_t len)
{
    usb_dwc_doeptsiz0_reg_t ts;
    usb_dwc_doepctl0_reg_t c;

    g_dwc.dbg_ep0_arm_out_count++;
    ts.val = 0u;
    ts.xfersize = (uint32_t)(len & 0x7Fu);
    ts.pktcnt = 1u;
    USB_DWC.doeptsiz0_reg.val = ts.val;

    c.val = 0u;
    c.mps = 0u;
    c.usbactep = 1u;
    c.eptype = 0u;
    c.cnak = 1u;
    c.epena = 1u;
    USB_DWC.doepctl0_reg.val = c.val;
}

static void ep0_arm_in(const uint8_t *data, uint16_t len)
{
    usb_dwc_dieptsiz0_reg_t ts;
    usb_dwc_diepctl0_reg_t c;

    ts.val = 0u;
    ts.xfersize = (uint32_t)(len & 0x7Fu);
    ts.pktcnt = 1u;
    USB_DWC.dieptsiz0_reg.val = ts.val;

    c.val = 0u;
    c.mps = 0u;
    c.usbactep = 1u;
    c.eptype = 0u;
    c.txfnum = 0u;
    c.cnak = 1u;
    c.epena = 1u;
    USB_DWC.diepctl0_reg.val = c.val;

    if (len > 0u) {
        fifo_write(0u, data, len);
    }
}

static void ep0_in_abort(void)
{
    usb_dwc_diepctl0_reg_t c = USB_DWC.diepctl0_reg;
    uint32_t i;

    if (c.epena != 0u) {
        c.snak = 1u;
        USB_DWC.diepctl0_reg.val = c.val;
        for (i = 0u; i < 20000u; i++) {
            if (USB_DWC.diepint0_reg.inepnakeff != 0u) {
                break;
            }
        }
        c = USB_DWC.diepctl0_reg;
        c.epdis = 1u;
        USB_DWC.diepctl0_reg.val = c.val;
        for (i = 0u; i < 20000u; i++) {
            if (USB_DWC.diepint0_reg.epdisbld != 0u) {
                break;
            }
        }
    }
    USB_DWC.diepint0_reg.val = USB_DWC.diepint0_reg.val;
    flush_tx_fifo(0u);
    ep0_ctl_reset_in();
}

static inline usb_dwc_in_ep_regs_t *in_regs(uint8_t num)
{
    return &USB_DWC.in_eps[num - 1u];
}

static inline usb_dwc_out_ep_regs_t *out_regs(uint8_t num)
{
    return &USB_DWC.out_eps[num - 1u];
}

static void daintmsk_set(uint8_t num, bool is_in, bool enable)
{
    uint32_t bit = is_in ? (1u << num) : (1u << (16u + num));
    uint32_t mask = USB_DWC.daintmsk_reg.val;
    if (enable) {
        mask |= bit;
    } else {
        mask &= ~bit;
    }
    USB_DWC.daintmsk_reg.val = mask;
}

static usb_dwc_diepctl_reg_t in_ctl_make(uint8_t num,
                                         const nyausb_ep_spec_t *spec,
                                         bool reset_toggle, bool enable)
{
    usb_dwc_diepctl_reg_t c;

    c.val = 0u;
    c.mps = spec->max_packet;
    c.usbactep = 1u;
    c.eptype = spec->type;
    c.txfnum = num;
    if (reset_toggle) {
        c.setd0pid = 1u;
    }
    if (enable) {
        c.cnak = 1u;
        c.epena = 1u;
    }
    return c;
}

static usb_dwc_doepctl_reg_t out_ctl_make(uint8_t num,
                                          const nyausb_ep_spec_t *spec,
                                          bool reset_toggle, bool enable)
{
    usb_dwc_doepctl_reg_t c;

    (void)num;
    c.val = 0u;
    c.mps = spec->max_packet;
    c.usbactep = 1u;
    c.eptype = spec->type;
    if (reset_toggle) {
        c.setd0pid = 1u;
    }
    if (enable) {
        c.cnak = 1u;
        c.epena = 1u;
    }
    return c;
}

/*
 * Disable an endpoint at the hardware level. If stall is true the STALL bit
 * is left set. Does not send completion events.
 */
static void ep_disable_hw(uint8_t num, bool is_in, bool stall)
{
    uint32_t i;

    if (num == 0u) {
        return;
    }
    if (is_in) {
        usb_dwc_in_ep_regs_t *reg = in_regs(num);
        usb_dwc_diepctl_reg_t c = reg->diepctl_reg;
        if (c.epena == 0u) {
            c.snak = 1u;
            c.stall = stall ? 1u : 0u;
            if (!stall) {
                c.usbactep = 0u;
            }
            reg->diepctl_reg.val = c.val;
        } else {
            c.snak = 1u;
            reg->diepctl_reg.val = c.val;
            for (i = 0u; i < 20000u; i++) {
                if (reg->diepint_reg.inepnakeff != 0u) {
                    break;
                }
            }
            c = reg->diepctl_reg;
            c.epdis = 1u;
            c.stall = stall ? 1u : 0u;
            reg->diepctl_reg.val = c.val;
            for (i = 0u; i < 20000u; i++) {
                if (reg->diepint_reg.epdisbld != 0u) {
                    break;
                }
            }
            reg->diepint_reg.val = reg->diepint_reg.val;
        }
        flush_tx_fifo(num);
    } else {
        usb_dwc_out_ep_regs_t *reg = out_regs(num);
        usb_dwc_doepctl_reg_t c = reg->doepctl_reg;
        if (c.epena == 0u) {
            if (stall) {
                c.stall = 1u;
            } else {
                c.usbactep = 0u;
            }
            reg->doepctl_reg.val = c.val;
        } else {
            usb_dwc_dctl_reg_t dctl = USB_DWC.dctl_reg;
            dctl.sgoutnak = 1u;
            USB_DWC.dctl_reg.val = dctl.val;
            for (i = 0u; i < 20000u; i++) {
                if (USB_DWC.gintsts_reg.goutnakeff != 0u) {
                    break;
                }
            }
            c = reg->doepctl_reg;
            c.epdis = 1u;
            c.stall = stall ? 1u : 0u;
            reg->doepctl_reg.val = c.val;
            for (i = 0u; i < 20000u; i++) {
                if (reg->doepint_reg.epdisbld != 0u) {
                    break;
                }
            }
            reg->doepint_reg.val = reg->doepint_reg.val;
            dctl = USB_DWC.dctl_reg;
            dctl.cgoutnak = 1u;
            USB_DWC.dctl_reg.val = dctl.val;
            if (!stall) {
                c = reg->doepctl_reg;
                c.usbactep = 0u;
                reg->doepctl_reg.val = c.val;
            }
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Hardware connect / reset / init                                           */
/* ------------------------------------------------------------------------- */

static void hw_disconnect(void)
{
    usb_dwc_dctl_reg_t dctl = USB_DWC.dctl_reg;
    dctl.sftdiscon = 1u;
    USB_DWC.dctl_reg.val = dctl.val;
    USB_WRAP.otg_conf.pad_pull_override = 1u;
    USB_WRAP.otg_conf.dp_pullup = 0u;
    USB_WRAP.otg_conf.dm_pullup = 0u;
    USB_WRAP.otg_conf.dp_pulldown = 1u;
    USB_WRAP.otg_conf.dm_pulldown = 1u;
}

static void hw_connect(void)
{
    /* Full-speed device: D+ pull-up, no D-/D+ pull-downs. */
    USB_WRAP.otg_conf.pad_pull_override = 1u;
    USB_WRAP.otg_conf.dp_pullup = 1u;
    USB_WRAP.otg_conf.dm_pullup = 0u;
    USB_WRAP.otg_conf.dp_pulldown = 0u;
    USB_WRAP.otg_conf.dm_pulldown = 0u;
    {
        usb_dwc_dctl_reg_t dctl = USB_DWC.dctl_reg;
        dctl.sftdiscon = 0u;
        USB_DWC.dctl_reg.val = dctl.val;
    }
}

static void bus_reset_hw(void)
{
    uint8_t i;
    usb_dwc_dcfg_reg_t dcfg;
    usb_dwc_gintmsk_reg_t gmask;

    /* Drop all software transfer state. */
    for (i = 0u; i <= DWC2_MAX_EP; i++) {
        g_dwc.out_slots[i].busy = 0u;
        g_dwc.in_slots[i].busy = 0u;
        g_dwc.out_slots[i].stalled = 0u;
        g_dwc.in_slots[i].stalled = 0u;
        g_dwc.out_slots[i].zlp_stage = 0u;
        g_dwc.in_slots[i].zlp_stage = 0u;
    }
    g_dwc.ep0_out_kind = EP0_OUT_NONE;
    g_dwc.ep0_in_kind = EP0_IN_NONE;
    g_dwc.ep0_out_actual = 0u;

    flush_tx_fifo(0x10u); /* all TX FIFOs */
    flush_rx_fifo();
    fifo_config();

    dcfg = USB_DWC.dcfg_reg;
    dcfg.devaddr = 0u;
    USB_DWC.dcfg_reg.val = dcfg.val;

    /* EP0 ISR mask, common endpoint interrupt masks. */
    USB_DWC.daintmsk_reg.val = 0u;
    gmask = USB_DWC.gintmsk_reg;
    USB_DWC.diepmsk_reg.xfercomplmsk = 1u;
    USB_DWC.doepmsk_reg.xfercomplmsk = 1u;
    USB_DWC.doepmsk_reg.setupmsk = 1u;
    daintmsk_set(0u, true, true);
    daintmsk_set(0u, false, true);

    ep0_ctl_reset_in();
    ep0_arm_setup();

    gmask = USB_DWC.gintmsk_reg;
    gmask.otgintmsk = 1u;
    gmask.usbrstmsk = 1u;
    gmask.enumdonemsk = 1u;
    gmask.usbsuspmsk = 1u;
    gmask.wkupintmsk = 1u;
    gmask.sofmsk = 1u;
    gmask.iepintmsk = 1u;
    gmask.rxflvlmsk = 1u;
    USB_DWC.gintmsk_reg.val = gmask.val;
}

/* ------------------------------------------------------------------------- */
/* Interrupt handler                                                         */
/* ------------------------------------------------------------------------- */

static void handle_ep0_in_complete_isr(void)
{
    uint8_t kind = g_dwc.ep0_in_kind;
    nyausb_event_t ev;

    g_dwc.ep0_in_kind = EP0_IN_NONE;
    memset(&ev, 0, sizeof(ev));
    if (kind == EP0_IN_DATA) {
        g_dwc.dbg_ep0_in_done++;
        ev.type = NYAUSB_EVENT_EP0_TX_DONE;
    } else if (kind == EP0_IN_STATUS) {
        g_dwc.dbg_ep0_status_done++;
        /* The control transfer is complete: accept the next SETUP. */
        ep0_arm_setup();
        ev.type = NYAUSB_EVENT_EP0_STATUS_DONE;
    } else {
        return;
    }
    queue_push_isr(&ev, false);
}

static void handle_in_ep_complete_isr(uint8_t num)
{
    usb_dwc_in_ep_regs_t *reg = in_regs(num);
    dwc2_ep_slot_t *slot = &g_dwc.in_slots[num];
    nyausb_event_t ev;

    if (slot->used == 0u || slot->busy == 0u) {
        return;
    }
    if (slot->zlp_stage != 0u) {
        usb_dwc_dieptsiz_reg_t ts;
        usb_dwc_diepctl_reg_t c;

        slot->zlp_stage = 0u;
        ts.val = 0u;
        ts.pktcnt = 1u;
        reg->dieptsiz_reg.val = ts.val;
        c = in_ctl_make(num, &slot->spec, false, true);
        reg->diepctl_reg.val = c.val;
        return;
    }
    slot->busy = 0u;
    memset(&ev, 0, sizeof(ev));
    ev.type = NYAUSB_EVENT_EP_COMPLETE;
    ev.u.ep_complete.addr = (uint8_t)(0x80u | num);
    ev.u.ep_complete.status = NYAUSB_XFER_OK;
    ev.u.ep_complete.transferred = slot->actual;
    queue_push_isr(&ev, false);
}

static void handle_setup_done_isr(void)
{
    nyausb_event_t ev;

    /* Abort any in-flight EP0 IN data/status packet from the old transfer. */
    ep0_in_abort();
    g_dwc.ep0_in_kind = EP0_IN_NONE;
    g_dwc.ep0_out_kind = EP0_OUT_NONE;
    g_dwc.ep0_out_actual = 0u;

    /*
     * Hold EP0 OUT in NAK until the core arms the data or status stage.
     * Re-arming it for SETUP here would make DWC2 accept the host's OUT
     * data packet before the task has parsed this SETUP (and drop it).
     */
    USB_DWC.doepint0_reg.val = USB_DWC.doepint0_reg.val;
    ep0_out_dormant();

    g_dwc.dbg_setup_count++;
    {
        uint8_t hi = (uint8_t)(g_dwc.dbg_setup_hist_idx & 7u);
        memcpy(g_dwc.dbg_setup_hist[hi], g_dwc.setup_tmp, 8u);
        g_dwc.dbg_setup_hist_idx = (uint8_t)(hi + 1u);
    }
    memset(&ev, 0, sizeof(ev));
    ev.type = NYAUSB_EVENT_SETUP;
    memcpy(ev.u.setup.setup, g_dwc.setup_tmp, 8u);
    queue_push_isr(&ev, false);
}

static void handle_rx_data_isr(uint8_t num, uint16_t bcnt)
{
    uint16_t words = (uint16_t)((bcnt + 3u) >> 2);
    uint16_t opp;

    (void)words;
    if (num == 0u) {
        g_dwc.dbg_ep0_rx_data_count++;
        if (g_dwc.ep0_out_kind == EP0_OUT_DATA) {
            uint16_t max = g_dwc.ep0_out_max;
            uint16_t actual = g_dwc.ep0_out_actual;
            uint16_t remain = (actual < max) ? (uint16_t)(max - actual) : 0u;
            uint16_t copy = (bcnt < remain) ? bcnt : remain;
            if (copy > 0u && g_dwc.ep0_out_buf != NULL) {
                fifo_read(g_dwc.ep0_out_buf + actual, copy);
                g_dwc.ep0_out_actual = (uint16_t)(actual + copy);
            }
            if (bcnt > copy) {
                fifo_drain((uint16_t)(bcnt - copy));
            }
        } else {
            fifo_drain(bcnt);
        }
    } else if (num <= DWC2_MAX_EP) {
        dwc2_ep_slot_t *slot = &g_dwc.out_slots[num];
        if (slot->busy != 0u) {
            uint16_t remain =
                (slot->actual < slot->xfer_len)
                    ? (uint16_t)(slot->xfer_len - slot->actual)
                    : 0u;
            uint16_t copy = (bcnt < remain) ? bcnt : remain;
            if (copy > 0u && slot->out_buf != NULL) {
                fifo_read(slot->out_buf + slot->actual, copy);
                slot->actual = (uint16_t)(slot->actual + copy);
            }
            if (bcnt > copy) {
                fifo_drain((uint16_t)(bcnt - copy));
            }
        } else {
            fifo_drain(bcnt);
        }
    } else {
        fifo_drain(bcnt);
    }
    opp = num;
    (void)opp;
}

static void handle_rx_complete_isr(uint8_t num)
{
    nyausb_event_t ev;

    memset(&ev, 0, sizeof(ev));
    if (num == 0u) {
        g_dwc.dbg_ep0_rx_complete_count++;
        USB_DWC.doepint0_reg.val = USB_DWC.doepint0_reg.val;
        if (g_dwc.ep0_out_kind == EP0_OUT_DATA) {
            uint16_t actual = g_dwc.ep0_out_actual;
            g_dwc.ep0_out_kind = EP0_OUT_NONE;
            g_dwc.dbg_ep0_out_done++;
            /* Status IN follows; SETUP will be re-armed when it completes. */
            ev.type = NYAUSB_EVENT_EP0_RX_DONE;
            ev.u.ep0_rx.len = actual;
            queue_push_isr(&ev, false);
        } else if (g_dwc.ep0_out_kind == EP0_OUT_STATUS) {
            g_dwc.ep0_out_kind = EP0_OUT_NONE;
            g_dwc.dbg_ep0_status_done++;
            /* Status OUT completes a control IN transfer. */
            ep0_arm_setup();
            ev.type = NYAUSB_EVENT_EP0_STATUS_DONE;
            queue_push_isr(&ev, false);
        }
    } else if (num <= DWC2_MAX_EP) {
        dwc2_ep_slot_t *slot = &g_dwc.out_slots[num];
        usb_dwc_out_ep_regs_t *reg = out_regs(num);
        reg->doepint_reg.val = reg->doepint_reg.val;
        if (slot->used != 0u && slot->busy != 0u) {
            slot->busy = 0u;
            ev.type = NYAUSB_EVENT_EP_COMPLETE;
            ev.u.ep_complete.addr = num;
            ev.u.ep_complete.status = NYAUSB_XFER_OK;
            ev.u.ep_complete.transferred = slot->actual;
            queue_push_isr(&ev, false);
        }
    }
}

static void handle_rxflvl_isr(void)
{
    usb_dwc_gintmsk_reg_t gmask;
    uint32_t guard = 0u;

    gmask = USB_DWC.gintmsk_reg;
    gmask.rxflvlmsk = 0u;
    USB_DWC.gintmsk_reg.val = gmask.val;

    while (USB_DWC.gintsts_reg.rxflvl != 0u && guard < 1000u) {
        usb_dwc_grxstsp_reg_t st = USB_DWC.grxstsp_reg;
        uint8_t pktsts = (uint8_t)st.pktsts;
        uint8_t num = (uint8_t)st.chnum;
        uint16_t bcnt = (uint16_t)st.bcnt;
        guard++;

        {
            uint8_t hi = (uint8_t)(g_dwc.dbg_rx_hist_idx & 15u);
            g_dwc.dbg_rx_hist[hi] =
                ((uint32_t)pktsts << 16) |
                ((uint32_t)num << 12) |
                (uint32_t)(bcnt & 0x0FFFu);
            g_dwc.dbg_rx_hist_idx = (uint8_t)(hi + 1u);
        }

        switch (pktsts) {
        case DWC2_PKTSTS_SETUP_RX:
            fifo_read(g_dwc.setup_tmp, 8u);
            break;
        case DWC2_PKTSTS_SETUP_DONE:
            handle_setup_done_isr();
            break;
        case DWC2_PKTSTS_RX_DATA:
            handle_rx_data_isr(num, bcnt);
            break;
        case DWC2_PKTSTS_RX_COMPLETE:
            handle_rx_complete_isr(num);
            break;
        case DWC2_PKTSTS_GLOBAL_OUT_NAK:
        default:
            break;
        }
    }

    gmask = USB_DWC.gintmsk_reg;
    gmask.rxflvlmsk = 1u;
    USB_DWC.gintmsk_reg.val = gmask.val;
}

static void handle_in_irq_isr(void)
{
    uint32_t daint = USB_DWC.daint_reg.val;
    uint8_t num;

    for (num = 0u; num <= DWC2_MAX_EP; num++) {
        uint8_t xfer_compl = 0u;

        if ((daint & (1u << num)) == 0u) {
            continue;
        }
        if (num == 0u) {
            usb_dwc_diepint0_reg_t in = USB_DWC.diepint0_reg;
            xfer_compl = (uint8_t)in.xfercompl;
            USB_DWC.diepint0_reg.val = in.val;
            if (xfer_compl != 0u) {
                handle_ep0_in_complete_isr();
            }
        } else {
            usb_dwc_in_ep_regs_t *reg = in_regs(num);
            usb_dwc_diepint_reg_t in = reg->diepint_reg;
            xfer_compl = (uint8_t)in.xfercompl;
            reg->diepint_reg.val = in.val;
            if (xfer_compl != 0u) {
                handle_in_ep_complete_isr(num);
            }
        }
    }
}

static void IRAM_ATTR dwc2_isr(void *arg)
{
    usb_dwc_gintsts_reg_t gint;
    uint32_t active;
    uint32_t mask;

    (void)arg;
    g_dwc.dbg_isr_count++;
    gint = USB_DWC.gintsts_reg;
    mask = USB_DWC.gintmsk_reg.val;
    active = gint.val & mask;

    if ((active & (1u << 12)) != 0u) { /* USBRST */
        USB_DWC.gintsts_reg.val = (1u << 12);
        g_dwc.dbg_reset_count++;
        bus_reset_hw();
        event_reset_isr();
        return;
    }

    if ((active & (1u << 13)) != 0u) { /* ENUMDONE */
        usb_dwc_gintsts_reg_t clr;
        clr.val = 0u;
        clr.enumdone = 1u;
        clr.usbsusp = 1u;
        USB_DWC.gintsts_reg.val = clr.val;
        USB_DWC.gintmsk_reg.usbsuspmsk = 1u;
    }

    if ((active & (1u << 11)) != 0u) { /* USBSUSP */
        usb_dwc_gintsts_reg_t clr;
        clr.val = 0u;
        clr.usbsusp = 1u;
        USB_DWC.gintsts_reg.val = clr.val;
        if (USB_DWC.dsts_reg.suspsts != 0u) {
            USB_DWC.gintmsk_reg.usbsuspmsk = 0u;
            {
                nyausb_event_t ev;
                memset(&ev, 0, sizeof(ev));
                ev.type = NYAUSB_EVENT_SUSPEND;
                queue_push_isr(&ev, false);
            }
        }
    }

    if ((active & (1u << 31)) != 0u) { /* WKUPINT */
        usb_dwc_gintsts_reg_t clr;
        clr.val = 0u;
        clr.wkupint = 1u;
        USB_DWC.gintsts_reg.val = clr.val;
        USB_DWC.gintmsk_reg.usbsuspmsk = 1u;
        {
            nyausb_event_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.type = NYAUSB_EVENT_RESUME;
            queue_push_isr(&ev, false);
        }
    }

    if ((active & (1u << 3)) != 0u) { /* SOF */
        usb_dwc_gintsts_reg_t clr;
        nyausb_event_t ev;
        clr.val = 0u;
        clr.sof = 1u;
        USB_DWC.gintsts_reg.val = clr.val;
        memset(&ev, 0, sizeof(ev));
        ev.type = NYAUSB_EVENT_SOF;
        ev.u.sof.frame = (uint16_t)(USB_DWC.dsts_reg.soffn & 0x3FFFu);
        queue_push_isr(&ev, true);
    }

    if ((active & (1u << 2)) != 0u) { /* OTGINT */
        USB_DWC.gotgint_reg.val = USB_DWC.gotgint_reg.val;
    }

    if ((active & (1u << 18)) != 0u) { /* IEPINT */
        g_dwc.dbg_iep_count++;
        handle_in_irq_isr();
    }

    if (USB_DWC.gintsts_reg.rxflvl != 0u) {
        g_dwc.dbg_rxflvl_count++;
        handle_rxflvl_isr();
    }
}

/* ------------------------------------------------------------------------- */
/* Backend operations                                                        */
/* ------------------------------------------------------------------------- */

static nyausb_status_t dwc2_init(void *ctx)
{
    dwc2_state_t *st = (dwc2_state_t *)ctx;
    usb_phy_config_t phy_cfg;
    usb_phy_handle_t phy = NULL;
    esp_err_t err;
    uint8_t i;
    usb_dwc_gahbcfg_reg_t gahb;
    usb_dwc_gusbcfg_reg_t gusb;
    usb_dwc_dcfg_reg_t dcfg;
    usb_dwc_dctl_reg_t dctl;
    usb_dwc_gotgctl_reg_t gotg;

    if (st->initialized != 0u) {
        return NYAUSB_OK;
    }
    memset(st, 0, sizeof(*st));
    st->ep0_max_packet = DWC2_EP0_MPS;

    memset(&phy_cfg, 0, sizeof(phy_cfg));
    phy_cfg.controller = USB_PHY_CTRL_OTG;
    phy_cfg.target = USB_PHY_TARGET_INT;
    phy_cfg.otg_mode = USB_OTG_MODE_DEVICE;
    phy_cfg.otg_speed = USB_PHY_SPEED_UNDEFINED;
    err = usb_new_phy(&phy_cfg, &phy);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "usb_new_phy failed: %d", (int)err);
        return NYAUSB_ERR_IO;
    }
    st->phy = phy;

    /* Make sure we start disconnected. */
    hw_disconnect();

    /* Core initialization (slave mode, full-speed serial PHY). */
    gahb = USB_DWC.gahbcfg_reg;
    gahb.glbllntrmsk = 0u;
    gahb.dmaen = 0u;
    USB_DWC.gahbcfg_reg.val = gahb.val;

    gusb = USB_DWC.gusbcfg_reg;
    gusb.physel = 1u; /* FS serial transceiver */
    USB_DWC.gusbcfg_reg.val = gusb.val;

    core_reset();

    gusb = USB_DWC.gusbcfg_reg;
    gusb.usbtrdtim = 5u;
    gusb.toutcal = 7u;
    gusb.forcedevmode = 1u;
    gusb.forcehstmode = 0u;
    USB_DWC.gusbcfg_reg.val = gusb.val;

    USB_DWC.pcgcctl_reg.stoppclk = 0u;
    USB_DWC.pcgcctl_reg.gatehclk = 0u;
    USB_DWC.pcgcctl_reg.pwrclmp = 0u;
    USB_DWC.pcgcctl_reg.rstpdwnmodule = 0u;

    flush_tx_fifo(0x10u);
    flush_rx_fifo();
    USB_DWC.gintsts_reg.val = 0xFFFFFFFFu;
    USB_DWC.gotgint_reg.val = 0xFFFFFFFFu;
    USB_DWC.gintmsk_reg.val = 0u;

    fifo_config();

    /* Force device mode and fake VBUS valid (we are bus powered). */
    gotg = USB_DWC.gotgctl_reg;
    gotg.avalidoven = 0u;
    gotg.bvalidoven = 1u;
    gotg.bvalidovval = 1u;
    USB_DWC.gotgctl_reg.val = gotg.val;

    dcfg = USB_DWC.dcfg_reg;
    dcfg.val = 0u;
    dcfg.devspd = 3u; /* full speed */
    dcfg.nzstsouthshk = 1u;
    dcfg.devaddr = 0u;
    USB_DWC.dcfg_reg.val = dcfg.val;

    dctl = USB_DWC.dctl_reg;
    dctl.sftdiscon = 1u;
    USB_DWC.dctl_reg.val = dctl.val;

    USB_DWC.diepmsk_reg.val = 0u;
    USB_DWC.doepmsk_reg.val = 0u;
    USB_DWC.diepmsk_reg.xfercomplmsk = 1u;
    USB_DWC.doepmsk_reg.xfercomplmsk = 1u;
    USB_DWC.doepmsk_reg.setupmsk = 1u;
    USB_DWC.daintmsk_reg.val = 0u;

    for (i = 0u; i <= DWC2_MAX_EP; i++) {
        memset(&st->out_slots[i], 0, sizeof(st->out_slots[i]));
        memset(&st->in_slots[i], 0, sizeof(st->in_slots[i]));
        st->out_slots[i].addr = i;
        st->in_slots[i].addr = (uint8_t)(0x80u | i);
    }

    ep0_ctl_reset_in();
    ep0_arm_setup();
    daintmsk_set(0u, true, true);
    daintmsk_set(0u, false, true);
    USB_DWC.gintmsk_reg.val = 0u;
    USB_DWC.gintmsk_reg.otgintmsk = 1u;
    USB_DWC.gintmsk_reg.usbrstmsk = 1u;
    USB_DWC.gintmsk_reg.enumdonemsk = 1u;
    USB_DWC.gintmsk_reg.usbsuspmsk = 1u;
    USB_DWC.gintmsk_reg.wkupintmsk = 1u;
    USB_DWC.gintmsk_reg.sofmsk = 1u;
    USB_DWC.gintmsk_reg.iepintmsk = 1u;
    USB_DWC.gintmsk_reg.rxflvlmsk = 1u;

    err = esp_intr_alloc(ETS_USB_INTR_SOURCE, 0, dwc2_isr, NULL,
                         &st->intr);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_intr_alloc failed: %d", (int)err);
        (void)usb_del_phy(st->phy);
        st->phy = NULL;
        return NYAUSB_ERR_IO;
    }

    gahb = USB_DWC.gahbcfg_reg;
    gahb.glbllntrmsk = 1u;
    gahb.dmaen = 0u;
    USB_DWC.gahbcfg_reg.val = gahb.val;

    st->initialized = 1u;
    st->connected = 0u;
    ESP_LOGI(TAG, "DWC2 init: gsnpsid=%08lx ghwcfg2=%08lx ghwcfg3=%08lx "
                  "ghwcfg4=%08lx",
             (unsigned long)USB_DWC.gsnpsid_reg.val,
             (unsigned long)USB_DWC.ghwcfg2_reg.val,
             (unsigned long)USB_DWC.ghwcfg3_reg.val,
             (unsigned long)USB_DWC.ghwcfg4_reg.val);
    return NYAUSB_OK;
}

static void dwc2_deinit(void *ctx)
{
    dwc2_state_t *st = (dwc2_state_t *)ctx;
    usb_dwc_gahbcfg_reg_t gahb;

    if (st->initialized == 0u) {
        return;
    }
    hw_disconnect();
    gahb = USB_DWC.gahbcfg_reg;
    gahb.glbllntrmsk = 0u;
    USB_DWC.gahbcfg_reg.val = gahb.val;
    if (st->intr != NULL) {
        esp_intr_free(st->intr);
        st->intr = NULL;
    }
    USB_DWC.daintmsk_reg.val = 0u;
    USB_DWC.gintmsk_reg.val = 0u;
    core_reset();
    if (st->phy != NULL) {
        (void)usb_del_phy(st->phy);
        st->phy = NULL;
    }
    st->initialized = 0u;
    st->connected = 0u;
}

static nyausb_status_t dwc2_info(const void *ctx,
                                 nyausb_backend_info_t *info)
{
    const dwc2_state_t *st = (const dwc2_state_t *)ctx;

    if (info == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    info->caps = NYAUSB_BACKEND_CAP_FULL_SPEED;
    info->ep0_max_packet = st->ep0_max_packet;
    return NYAUSB_OK;
}

static nyausb_status_t dwc2_set_connected(void *ctx, bool connected)
{
    dwc2_state_t *st = (dwc2_state_t *)ctx;

    if (st->initialized == 0u) {
        return NYAUSB_ERR_STATE;
    }
    if (connected) {
        hw_connect();
    } else {
        hw_disconnect();
    }
    st->connected = connected ? 1u : 0u;
    return NYAUSB_OK;
}

static bool dwc2_poll_event(void *ctx, nyausb_event_t *event)
{
    dwc2_state_t *st = (dwc2_state_t *)ctx;
    bool have = false;

    portENTER_CRITICAL(&g_lock);
    if (st->event_count > 0u) {
        *event = st->events[st->event_tail];
        st->event_tail =
            (uint8_t)((st->event_tail + 1u) % DWC2_EVENT_QUEUE_SIZE);
        st->event_count--;
        have = true;
    }
    portEXIT_CRITICAL(&g_lock);
    return have;
}

static nyausb_status_t dwc2_ep_reserve(void *ctx,
                                       const nyausb_ep_spec_t *spec,
                                       uint8_t *addr)
{
    dwc2_state_t *st = (dwc2_state_t *)ctx;
    bool is_in;
    dwc2_ep_slot_t *slots;
    uint8_t num;

    if (spec == NULL || addr == NULL) {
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
    if (spec->max_packet == 0u || spec->max_packet > 64u) {
        return NYAUSB_ERR_INVALID;
    }
    is_in = (spec->direction == NYAUSB_EP_DIR_IN);
    slots = is_in ? st->in_slots : st->out_slots;
    for (num = 1u; num <= DWC2_MAX_EP; num++) {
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

static void dwc2_ep_release(void *ctx, uint8_t addr)
{
    dwc2_state_t *st = (dwc2_state_t *)ctx;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);
    bool is_in = NYAUSB_EP_ADDR_IS_IN(addr);

    if (num == 0u || num > DWC2_MAX_EP) {
        return;
    }
    if (is_in) {
        memset(&st->in_slots[num], 0, sizeof(st->in_slots[num]));
    } else {
        memset(&st->out_slots[num], 0, sizeof(st->out_slots[num]));
    }
}

static nyausb_status_t dwc2_ep_enable(void *ctx, uint8_t addr)
{
    dwc2_state_t *st = (dwc2_state_t *)ctx;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);
    bool is_in = NYAUSB_EP_ADDR_IS_IN(addr);
    dwc2_ep_slot_t *slot;

    if (num == 0u || num > DWC2_MAX_EP) {
        return NYAUSB_ERR_NOT_FOUND;
    }
    slot = is_in ? &st->in_slots[num] : &st->out_slots[num];
    if (slot->used == 0u) {
        return NYAUSB_ERR_NOT_FOUND;
    }
    slot->enabled = 1u;
    slot->busy = 0u;
    slot->stalled = 0u;
    slot->zlp_stage = 0u;
    slot->reset_toggle = 1u;
    if (is_in) {
        usb_dwc_diepctl_reg_t c =
            in_ctl_make(num, &slot->spec, true, false);
        in_regs(num)->diepctl_reg.val = c.val;
        in_regs(num)->diepint_reg.val = in_regs(num)->diepint_reg.val;
    } else {
        usb_dwc_doepctl_reg_t c =
            out_ctl_make(num, &slot->spec, true, false);
        out_regs(num)->doepctl_reg.val = c.val;
        out_regs(num)->doepint_reg.val = out_regs(num)->doepint_reg.val;
    }
    daintmsk_set(num, is_in, true);
    return NYAUSB_OK;
}

static void dwc2_ep_disable(void *ctx, uint8_t addr)
{
    dwc2_state_t *st = (dwc2_state_t *)ctx;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);
    bool is_in = NYAUSB_EP_ADDR_IS_IN(addr);
    dwc2_ep_slot_t *slot;

    if (num == 0u || num > DWC2_MAX_EP) {
        return;
    }
    slot = is_in ? &st->in_slots[num] : &st->out_slots[num];
    ep_disable_hw(num, is_in, false);
    daintmsk_set(num, is_in, false);
    slot->busy = 0u;
    slot->enabled = 0u;
    slot->stalled = 0u;
    slot->zlp_stage = 0u;
}

static nyausb_status_t dwc2_ep_set_stall(void *ctx, uint8_t addr,
                                         bool stall)
{
    dwc2_state_t *st = (dwc2_state_t *)ctx;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);
    bool is_in = NYAUSB_EP_ADDR_IS_IN(addr);
    dwc2_ep_slot_t *slot;

    if (num == 0u || num > DWC2_MAX_EP) {
        return NYAUSB_ERR_NOT_FOUND;
    }
    slot = is_in ? &st->in_slots[num] : &st->out_slots[num];
    if (slot->used == 0u) {
        return NYAUSB_ERR_NOT_FOUND;
    }
    if (stall) {
        ep_disable_hw(num, is_in, true);
        slot->busy = 0u;
        slot->zlp_stage = 0u;
        slot->stalled = 1u;
    } else {
        if (is_in) {
            usb_dwc_diepctl_reg_t c = in_regs(num)->diepctl_reg;
            c.stall = 0u;
            c.setd0pid = 1u;
            in_regs(num)->diepctl_reg.val = c.val;
        } else {
            usb_dwc_doepctl_reg_t c = out_regs(num)->doepctl_reg;
            c.stall = 0u;
            c.setd0pid = 1u;
            out_regs(num)->doepctl_reg.val = c.val;
        }
        slot->stalled = 0u;
        /* Reset data toggle on the next transfer we start. */
        slot->reset_toggle = 1u;
    }
    return NYAUSB_OK;
}

static nyausb_status_t dwc2_ep_start_xfer(void *ctx, uint8_t addr,
                                          void *buf, uint16_t len,
                                          uint32_t flags)
{
    dwc2_state_t *st = (dwc2_state_t *)ctx;
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);
    bool is_in = NYAUSB_EP_ADDR_IS_IN(addr);
    dwc2_ep_slot_t *slot;

    if (num == 0u || num > DWC2_MAX_EP) {
        return NYAUSB_ERR_NOT_FOUND;
    }
    slot = is_in ? &st->in_slots[num] : &st->out_slots[num];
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
        usb_dwc_in_ep_regs_t *reg = in_regs(num);
        usb_dwc_dieptsiz_reg_t ts;
        usb_dwc_diepctl_reg_t c;
        uint16_t mps = slot->spec.max_packet;

        if (len > mps) {
            /*
             * Initial port limitation: non-control IN transfers fit into
             * one packet. Functions in this repository send at most one
             * max-packet chunk per transfer.
             */
            return NYAUSB_ERR_UNSUPPORTED;
        }
        slot->in_buf = (const uint8_t *)buf;
        slot->xfer_len = len;
        slot->actual = len;
        slot->zlp_stage =
            ((flags & NYAUSB_XFER_ZLP) != 0u && len > 0u) ? 1u : 0u;
        slot->busy = 1u;

        ts.val = 0u;
        ts.xfersize = len;
        ts.pktcnt = 1u;
        reg->dieptsiz_reg.val = ts.val;

        c = in_ctl_make(num, &slot->spec, slot->reset_toggle != 0u, true);
        reg->diepctl_reg.val = c.val;
        slot->reset_toggle = 0u;
        if (len > 0u) {
            fifo_write(num, slot->in_buf, len);
        }
    } else {
        usb_dwc_out_ep_regs_t *reg = out_regs(num);
        usb_dwc_doeptsiz_reg_t ts;
        usb_dwc_doepctl_reg_t c;
        uint16_t mps = slot->spec.max_packet;
        uint32_t packets;

        packets = (len == 0u) ? 1u : ((uint32_t)len + mps - 1u) / mps;
        if (packets > 1023u) {
            return NYAUSB_ERR_UNSUPPORTED;
        }
        slot->out_buf = (uint8_t *)buf;
        slot->xfer_len = len;
        slot->actual = 0u;
        slot->busy = 1u;

        ts.val = 0u;
        ts.xfersize = len;
        ts.pktcnt = packets;
        reg->doeptsiz_reg.val = ts.val;

        c = out_ctl_make(num, &slot->spec, slot->reset_toggle != 0u, true);
        reg->doepctl_reg.val = c.val;
        slot->reset_toggle = 0u;
    }
    return NYAUSB_OK;
}

static nyausb_status_t dwc2_ep0_send_packet(void *ctx, const void *data,
                                            uint8_t len)
{
    dwc2_state_t *st = (dwc2_state_t *)ctx;

    if (len > DWC2_EP0_MPS) {
        return NYAUSB_ERR_INVALID;
    }
    st->ep0_in_kind = EP0_IN_DATA;
    ep0_arm_in((const uint8_t *)data, len);
    return NYAUSB_OK;
}

static nyausb_status_t dwc2_ep0_recv_packet(void *ctx, void *buf,
                                            uint8_t max_len)
{
    dwc2_state_t *st = (dwc2_state_t *)ctx;

    if (max_len > DWC2_EP0_MPS) {
        max_len = DWC2_EP0_MPS;
    }
    st->ep0_out_buf = (uint8_t *)buf;
    st->ep0_out_max = max_len;
    st->ep0_out_actual = 0u;
    st->ep0_out_kind = EP0_OUT_DATA;
    ep0_arm_out(max_len);
    return NYAUSB_OK;
}

static nyausb_status_t dwc2_ep0_status_in(void *ctx)
{
    dwc2_state_t *st = (dwc2_state_t *)ctx;

    st->ep0_in_kind = EP0_IN_STATUS;
    ep0_arm_in(NULL, 0u);
    return NYAUSB_OK;
}

static nyausb_status_t dwc2_ep0_status_out(void *ctx)
{
    dwc2_state_t *st = (dwc2_state_t *)ctx;

    st->ep0_out_buf = NULL;
    st->ep0_out_max = 0u;
    st->ep0_out_actual = 0u;
    st->ep0_out_kind = EP0_OUT_STATUS;
    ep0_arm_out(0u);
    return NYAUSB_OK;
}

static void dwc2_ep0_stall(void *ctx)
{
    dwc2_state_t *st = (dwc2_state_t *)ctx;
    usb_dwc_diepctl0_reg_t in = USB_DWC.diepctl0_reg;
    usb_dwc_doeptsiz0_reg_t ts;
    usb_dwc_doepctl0_reg_t out;

    in.stall = 1u;
    USB_DWC.diepctl0_reg.val = in.val;

    /*
     * Arm EP0 OUT for the next SETUP with STALL set. DWC2 clears the stall
     * automatically when the next SETUP arrives.
     */
    ts.val = 0u;
    ts.supcnt = 3u;
    USB_DWC.doeptsiz0_reg.val = ts.val;
    out.val = 0u;
    out.mps = 0u;
    out.usbactep = 1u;
    out.eptype = 0u;
    out.stall = 1u;
    out.epena = 1u;
    USB_DWC.doepctl0_reg.val = out.val;
    g_dwc.dbg_ep0_arm_setup_count++;

    st->ep0_in_kind = EP0_IN_NONE;
    st->ep0_out_kind = EP0_OUT_NONE;
}

static void dwc2_set_address(void *ctx, uint8_t addr)
{
    usb_dwc_dcfg_reg_t dcfg;

    (void)ctx;
    dcfg = USB_DWC.dcfg_reg;
    dcfg.devaddr = (uint32_t)(addr & 0x7Fu);
    USB_DWC.dcfg_reg.val = dcfg.val;
}

static void dwc2_set_address_prepare(void *ctx, uint8_t addr)
{
    /* DWC2 must already use the new address for the next transaction after
     * the status stage; latch it before the status packet is sent. */
    dwc2_set_address(ctx, addr);
}

static const nyausb_backend_ops_t g_dwc2_ops = {
    dwc2_init,
    dwc2_deinit,
    dwc2_info,
    dwc2_set_connected,
    dwc2_poll_event,
    dwc2_ep_reserve,
    dwc2_ep_release,
    dwc2_ep_enable,
    dwc2_ep_disable,
    dwc2_ep_set_stall,
    dwc2_ep_start_xfer,
    dwc2_ep0_send_packet,
    dwc2_ep0_recv_packet,
    dwc2_ep0_status_in,
    dwc2_ep0_status_out,
    dwc2_ep0_stall,
    dwc2_set_address,
    dwc2_set_address_prepare
};

nyausb_backend_t nyausb_backend_esp32s3(void)
{
    nyausb_backend_t backend;

    backend.ops = &g_dwc2_ops;
    backend.ctx = &g_dwc;
    return backend;
}

void nyausb_backend_esp32s3_get_debug(nyausb_backend_esp32s3_debug_t *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->isr_count = g_dwc.dbg_isr_count;
    out->reset_count = g_dwc.dbg_reset_count;
    out->setup_count = g_dwc.dbg_setup_count;
    out->ep0_in_done = g_dwc.dbg_ep0_in_done;
    out->ep0_out_done = g_dwc.dbg_ep0_out_done;
    out->ep0_status_done = g_dwc.dbg_ep0_status_done;
    out->iep_count = g_dwc.dbg_iep_count;
    out->rxflvl_count = g_dwc.dbg_rxflvl_count;
    out->event_overflow = g_dwc.event_overflow;
    out->ep0_arm_setup_count = g_dwc.dbg_ep0_arm_setup_count;
    out->ep0_arm_out_count = g_dwc.dbg_ep0_arm_out_count;
    out->ep0_rx_data_count = g_dwc.dbg_ep0_rx_data_count;
    out->ep0_rx_complete_count = g_dwc.dbg_ep0_rx_complete_count;

    out->gintsts = USB_DWC.gintsts_reg.val;
    out->gintmsk = USB_DWC.gintmsk_reg.val;
    out->dsts = USB_DWC.dsts_reg.val;
    out->dctl = USB_DWC.dctl_reg.val;
    out->dcfg = USB_DWC.dcfg_reg.val;
    out->doepctl0 = USB_DWC.doepctl0_reg.val;
    out->doepint0 = USB_DWC.doepint0_reg.val;
    out->doeptsiz0 = USB_DWC.doeptsiz0_reg.val;
    out->diepctl0 = USB_DWC.diepctl0_reg.val;
    out->diepint0 = USB_DWC.diepint0_reg.val;
    out->daint = USB_DWC.daint_reg.val;
    out->daintmsk = USB_DWC.daintmsk_reg.val;
    out->doepctl1 = USB_DWC.out_eps[0].doepctl_reg.val;
    out->doepint1 = USB_DWC.out_eps[0].doepint_reg.val;
    out->doeptsiz1 = USB_DWC.out_eps[0].doeptsiz_reg.val;
    out->diepctl1 = USB_DWC.in_eps[0].diepctl_reg.val;
    out->diepint1 = USB_DWC.in_eps[0].diepint_reg.val;
    out->grxfsiz = USB_DWC.grxfsiz_reg.val;
    out->gnptxfsiz = USB_DWC.gnptxfsiz_reg.val;
    out->gdfifocfg = USB_DWC.gdfifocfg_reg.val;
    out->ep0_in_kind = g_dwc.ep0_in_kind;
    out->ep0_out_kind = g_dwc.ep0_out_kind;
    out->ep0_out_actual = g_dwc.ep0_out_actual;
    out->ep0_out_max = g_dwc.ep0_out_max;
    memcpy(out->last_setup, g_dwc.setup_tmp, 8u);
    {
        uint8_t i;
        for (i = 0u; i < 16u; i++) {
            out->rx_hist[i] = g_dwc.dbg_rx_hist[i];
        }
        out->rx_hist_idx = g_dwc.dbg_rx_hist_idx;
        memcpy(out->setup_hist, g_dwc.dbg_setup_hist,
               sizeof(out->setup_hist));
        out->setup_hist_idx = g_dwc.dbg_setup_hist_idx;
    }
}
