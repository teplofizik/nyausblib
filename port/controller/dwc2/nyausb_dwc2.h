/*
 * nyausb - portable Synopsys DWC2 device-controller core.
 *
 * Shared controller logic for DWC2-based USB OTG FS cores (ESP32-S3,
 * STM32F4, ...). SoC-specific code provides clocks, PHY, interrupt wiring,
 * critical sections and the DWC2 register base through nyausb_dwc2_port_t.
 *
 * The core uses raw register offsets and bit definitions (no vendor headers)
 * and works in slave mode without DMA.
 */
#ifndef NYAUSB_DWC2_H
#define NYAUSB_DWC2_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/nyausb.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NYAUSB_DWC2_MAX_EPS 4u
#define NYAUSB_DWC2_EVENT_QUEUE_SIZE 64u

/*
 * SoC port. Filled by the platform glue and passed to nyausb_dwc2_init().
 * All callbacks are optional unless noted.
 */
typedef struct nyausb_dwc2_port {
    void *ctx;
    uintptr_t base;             /* DWC2 register block base address */
    uint16_t fifo_total_words;  /* total DFIFO RAM in 32-bit words */
    uint16_t rx_fifo_words;     /* words reserved for the shared RX FIFO */
    uint16_t tx_fifo_words;     /* words per IN endpoint FIFO (EP0..IN4) */
    uint8_t trdt;               /* GUSBCFG.TRDT turnaround time (5 typical) */
    uint8_t has_gdfifocfg;      /* core implements GDFIFOCFG (DWC2 4.x) */

    /* Bring up clocks/PHY and install the controller ISR; must not depend on
     * the DWC2 core being initialized yet. */
    nyausb_status_t (*hw_init)(void *ctx);
    /* Tear down PHY/clocks and free the ISR. */
    void (*hw_deinit)(void *ctx);
    /* Drive PHY pull-up/pull-down for connect/disconnect. The common core
     * controls DCTL.sftdiscon itself. */
    void (*hw_connect)(void *ctx, bool connected);

    /* Critical sections protecting the software event queue. */
    void (*enter_critical)(void *ctx);
    void (*exit_critical)(void *ctx);
    void (*enter_critical_isr)(void *ctx);
    void (*exit_critical_isr)(void *ctx);
} nyausb_dwc2_port_t;

typedef struct nyausb_dwc2_ep_slot {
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
} nyausb_dwc2_ep_slot_t;

typedef struct nyausb_dwc2_debug {
    uint32_t isr_count;
    uint32_t reset_count;
    uint32_t setup_count;
    uint32_t ep0_in_done;
    uint32_t ep0_out_done;
    uint32_t ep0_status_done;
    uint32_t iep_count;
    uint32_t rxflvl_count;
    uint32_t event_overflow;
    uint32_t ep0_arm_setup_count;
    uint32_t ep0_arm_out_count;
    uint32_t ep0_rx_data_count;
    uint32_t ep0_rx_complete_count;
    uint32_t gintsts;
    uint32_t gintmsk;
    uint32_t dsts;
    uint32_t dctl;
    uint32_t dcfg;
    uint32_t doepctl0;
    uint32_t doepint0;
    uint32_t doeptsiz0;
    uint32_t diepctl0;
    uint32_t diepint0;
    uint32_t daint;
    uint32_t daintmsk;
    uint32_t doepctl1;
    uint32_t doepint1;
    uint32_t doeptsiz1;
    uint32_t diepctl1;
    uint32_t diepint1;
    uint32_t grxfsiz;
    uint32_t gnptxfsiz;
    uint32_t gdfifocfg;
    uint8_t ep0_in_kind;
    uint8_t ep0_out_kind;
    uint16_t ep0_out_actual;
    uint16_t ep0_out_max;
    uint8_t last_setup[8];
    uint32_t rx_hist[16];       /* (pktsts << 16) | (chnum << 12) | bcnt */
    uint8_t rx_hist_idx;
    uint8_t setup_hist[8][8];
    uint8_t setup_hist_idx;
} nyausb_dwc2_debug_t;

typedef struct nyausb_dwc2 {
    nyausb_dwc2_port_t port;
    uint8_t initialized;
    uint8_t connected;
    uint8_t ep0_max_packet;

    volatile uint8_t ep0_out_kind;
    volatile uint8_t ep0_in_kind;
    uint8_t *volatile ep0_out_buf;
    volatile uint16_t ep0_out_max;
    volatile uint16_t ep0_out_actual;
    uint8_t setup_tmp[8];

    nyausb_dwc2_ep_slot_t out_slots[NYAUSB_DWC2_MAX_EPS + 1u];
    nyausb_dwc2_ep_slot_t in_slots[NYAUSB_DWC2_MAX_EPS + 1u];

    nyausb_event_t events[NYAUSB_DWC2_EVENT_QUEUE_SIZE];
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
} nyausb_dwc2_t;

/*
 * Initialize the DWC2 controller object and its backend operations.
 * Returns a nyausb_backend_t whose context is `dwc`.
 */
nyausb_backend_t nyausb_dwc2_backend(nyausb_dwc2_t *dwc);

/* Called from the SoC interrupt handler. */
void nyausb_dwc2_isr(nyausb_dwc2_t *dwc);

/* Diagnostic snapshot (task context). */
void nyausb_dwc2_get_debug(const nyausb_dwc2_t *dwc, nyausb_dwc2_debug_t *out);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_DWC2_H */
