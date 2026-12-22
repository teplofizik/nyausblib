/*
 * nyausb - AT32F403A backend (USB FS device controller, STM32F1-like FSDEV).
 */
#ifndef NYAUSB_BACKEND_AT32F403A_H
#define NYAUSB_BACKEND_AT32F403A_H

#include "nyausb/nyausb.h"
#include "nyausb_stm32_usb_fs.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Returns the backend instance for the AT32F403A USB FS device peripheral.
 * Only one instance is supported. Pass it to nyausb_init().
 *
 * USB 48 MHz is generated from the internal HICK oscillator (48 MHz mode)
 * with ACC trimming, so no external crystal frequency is assumed.
 * The backend enables GPIOA/IOMUX/ACC/USB clocks, configures PA11/PA12 as
 * USB mux pins, controls the internal D+ pull-up through USB->cfg.puo
 * (active low) and installs USBFS_L_CAN1_RX0 / USBFS_H_CAN1_TX handlers.
 */
nyausb_backend_t nyausb_backend_at32f403a(void);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_BACKEND_AT32F403A_H */
