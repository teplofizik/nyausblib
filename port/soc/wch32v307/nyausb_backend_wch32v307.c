/*
 * nyausb - CH32V307 SoC glue for the portable WCH USBFS controller backend.
 *
 * Uses the WCH SDK headers/SPL RCC helpers: configures the 48 MHz USB clock
 * from the USBHS PHY PLL (HSE -> 48 MHz for USBFS), enables USBFS clock and
 * NVIC IRQ, and wires USBFS_IRQHandler to the controller ISR.
 */
#include <stddef.h>
#include <stdint.h>

#include "ch32v30x.h"
#include "ch32v30x_rcc.h"
#include "core_riscv.h"

#include "nyausb_backend_wch32v307.h"

#define WCH_USBFS_BASE 0x50000000u

static nyausb_wch_usbfs_t g_usb;

static void wch_enter_critical(void *ctx)
{
    (void)ctx;
    /*
     * WCH QingKe cores use the custom CSR 0x800 for global interrupt enable
     * (core_riscv.h __disable_irq/__enable_irq); mstatus access traps with
     * an illegal-instruction exception on this core.
     */
    __disable_irq();
}

static void wch_exit_critical(void *ctx)
{
    (void)ctx;
    __enable_irq();
}

static nyausb_status_t wch_hw_init(void *ctx)
{
    (void)ctx;
#ifdef CH32V30x_D8C
    RCC_USBCLK48MConfig(RCC_USBCLK48MCLKSource_USBPHY);
    RCC_USBHSPLLCLKConfig(RCC_HSBHSPLLCLKSource_HSE);
    RCC_USBHSConfig(RCC_USBPLL_Div2);
    RCC_USBHSPLLCKREFCLKConfig(RCC_USBHSPLLCKREFCLK_4M);
    RCC_USBHSPHYPLLALIVEcmd(ENABLE);
    RCC_AHBPeriphClockCmd(RCC_AHBPeriph_USBHS, ENABLE);
#else
    if (SystemCoreClock == 144000000u) {
        RCC_USBFSCLKConfig(RCC_USBFSCLKSource_PLLCLK_Div3);
    } else if (SystemCoreClock == 96000000u) {
        RCC_USBFSCLKConfig(RCC_USBFSCLKSource_PLLCLK_Div2);
    } else if (SystemCoreClock == 48000000u) {
        RCC_USBFSCLKConfig(RCC_USBFSCLKSource_PLLCLK_Div1);
    }
#endif
    RCC_AHBPeriphClockCmd(RCC_AHBPeriph_USBFS, ENABLE);
    NVIC_EnableIRQ(USBFS_IRQn);
    return NYAUSB_OK;
}

static void wch_hw_deinit(void *ctx)
{
    (void)ctx;
    NVIC_DisableIRQ(USBFS_IRQn);
    RCC_AHBPeriphClockCmd(RCC_AHBPeriph_USBFS, DISABLE);
}

nyausb_backend_t nyausb_backend_wch32v307(void)
{
    nyausb_wch_usbfs_port_t *port = &g_usb.port;

    port->ctx = NULL;
    port->base = (uintptr_t)WCH_USBFS_BASE;
    port->hw_init = wch_hw_init;
    port->hw_deinit = wch_hw_deinit;
    port->enter_critical = wch_enter_critical;
    port->exit_critical = wch_exit_critical;
    return nyausb_wch_usbfs_backend(&g_usb);
}

void USBFS_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

void USBFS_IRQHandler(void)
{
    nyausb_wch_usbfs_isr(&g_usb);
}
