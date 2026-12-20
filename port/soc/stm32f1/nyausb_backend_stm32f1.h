/*
 * nyausb - STM32F1 backend (USB FS device controller with PMA/BTABLE).
 */
#ifndef NYAUSB_BACKEND_STM32F1_H
#define NYAUSB_BACKEND_STM32F1_H

#include "nyausb/nyausb.h"
#include "nyausb_stm32_usb_fs.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Returns the backend instance for the STM32F1 USB FS device peripheral.
 * Only one instance is supported. Pass it to nyausb_init().
 *
 * The application must configure the 72 MHz PLL with a 48 MHz USB clock
 * (PLL / 1.5) before nyausb_init(); the backend enables the USB and GPIOA
 * clocks, configures PA11/PA12 (USB DM/DP AF push-pull) and installs the
 * USB_LP_CAN1_RX0 / USB_HP_CAN1_TX interrupt handlers.
 */
nyausb_backend_t nyausb_backend_stm32f1(void);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_BACKEND_STM32F1_H */
