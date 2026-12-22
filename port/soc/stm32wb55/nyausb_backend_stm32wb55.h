/*
 * nyausb - STM32WB55 backend (USB FS device controller with PMA/BTABLE).
 */
#ifndef NYAUSB_BACKEND_STM32WB55_H
#define NYAUSB_BACKEND_STM32WB55_H

#include "nyausb/nyausb.h"
#include "nyausb_stm32_usb_fs.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Returns the backend instance for the STM32WB55 USB FS device peripheral.
 * Only one instance is supported. Pass it to nyausb_init().
 *
 * The backend is independent of the external crystal: it enables HSI48,
 * calibrates it from USB SOF through CRS (CLK48SEL = HSI48), enables VDDUSB
 * (PWR_CR2.USV), configures PA11/PA12 (USB DM/DP, AF10) and installs the
 * USB_HP / USB_LP interrupt handlers. The internal D+ pull-up is controlled
 * through USB_BCDR.DPPU.
 */
nyausb_backend_t nyausb_backend_stm32wb55(void);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_BACKEND_STM32WB55_H */
