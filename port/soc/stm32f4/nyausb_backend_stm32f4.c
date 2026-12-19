/*
 * nyausb - STM32F4 SoC glue for the portable DWC2 controller core.
 *
 * Uses only CMSIS register definitions (stm32f4xx.h). The application is
 * responsible for the system/USB 48 MHz clock setup; this file enables the
 * OTG FS peripheral clock, configures PA11/PA12 for USB_OTG_FS (AF10),
 * sets up the internal full-speed transceiver (GCCFG) and the OTG_FS
 * interrupt.
 *
 * Default port settings target STM32F411 at HCLK = 96 MHz:
 *   TRDT = 6, FIFO total = 320 words, RX = 80 words, TX = 16 words per IN EP.
 */
#include <stdint.h>
#include <string.h>

#include "stm32f4xx.h"

#include "nyausb_backend_stm32f4.h"

#ifndef NYAUSB_STM32F4_IRQ_PRIORITY
#define NYAUSB_STM32F4_IRQ_PRIORITY 5u
#endif

static nyausb_dwc2_t g_dwc;
static uint32_t g_saved_primask;

static void stm32f4_enter_critical(void *ctx)
{
    (void)ctx;
    g_saved_primask = __get_PRIMASK();
    __disable_irq();
}

static void stm32f4_exit_critical(void *ctx)
{
    (void)ctx;
    __set_PRIMASK(g_saved_primask);
}

static void stm32f4_enter_critical_isr(void *ctx)
{
    stm32f4_enter_critical(ctx);
}

static void stm32f4_exit_critical_isr(void *ctx)
{
    stm32f4_exit_critical(ctx);
}

static void usb_pins_init(void)
{
    /* PA11 = USB_OTG_FS_DM, PA12 = USB_OTG_FS_DP, AF10, very high speed. */
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN;
    (void)RCC->AHB1ENR;

    GPIOA->MODER &= ~((3u << (11u * 2u)) | (3u << (12u * 2u)));
    GPIOA->MODER |= (2u << (11u * 2u)) | (2u << (12u * 2u));
    GPIOA->OSPEEDR |= (3u << (11u * 2u)) | (3u << (12u * 2u));
    GPIOA->PUPDR &= ~((3u << (11u * 2u)) | (3u << (12u * 2u)));
    GPIOA->AFR[1] &= ~((0xFu << ((11u - 8u) * 4u)) |
                        (0xFu << ((12u - 8u) * 4u)));
    GPIOA->AFR[1] |= (10u << ((11u - 8u) * 4u)) |
                      (10u << ((12u - 8u) * 4u));
}

static void usb_pins_deinit(void)
{
    GPIOA->MODER &= ~((3u << (11u * 2u)) | (3u << (12u * 2u)));
    GPIOA->AFR[1] &= ~((0xFu << ((11u - 8u) * 4u)) |
                        (0xFu << ((12u - 8u) * 4u)));
}

static void stm32f4_transceiver_on(void)
{
    /* Power up the transceiver and disable VBUS sensing. */
    USB_OTG_FS->GCCFG |= USB_OTG_GCCFG_PWRDWN | USB_OTG_GCCFG_NOVBUSSENS;
    USB_OTG_FS->GCCFG &= ~(USB_OTG_GCCFG_VBUSBSEN |
                           USB_OTG_GCCFG_VBUSASEN);
}

static nyausb_status_t stm32f4_hw_init(void *ctx)
{
    (void)ctx;
    usb_pins_init();
    RCC->AHB2ENR |= RCC_AHB2ENR_OTGFSEN;
    (void)RCC->AHB2ENR;
    stm32f4_transceiver_on();
    NVIC_SetPriority(OTG_FS_IRQn, NYAUSB_STM32F4_IRQ_PRIORITY);
    NVIC_EnableIRQ(OTG_FS_IRQn);
    return NYAUSB_OK;
}

static void stm32f4_hw_deinit(void *ctx)
{
    (void)ctx;
    NVIC_DisableIRQ(OTG_FS_IRQn);
    RCC->AHB2ENR &= ~RCC_AHB2ENR_OTGFSEN;
    (void)RCC->AHB2ENR;
    usb_pins_deinit();
}

static void stm32f4_hw_connect(void *ctx, bool connected)
{
    (void)ctx;
    if (connected) {
        stm32f4_transceiver_on();
    }
}

static void stm32f4_port_fill(nyausb_dwc2_port_t *port)
{
    port->ctx = NULL;
    port->base = (uintptr_t)USB_OTG_FS;
    port->fifo_total_words = 320u; /* STM32F4 OTG_FS: 1.28 KB FIFO RAM */
    port->rx_fifo_words = 80u;
    port->tx_fifo_words = 16u;
    port->trdt = 6u; /* HCLK 96 MHz, FS -> HAL USB_SetTurnaroundTime value */
    port->has_gdfifocfg = 0u; /* STM32F4 OTG core has no GDFIFOCFG */
    port->hw_init = stm32f4_hw_init;
    port->hw_deinit = stm32f4_hw_deinit;
    port->hw_connect = stm32f4_hw_connect;
    port->enter_critical = stm32f4_enter_critical;
    port->exit_critical = stm32f4_exit_critical;
    port->enter_critical_isr = stm32f4_enter_critical_isr;
    port->exit_critical_isr = stm32f4_exit_critical_isr;
}

nyausb_backend_t nyausb_backend_stm32f4(void)
{
    stm32f4_port_fill(&g_dwc.port);
    return nyausb_dwc2_backend(&g_dwc);
}

void nyausb_backend_stm32f4_get_debug(nyausb_backend_stm32f4_debug_t *out)
{
    nyausb_dwc2_get_debug(&g_dwc, out);
}

void nyausb_stm32f4_irq_handler(void)
{
    nyausb_dwc2_isr(&g_dwc);
}

void OTG_FS_IRQHandler(void)
{
    nyausb_stm32f4_irq_handler();
}
