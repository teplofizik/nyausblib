/*
 * nyausb - STM32F1 SoC glue for the portable STM32 USB FS controller core.
 *
 * Uses only CMSIS (stm32f10x.h): enables USB/GPIOA clocks, selects the 48 MHz
 * USB clock (PLL / 1.5), configures PA11 (DM) / PA12 (DP) as USB alternate
 * function push-pull pins, and wires the USB interrupt vectors to the
 * controller ISR. The application sets up the system PLL (72 MHz from the
 * 8 MHz crystal on STM32F103 Blue Pill) before nyausb_init().
 */
#include <stddef.h>
#include <stdint.h>

#include "stm32f10x.h"

#include "nyausb_backend_stm32f1.h"

#define STM32F1_USB_BASE 0x40005C00u

static nyausb_stm32_usb_fs_t g_usb;
static uint32_t g_saved_primask;

static void usb_pins_af(void)
{
    /* PA11 = USB_DM, PA12 = USB_DP: AF push-pull, 10 MHz. */
    GPIOA->CRH &= ~(0xFFu << 12);
    GPIOA->CRH |= (0x99u << 12);
}

static void usb_dplus_low(void)
{
    /*
     * Blue Pill has a hardwired 1.5k pull-up on D+ (PA12). Drive PA12 low
     * as a GPIO output to signal disconnect to the host, then restore AF.
     */
    GPIOA->BRR = (1u << 12);
    GPIOA->CRH &= ~(0xFu << 16);
    GPIOA->CRH |= (0x2u << 16); /* PA12: GP output push-pull, 2 MHz */
    {
        /* Hold D+ low long enough for the host to detect a disconnect. */
        volatile uint32_t delay = 5000000u;
        while (delay-- != 0u) {
        }
    }
}

static void stm32f1_enter_critical(void *ctx)
{
    (void)ctx;
    g_saved_primask = __get_PRIMASK();
    __disable_irq();
}

static void stm32f1_exit_critical(void *ctx)
{
    (void)ctx;
    __set_PRIMASK(g_saved_primask);
}

static nyausb_status_t stm32f1_hw_init(void *ctx)
{
    (void)ctx;

    RCC->APB2ENR |= RCC_APB2ENR_IOPAEN | RCC_APB2ENR_AFIOEN;
    RCC->APB1ENR |= RCC_APB1ENR_USBEN;
    (void)RCC->APB1ENR;

    /* USB clock = PLLCLK / 1.5 (72 MHz PLL -> 48 MHz USB). */
    RCC->CFGR &= ~RCC_CFGR_USBPRE;
    (void)RCC->CFGR;

    /*
     * PA11 = USB_DM, PA12 = USB_DP: alternate function push-pull, 10 MHz
     * (same pin mode used by the working STM32F1 USB project on this board).
     */
    usb_pins_af();

    NVIC_SetPriority(USB_LP_CAN1_RX0_IRQn, 5u);
    NVIC_EnableIRQ(USB_LP_CAN1_RX0_IRQn);
    NVIC_SetPriority(USB_HP_CAN1_TX_IRQn, 5u);
    NVIC_EnableIRQ(USB_HP_CAN1_TX_IRQn);
    return NYAUSB_OK;
}

static void stm32f1_hw_deinit(void *ctx)
{
    (void)ctx;
    NVIC_DisableIRQ(USB_LP_CAN1_RX0_IRQn);
    NVIC_DisableIRQ(USB_HP_CAN1_TX_IRQn);
    RCC->APB1ENR &= ~RCC_APB1ENR_USBEN;
    (void)RCC->APB1ENR;
    /* Return PA11/PA12 to floating input. */
    GPIOA->CRH &= ~(0xFFu << 12);
    GPIOA->CRH |= (0x44u << 12);
}

static void stm32f1_hw_connect(void *ctx, bool connected)
{
    (void)ctx;
    if (connected) {
        /* Force a clean re-enumeration even with the hardwired D+ pull-up. */
        usb_dplus_low();
        usb_pins_af();
    } else {
        usb_dplus_low();
    }
}

nyausb_backend_t nyausb_backend_stm32f1(void)
{
    nyausb_stm32_usb_fs_port_t *port = &g_usb.port;

    port->ctx = NULL;
    port->base = (uintptr_t)STM32F1_USB_BASE;
    port->pma_size = (uint16_t)NYAUSB_STM32_USB_FS_PMA_SIZE;
    port->pma_access = 2u;
    port->hw_init = stm32f1_hw_init;
    port->hw_deinit = stm32f1_hw_deinit;
    port->hw_connect = stm32f1_hw_connect;
    port->enter_critical = stm32f1_enter_critical;
    port->exit_critical = stm32f1_exit_critical;
    return nyausb_stm32_usb_fs_backend(&g_usb);
}

void USB_LP_CAN1_RX0_IRQHandler(void)
{
    nyausb_stm32_usb_fs_isr(&g_usb);
}

void USB_HP_CAN1_TX_IRQHandler(void)
{
    nyausb_stm32_usb_fs_isr(&g_usb);
}
