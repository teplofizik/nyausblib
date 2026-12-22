/*
 * nyausb - K1986BE92FI (MDR1211FI) SoC glue for the Milandr MDR USB layer.
 *
 * HSE 8 MHz -> USB PLL x6 -> 48 MHz; CPU stays on HSI 8 MHz. USB PCLK
 * (PER_CLOCK bit 2) and NVIC USB_IRQn (IRQ 2) are enabled here. D+ pull-up
 * and transceiver enable are handled by the controller layer via USB HSCR.
 */
#include <stddef.h>
#include <stdint.h>

#include "MDR32FxQI_config.h"
#include "MDR32FxQI_rst_clk.h"
#include "MDR32FxQI_usb.h"
#include "nyausb_backend_k1986be92fi.h"

#define K1986_USB_PCLK_BIT (1u << 2)
#define K1986_USB_WAIT (1000000u)

static nyausb_milandr_usb_t g_usb;
static uint32_t g_saved_primask;

static void k1986_enter_critical(void *ctx)
{
    (void)ctx;
    g_saved_primask = __get_PRIMASK();
    __disable_irq();
}

static void k1986_exit_critical(void *ctx)
{
    (void)ctx;
    __set_PRIMASK(g_saved_primask);
}

static nyausb_status_t k1986_hw_init(void *ctx)
{
    uint32_t timeout;
    uint32_t reg;

    (void)ctx;

    MDR_RST_CLK->PER_CLOCK |= K1986_USB_PCLK_BIT;

    /* HSE 8 MHz on. */
    MDR_RST_CLK->HS_CONTROL &=
        ~(RST_CLK_HS_CONTROL_HSE_ON | RST_CLK_HS_CONTROL_HSE_BYP);
    MDR_RST_CLK->HS_CONTROL |= RST_CLK_HS_CONTROL_HSE_ON;
    timeout = K1986_USB_WAIT;
    while ((MDR_RST_CLK->CLOCK_STATUS &
            RST_CLK_CLOCK_STATUS_HSE_RDY) == 0u) {
        if (--timeout == 0u) {
            return NYAUSB_ERR_IO;
        }
    }

    /* USB clock: C1 = HSE/1, C2 = PLLUSB output, PLLUSB = HSE * 6. */
    reg = MDR_RST_CLK->USB_CLOCK;
    reg &= ~(RST_CLK_USB_CLOCK_USB_C1_SEL_Msk |
             RST_CLK_USB_CLOCK_USB_C2_SEL);
    reg |= RST_CLK_USB_CLOCK_USB_CLK_EN |
           RST_CLK_USB_CLOCK_USB_C2_SEL |
           (uint32_t)RST_CLK_USB_PLLsrcHSEdiv1;
    MDR_RST_CLK->USB_CLOCK = reg;

    reg = MDR_RST_CLK->PLL_CONTROL;
    reg &= ~RST_CLK_PLL_CONTROL_PLL_USB_MUL_Msk;
    reg |= RST_CLK_PLL_CONTROL_PLL_USB_ON |
           ((uint32_t)RST_CLK_USB_PLLmul6 <<
            RST_CLK_PLL_CONTROL_PLL_USB_MUL_Pos);
    MDR_RST_CLK->PLL_CONTROL = reg;

    timeout = K1986_USB_WAIT;
    while ((MDR_RST_CLK->CLOCK_STATUS &
            RST_CLK_CLOCK_STATUS_PLL_USB_RDY) == 0u) {
        if (--timeout == 0u) {
            return NYAUSB_ERR_IO;
        }
    }

    NVIC_SetPriority(USB_IRQn, 6u);
    NVIC_EnableIRQ(USB_IRQn);
    return NYAUSB_OK;
}

static void k1986_hw_deinit(void *ctx)
{
    (void)ctx;
    NVIC_DisableIRQ(USB_IRQn);
    MDR_RST_CLK->PLL_CONTROL &= ~RST_CLK_PLL_CONTROL_PLL_USB_ON;
    MDR_RST_CLK->USB_CLOCK &= ~RST_CLK_USB_CLOCK_USB_CLK_EN;
    MDR_RST_CLK->PER_CLOCK &= ~K1986_USB_PCLK_BIT;
}

nyausb_backend_t nyausb_backend_k1986be92fi(void)
{
    nyausb_milandr_usb_port_t *port = &g_usb.port;

    port->ctx = NULL;
    port->hw_init = k1986_hw_init;
    port->hw_deinit = k1986_hw_deinit;
    port->hw_connect = NULL;
    port->enter_critical = k1986_enter_critical;
    port->exit_critical = k1986_exit_critical;
    return nyausb_milandr_usb_backend(&g_usb);
}

void USB_IRQHandler(void)
{
    nyausb_milandr_usb_isr(&g_usb);
}
