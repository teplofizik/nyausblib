/*
 * nyausb ATmega32U4 (Arduino Pro Micro 16 MHz) CDC-ACM echo firmware.
 *
 * USB: dedicated ATmega32U4 USB pads (D+/D-), full speed.
 * VID:PID 1209:0001. Any data received on CDC bulk OUT is echoed back on
 * bulk IN. Strings live in flash (PROGMEM) via nyausb_rom_progmem().
 */
#include <stddef.h>
#include <string.h>

#include <avr/io.h>
#include <avr/interrupt.h>
#include <avr/pgmspace.h>

#include "nyausb/nyausb.h"
#include "nyausb/cdc_acm.h"
#include "nyausb_backend_atmega32u4.h"

static const char s_manufacturer[] PROGMEM = "nyausb";
static const char s_product[] PROGMEM = "nyausb CDC ACM";
static const char s_serial[] PROGMEM = "ATmega32U4-CDC";

static nyausb_cdc_acm_t s_cdc;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

static void error_loop(void)
{
    for (;;) {
    }
}

static void cdc_line_state(nyausb_cdc_acm_t *cdc, void *user,
                           bool dtr, bool rts)
{
    nyausb_cdc_line_coding_t coding;

    (void)user;
    (void)rts;
    nyausb_cdc_acm_get_line_coding(cdc, &coding);
    if (coding.bit_rate == 1200u) {
        if (!dtr) {
            nyausb_atmega32u4_arm_bootloader_reset();
        } else {
            nyausb_atmega32u4_cancel_bootloader_reset();
        }
    }
}

int main(void)
{
    nyausb_function_t *functions[1];
    nyausb_status_t status;

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x0001u;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.device_class = 0x02u; /* CDC */
    s_cfg.max_power = 50u;
    s_cfg.manufacturer = nyausb_rom_progmem(s_manufacturer,
                                           (uint16_t)(sizeof(s_manufacturer) - 1u));
    s_cfg.product = nyausb_rom_progmem(s_product,
                                       (uint16_t)(sizeof(s_product) - 1u));
    s_cfg.serial = nyausb_rom_progmem(s_serial,
                                      (uint16_t)(sizeof(s_serial) - 1u));

    nyausb_cdc_acm_callbacks_t cb;

    memset(&cb, 0, sizeof(cb));
    cb.line_state = cdc_line_state;
    nyausb_cdc_acm_init(&s_cdc, NULL, NULL, &cb);
    functions[0] = &s_cdc.function;

    s_backend = nyausb_backend_atmega32u4();
    status = nyausb_init(&s_dev, &s_backend, &s_cfg, functions, 1u);
    if (status != NYAUSB_OK) {
        error_loop();
    }
    sei();
    status = nyausb_set_connected(&s_dev, true);
    if (status != NYAUSB_OK) {
        error_loop();
    }

    for (;;) {
        uint8_t buf[64];
        uint16_t n;

        nyausb_task(&s_dev);

        /*
         * Only pull from the CDC RX ring when the TX ring has room for a
         * full packet, so echo data is never dropped while USB IN is busy.
         */
        if (nyausb_cdc_acm_tx_available(&s_cdc) >= (uint16_t)sizeof(buf)) {
            n = nyausb_cdc_acm_read(&s_cdc, buf, (uint16_t)sizeof(buf));
            if (n > 0u) {
                uint16_t off = 0u;
                while (off < n) {
                    uint16_t w = nyausb_cdc_acm_write(&s_cdc, buf + off,
                                                      (uint16_t)(n - off));
                    if (w == 0u) {
                        break;
                    }
                    off = (uint16_t)(off + w);
                }
            }
        }
    }
}
