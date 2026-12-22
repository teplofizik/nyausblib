/*
 * nyausb - ESP32-S2 backend (DWC2 USB OTG, full-speed device, slave mode).
 */
#ifndef NYAUSB_BACKEND_ESP32S2_H
#define NYAUSB_BACKEND_ESP32S2_H

#include "nyausb/nyausb.h"
#include "nyausb_dwc2.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Debug snapshot (bring-up diagnostics; safe to call from task context). */
typedef nyausb_dwc2_debug_t nyausb_backend_esp32s2_debug_t;

/*
 * Returns the backend instance for the ESP32-S2 USB OTG peripheral.
 * Only one instance is supported. Pass it to nyausb_init().
 */
nyausb_backend_t nyausb_backend_esp32s2(void);

void nyausb_backend_esp32s2_get_debug(nyausb_backend_esp32s2_debug_t *out);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_BACKEND_ESP32S3_H */
