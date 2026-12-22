/*
 * nyausb - AT32F403A SoC glue for the STM32 USB FS controller core.
 *
 * The AT32F403A USBFS peripheral is register-compatible with the STM32F1
 * FSDEV model used by nyausb_stm32_usb_fs.c: 32-bit registers at 4-byte
 * stride, PMA at USB base + 0x400 (0x40006000), 512 bytes, PMA addresses in
 * 2-byte units with half-word accesses at 4-byte stride (pma_access = 2).
 *
 * USB 48 MHz comes from internal HICK (48 MHz mode) with ACC calibration,
 * so the external crystal is not used.
 */
#include <stddef.h>
#include <stdint.h>

#include "at32f403a_407.h"
#include "at32f403a_407_gpio.h"
#include "at32f403a_407_crm.h"
#include "at32f403a_407_acc.h"
#include "at32f403a_407_usb.h"

#include "nyausb_backend_at32f403a.h"

#define AT32F403A_USB_BASE 0x40005C00u
#define AT32F403A_PMA_SIZE 512u

static nyausb_stm32_usb_fs_t g_usb;
static uint32_t g_saved_primask;

static void at32f403a_enter_critical(void *ctx)
{
    (void)ctx;
    g_saved_primask = __get_PRIMASK();
    __disable_irq();
}

static void at32f403a_exit_critical(void *ctx)
{
    (void)ctx;
    __set_PRIMASK(g_saved_primask);
}

static nyausb_status_t at32f403a_hw_init(void *ctx)
{
    (void)ctx;

    /* GPIOA/IOMUX/ACC clocks (APB2) and USB clock (APB1). */
    CRM->apb2en_bit.iomuxen = 1u;
    CRM->apb2en_bit.gpioaen = 1u;
    CRM->apb2en_bit.accen = 1u;

    /* USB 48 MHz from internal HICK: 48 MHz mode, no divider to SCLK/USB. */
    CRM->misc1_bit.hickdiv = 1u;
    CRM->misc3_bit.hick_to_sclk = 1u;
    CRM->misc3_bit.hick_to_usb = 1u;

    /* ACC trims HICK against USB SOF (values from Artery USB examples). */
    ACC->c1 = 7980u;
    ACC->c2 = 8000u;
    ACC->c3 = 8020u;
    ACC->ctrl1_bit.entrim = 1u;
    ACC->ctrl1_bit.calon = 1u;

    CRM->apb1en_bit.usben = 1u;

    /*
     * PA11 (DM), PA12 (DP): mux push-pull, stronger drive, no pull.
     * AT32 GPIO nibble = GPIO_MODE_MUX(0x08) | PUSH_PULL(0) | STRONGER(0x01).
     */
    GPIOA->cfghr = (GPIOA->cfghr & ~(0xFFu << 12)) | (0x99u << 12);

    NVIC_SetPriority(USBFS_L_CAN1_RX0_IRQn, 6u);
    NVIC_EnableIRQ(USBFS_L_CAN1_RX0_IRQn);
    NVIC_SetPriority(USBFS_H_CAN1_TX_IRQn, 6u);
    NVIC_EnableIRQ(USBFS_H_CAN1_TX_IRQn);
    return NYAUSB_OK;
}

static void at32f403a_hw_deinit(void *ctx)
{
    (void)ctx;
    NVIC_DisableIRQ(USBFS_L_CAN1_RX0_IRQn);
    NVIC_DisableIRQ(USBFS_H_CAN1_TX_IRQn);
    USB->cfg |= 0x0002u;   /* puo = 1: D+ pull-up off */
    USB->ctrl |= 0x0002u;  /* disusb = 1 */
    CRM->apb1en_bit.usben = 0u;
    ACC->ctrl1_bit.calon = 0u;
    CRM->apb2en_bit.accen = 0u;
    /* PA11/PA12 back to floating input (GPIO_PULL_NONE = 0x4). */
    GPIOA->cfghr = (GPIOA->cfghr & ~(0xFFu << 12)) | (0x44u << 12);
}

static void at32f403a_hw_connect(void *ctx, bool connected)
{
    (void)ctx;
    if (connected) {
        USB->cfg &= ~0x0002u;  /* puo = 0: D+ 1.5k pull-up on */
        USB->ctrl &= ~0x0002u; /* disusb = 0: PHY enabled */
    } else {
        USB->cfg |= 0x0002u;
        USB->ctrl |= 0x0002u;
    }
}

nyausb_backend_t nyausb_backend_at32f403a(void)
{
    nyausb_stm32_usb_fs_port_t *port = &g_usb.port;

    port->ctx = NULL;
    port->base = (uintptr_t)AT32F403A_USB_BASE;
    port->pma_size = (uint16_t)AT32F403A_PMA_SIZE;
    port->pma_access = 2u;
    port->hw_init = at32f403a_hw_init;
    port->hw_deinit = at32f403a_hw_deinit;
    port->hw_connect = at32f403a_hw_connect;
    port->enter_critical = at32f403a_enter_critical;
    port->exit_critical = at32f403a_exit_critical;
    return nyausb_stm32_usb_fs_backend(&g_usb);
}

void USBFS_L_CAN1_RX0_IRQHandler(void)
{
    nyausb_stm32_usb_fs_isr(&g_usb);
}

void USBFS_H_CAN1_TX_IRQHandler(void)
{
    nyausb_stm32_usb_fs_isr(&g_usb);
}
