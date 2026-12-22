/*
 * nyausb - STM32WB55 SoC glue for the portable STM32 USB FS controller core.
 *
 * Uses CMSIS (stm32wb55xx.h) only. USB is clocked from HSI48 synchronized to
 * USB SOF by CRS, so no external crystal frequency is assumed. PA11/PA12 are
 * configured as AF10; the internal D+ pull-up is USB_BCDR.DPPU.
 */
#include <stddef.h>
#include <stdint.h>

#include "stm32wb55xx.h"

#include "nyausb_backend_stm32wb55.h"

#define STM32WB55_USB_BASE 0x40006800u
#define STM32WB55_PMA_SIZE 1024u

/* CRS: USB SOF sync at 1 kHz (48 MHz / 1000 - 1), default error limit. */
#define STM32WB55_CRS_RELOAD 47999u
#define STM32WB55_CRS_FELIM 0x22u

static nyausb_stm32_usb_fs_t g_usb;
static uint32_t g_saved_primask;

static void stm32wb55_enter_critical(void *ctx)
{
    (void)ctx;
    g_saved_primask = __get_PRIMASK();
    __disable_irq();
}

static void stm32wb55_exit_critical(void *ctx)
{
    (void)ctx;
    __set_PRIMASK(g_saved_primask);
}

static void usb_pins_af(void)
{
    /* PA11 = USB_DM, PA12 = USB_DP: AF10, push-pull, very high speed. */
    GPIOA->MODER = (GPIOA->MODER & ~(0xFu << 22)) | (0xAu << 22);
    GPIOA->OTYPER &= ~(0x3u << 11);
    GPIOA->OSPEEDR = (GPIOA->OSPEEDR & ~(0xFu << 22)) | (0xFu << 22);
    GPIOA->PUPDR &= ~(0xFu << 22);
    GPIOA->AFR[1] = (GPIOA->AFR[1] & ~(0xFFu << 12)) | (0xAAu << 12);
}

static nyausb_status_t stm32wb55_hw_init(void *ctx)
{
    uint32_t timeout;

    (void)ctx;

    /* USB supply valid (VDDUSB); PWR has no dedicated clock enable on WB. */
    PWR->CR2 |= PWR_CR2_USV;

    RCC->AHB2ENR |= RCC_AHB2ENR_GPIOAEN;
    (void)RCC->AHB2ENR;
    usb_pins_af();

    /* 48 MHz USB clock from HSI48 (CLK48SEL = 00). */
    RCC->CRRCR |= RCC_CRRCR_HSI48ON;
    timeout = 1000000u;
    while ((RCC->CRRCR & RCC_CRRCR_HSI48RDY) == 0u) {
        if (--timeout == 0u) {
            return NYAUSB_ERR_IO;
        }
    }
    RCC->CCIPR &= ~RCC_CCIPR_CLK48SEL;

    /* CRS trims HSI48 against USB SOF (1 kHz). */
    RCC->APB1ENR1 |= RCC_APB1ENR1_CRSEN;
    (void)RCC->APB1ENR1;
    RCC->APB1RSTR1 |= RCC_APB1RSTR1_CRSRST;
    RCC->APB1RSTR1 &= ~RCC_APB1RSTR1_CRSRST;
    CRS->CFGR = STM32WB55_CRS_RELOAD |
                (STM32WB55_CRS_FELIM << CRS_CFGR_FELIM_Pos) |
                CRS_CFGR_SYNCSRC_1;
    CRS->CR |= CRS_CR_AUTOTRIMEN | CRS_CR_CEN;

    RCC->APB1ENR1 |= RCC_APB1ENR1_USBEN;
    (void)RCC->APB1ENR1;

    NVIC_SetPriority(USB_LP_IRQn, 6u);
    NVIC_EnableIRQ(USB_LP_IRQn);
    NVIC_SetPriority(USB_HP_IRQn, 6u);
    NVIC_EnableIRQ(USB_HP_IRQn);
    return NYAUSB_OK;
}

static void stm32wb55_hw_deinit(void *ctx)
{
    (void)ctx;
    NVIC_DisableIRQ(USB_LP_IRQn);
    NVIC_DisableIRQ(USB_HP_IRQn);
    USB->BCDR &= (uint16_t)~USB_BCDR_DPPU;
    RCC->APB1ENR1 &= ~RCC_APB1ENR1_USBEN;
    (void)RCC->APB1ENR1;
    RCC->APB1ENR1 &= ~RCC_APB1ENR1_CRSEN;
    CRS->CR &= ~(CRS_CR_AUTOTRIMEN | CRS_CR_CEN);
    RCC->CRRCR &= ~RCC_CRRCR_HSI48ON;
    /* Return PA11/PA12 to input (high-Z). */
    GPIOA->MODER &= ~(0xFu << 22);
    GPIOA->AFR[1] &= ~(0xFFu << 12);
}

static void stm32wb55_hw_connect(void *ctx, bool connected)
{
    (void)ctx;
    if (connected) {
        USB->BCDR |= (uint16_t)USB_BCDR_DPPU;
    } else {
        USB->BCDR &= (uint16_t)~USB_BCDR_DPPU;
    }
}

nyausb_backend_t nyausb_backend_stm32wb55(void)
{
    nyausb_stm32_usb_fs_port_t *port = &g_usb.port;

    port->ctx = NULL;
    port->base = (uintptr_t)STM32WB55_USB_BASE;
    port->pma_size = (uint16_t)STM32WB55_PMA_SIZE;
    port->pma_access = 1u;
    port->hw_init = stm32wb55_hw_init;
    port->hw_deinit = stm32wb55_hw_deinit;
    port->hw_connect = stm32wb55_hw_connect;
    port->enter_critical = stm32wb55_enter_critical;
    port->exit_critical = stm32wb55_exit_critical;
    return nyausb_stm32_usb_fs_backend(&g_usb);
}

void USB_LP_IRQHandler(void)
{
    nyausb_stm32_usb_fs_isr(&g_usb);
}

void USB_HP_IRQHandler(void)
{
    nyausb_stm32_usb_fs_isr(&g_usb);
}
