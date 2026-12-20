/*
 * nyausb ATmega32U4 (Arduino Pro Micro 16 MHz) conformance firmware.
 *
 * USB: dedicated ATmega32U4 USB pads (D+/D-), full speed.
 * VID:PID 1209:0002 (vendor conformance device).
 */
#include <stddef.h>
#include <string.h>

#include <avr/io.h>
#include <avr/interrupt.h>
#include <avr/pgmspace.h>

#include "nyausb/nyausb.h"
#include "conformance_device.h"
#include "nyausb_backend_atmega32u4.h"

static const char s_manufacturer[] PROGMEM = "nyausb";
static const char s_product[] PROGMEM = "nyausb conformance";
static const char s_serial[] PROGMEM = "ATmega32U4-CONF";

static nyausb_conformance_t s_conf;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

static void error_loop(void)
{
    for (;;) {
    }
}

static void conf_bootloader_hook(void *user)
{
    (void)user;
    nyausb_atmega32u4_arm_bootloader_reset();
}

int main(void)
{
    nyausb_function_t *functions[1];
    nyausb_status_t status;

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x0002u;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.max_power = 50u;
    s_cfg.manufacturer = nyausb_rom_progmem(s_manufacturer,
                                           (uint16_t)(sizeof(s_manufacturer) - 1u));
    s_cfg.product = nyausb_rom_progmem(s_product,
                                       (uint16_t)(sizeof(s_product) - 1u));
    s_cfg.serial = nyausb_rom_progmem(s_serial,
                                      (uint16_t)(sizeof(s_serial) - 1u));

    nyausb_conformance_init(&s_conf);
    s_conf.bootloader_hook = conf_bootloader_hook;
    functions[0] = &s_conf.function;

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
        nyausb_task(&s_dev);
    }
}
