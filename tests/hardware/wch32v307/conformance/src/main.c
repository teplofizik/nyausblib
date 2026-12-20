/*
 * nyausb CH32V307 (WCH USBFS device) conformance firmware.
 *
 * Board: CH32V307VCT6, HSE 8 MHz, USBFS 48 MHz.
 * VID:PID 1209:0002 (vendor conformance device).
 */
#include <stddef.h>
#include <string.h>

#include "ch32v30x.h"
#include "nyausb/nyausb.h"
#include "conformance_device.h"
#include "nyausb_backend_wch32v307.h"

static const char s_manufacturer[] = "nyausb";
static const char s_product[] = "nyausb conformance";
static const char s_serial[] = "WCH32V307-CONF";

static nyausb_conformance_t s_conf;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static void error_loop(void)
{
    for (;;) {
    }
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
    s_cfg.manufacturer = rom_str(s_manufacturer);
    s_cfg.product = rom_str(s_product);
    s_cfg.serial = rom_str(s_serial);

    nyausb_conformance_init(&s_conf);
    functions[0] = &s_conf.function;

    s_backend = nyausb_backend_wch32v307();
    status = nyausb_init(&s_dev, &s_backend, &s_cfg, functions, 1u);
    if (status != NYAUSB_OK) {
        error_loop();
    }
    status = nyausb_set_connected(&s_dev, true);
    if (status != NYAUSB_OK) {
        error_loop();
    }

    for (;;) {
        nyausb_task(&s_dev);
    }
}
