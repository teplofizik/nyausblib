/*
 * nyausb - ATmega32U4 backend (AVR USB controller, full-speed device).
 */
#ifndef NYAUSB_BACKEND_ATMEGA32U4_H
#define NYAUSB_BACKEND_ATMEGA32U4_H

#include "nyausb/nyausb.h"
#include "nyausb_avr_usb.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Returns the backend instance for the ATmega32U4 USB controller.
 * Only one instance is supported. Pass it to nyausb_init().
 *
 * The backend enables the 48 MHz USB PLL from the 16 MHz (or 8 MHz) crystal,
 * starts the USB controller and defines USB_GEN_vect / USB_COM_vect.
 * F_CPU must match the crystal frequency (16000000UL on Arduino Pro Micro).
 */
nyausb_backend_t nyausb_backend_atmega32u4(void);

/*
 * Caterina / Arduino Micro bootloader entry via the standard 1200 bps touch
 * (call from the CDC line_state callback when baud == 1200 and DTR == false).
 * Writes the bootloader magic key and arms the watchdog for 120 ms.
 */
void nyausb_atmega32u4_arm_bootloader_reset(void);

/* Cancel a pending 1200 bps touch reset if DTR goes high again (optional). */
void nyausb_atmega32u4_cancel_bootloader_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_BACKEND_ATMEGA32U4_H */
