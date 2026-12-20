/*
 * nyausb - ATmega32U4 SoC glue for the AVR USB controller backend.
 *
 * Uses only <avr/io.h> / <avr/interrupt.h>. The application only has to set
 * F_CPU (16 MHz on Arduino Pro Micro) and call nyausb_init() with the
 * backend returned by nyausb_backend_atmega32u4().
 */
#include <stddef.h>
#include <stdint.h>

#include <avr/io.h>
#include <avr/interrupt.h>
#include <avr/pgmspace.h>
#include <avr/wdt.h>

#include "nyausb_backend_atmega32u4.h"

#define AT32U4_BOOT_KEY 0x7777u
#define AT32U4_BOOT_KEY_POS_OLD 0x0800u
#define AT32U4_LUFA_SIGNATURE 0xDCFBu

static nyausb_avr_usb_t g_avr;
static uint8_t g_saved_sreg;
static uint8_t g_wdtcsr_save;

static void at32u4_enter_critical(void *ctx)
{
    (void)ctx;
    g_saved_sreg = SREG;
    cli();
}

static void at32u4_exit_critical(void *ctx)
{
    (void)ctx;
    SREG = g_saved_sreg;
}

static void at32u4_delay(volatile uint16_t count)
{
    while (count-- != 0u) {
    }
}

static nyausb_status_t at32u4_hw_init(void *ctx)
{
    uint16_t guard = 60000u;

    (void)ctx;
    /* Reset the controller and PLL state left by a bootloader/sketch. */
    USBCON = 0u;
    PLLCSR = 0u;

    /* Enable the USB pad regulator and give it time to settle. */
    UHWCON |= (uint8_t)(1u << UVREGE);
    at32u4_delay(2000u);

    USBCON = (uint8_t)((1u << USBE) | (1u << FRZCLK));

#if F_CPU == 16000000UL
    PLLCSR |= (uint8_t)(1u << PINDIV); /* 16 MHz / 2 = 8 MHz PLL input */
#elif F_CPU == 8000000UL
    /* 8 MHz crystal is used directly as the PLL input. */
#else
#error "ATmega32U4 USB backend requires F_CPU 16 MHz or 8 MHz"
#endif
    PLLCSR |= (uint8_t)(1u << PLLE);
    while ((PLLCSR & (1u << PLOCK)) == 0u) {
        if (--guard == 0u) {
            return NYAUSB_ERR_IO;
        }
    }
    at32u4_delay(2000u);

    /* Start the USB clock and enable the VBUS/OTG pads. */
    USBCON = (uint8_t)((USBCON & (uint8_t)~(1u << FRZCLK)) |
                       (1u << OTGPADE));

    /* Full speed, detached until set_connected(true). */
    UDCON = (uint8_t)((1u << RSTCPU) | (1u << LSM) |
                      (1u << RMWKUP) | (1u << DETACH));
    return NYAUSB_OK;
}

static void at32u4_hw_deinit(void *ctx)
{
    uint16_t guard = 10000u;

    (void)ctx;
    UDIEN = 0u;
    UDCON |= (uint8_t)(1u << DETACH);
    USBCON = (uint8_t)((1u << USBE) | (1u << FRZCLK));
    while ((PLLCSR & (1u << PLOCK)) != 0u) {
        if (--guard == 0u) {
            break;
        }
    }
    PLLCSR = 0u;
    USBCON = 0u;
}

static void at32u4_hw_connect(void *ctx, bool connected)
{
    (void)ctx;
    if (connected) {
        UDCON &= (uint8_t)~((1u << RSTCPU) | (1u << LSM) |
                            (1u << RMWKUP) | (1u << DETACH));
    } else {
        UDCON |= (uint8_t)(1u << DETACH);
    }
}

nyausb_backend_t nyausb_backend_atmega32u4(void)
{
    nyausb_avr_usb_port_t *port = &g_avr.port;

    port->ctx = NULL;
    port->hw_init = at32u4_hw_init;
    port->hw_deinit = at32u4_hw_deinit;
    port->hw_connect = at32u4_hw_connect;
    port->enter_critical = at32u4_enter_critical;
    port->exit_critical = at32u4_exit_critical;
    return nyausb_avr_usb_backend(&g_avr);
}

static uint16_t at32u4_boot_key_pos(void)
{
    /* New LUFA/Caterina bootloaders expect the key at RAMEND-1. */
    if (pgm_read_word(FLASHEND - 1u) == (uint16_t)AT32U4_LUFA_SIGNATURE) {
        return (uint16_t)(RAMEND - 1u);
    }
    return (uint16_t)AT32U4_BOOT_KEY_POS_OLD;
}

void nyausb_atmega32u4_arm_bootloader_reset(void)
{
    uint16_t pos = at32u4_boot_key_pos();
    uint16_t *key = (uint16_t *)(uintptr_t)pos;
    uint8_t sreg = SREG;

    cli();
    if (pos != (uint16_t)(RAMEND - 1u) && *key != (uint16_t)AT32U4_BOOT_KEY) {
        *(uint16_t *)(uintptr_t)(RAMEND - 1u) = *key;
    }
    *key = (uint16_t)AT32U4_BOOT_KEY;
    g_wdtcsr_save = WDTCSR;
    wdt_enable(WDTO_120MS);
    SREG = sreg;
}

void nyausb_atmega32u4_cancel_bootloader_reset(void)
{
    uint16_t pos = at32u4_boot_key_pos();
    uint16_t *key = (uint16_t *)(uintptr_t)pos;
    uint8_t sreg = SREG;

    cli();
    if (*key == (uint16_t)AT32U4_BOOT_KEY) {
        wdt_reset();
        WDTCSR |= (uint8_t)((1u << WDCE) | (1u << WDE));
        WDTCSR = g_wdtcsr_save;
        if (pos != (uint16_t)(RAMEND - 1u)) {
            *key = *(uint16_t *)(uintptr_t)(RAMEND - 1u);
        } else {
            *key = 0u;
        }
    }
    SREG = sreg;
}

ISR(USB_GEN_vect)
{
    nyausb_avr_usb_isr_gen(&g_avr);
}

ISR(USB_COM_vect)
{
    nyausb_avr_usb_isr_com(&g_avr);
}
