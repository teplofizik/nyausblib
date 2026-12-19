/*
 * nyausb - ESP32-S3 backend (DWC2 USB OTG, full-speed device, slave mode).
 */
#ifndef NYAUSB_BACKEND_ESP32S3_H
#define NYAUSB_BACKEND_ESP32S3_H

#include "nyausb/nyausb.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Returns the backend instance for the ESP32-S3 USB OTG peripheral.
 * Only one instance is supported. Pass it to nyausb_init().
 */
nyausb_backend_t nyausb_backend_esp32s3(void);

/* Debug snapshot (bring-up diagnostics; safe to call from task context). */
typedef struct nyausb_backend_esp32s3_debug {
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
} nyausb_backend_esp32s3_debug_t;

void nyausb_backend_esp32s3_get_debug(nyausb_backend_esp32s3_debug_t *out);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_BACKEND_ESP32S3_H */
