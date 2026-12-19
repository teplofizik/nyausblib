/*
 * nyausb - STM32F4 backend (DWC2 USB OTG FS device, slave mode).
 */
#ifndef NYAUSB_BACKEND_STM32F4_H
#define NYAUSB_BACKEND_STM32F4_H

#include "nyausb/nyausb.h"
#include "nyausb_dwc2.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef nyausb_dwc2_debug_t nyausb_backend_stm32f4_debug_t;

/*
 * Returns the backend instance for the STM32F4 USB OTG FS peripheral.
 * Only one instance is supported. Pass it to nyausb_init().
 *
 * The application must configure the 48 MHz USB clock (PLL Q) and call
 * HAL_Init()/clock setup before nyausb_init(). The backend enables the
 * OTG FS peripheral clock, configures PA11/PA12 (AF10), and enables the
 * OTG_FS interrupt.
 */
nyausb_backend_t nyausb_backend_stm32f4(void);

void nyausb_backend_stm32f4_get_debug(nyausb_backend_stm32f4_debug_t *out);

/* Call from OTG_FS_IRQHandler if you provide your own handler. */
void nyausb_stm32f4_irq_handler(void);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_BACKEND_STM32F4_H */
