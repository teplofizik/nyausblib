/*
 * nyausb - CH32V307 backend (WCH USBFS device controller).
 */
#ifndef NYAUSB_BACKEND_WCH32V307_H
#define NYAUSB_BACKEND_WCH32V307_H

#include "nyausb/nyausb.h"
#include "nyausb_wch_usbfs.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Returns the backend instance for the CH32V307 USBFS peripheral.
 * Only one instance is supported. Pass it to nyausb_init().
 *
 * The application/startup must configure the system clock and HSE (SystemInit
 * from the WCH SDK); the backend enables the USBFS/USBHS clocks and the USBFS
 * interrupt, and defines USBFS_IRQHandler.
 */
nyausb_backend_t nyausb_backend_wch32v307(void);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_BACKEND_WCH32V307_H */
