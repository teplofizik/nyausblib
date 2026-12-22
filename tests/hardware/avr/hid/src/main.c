/*
 * nyausb ATmega32U4 (Arduino Pro Micro 16 MHz) vendor-defined HID firmware.
 *
 * VID:PID 1209:0004. One HID interface with interrupt IN/OUT, 8-byte
 * unnumbered Input/Output/Feature reports. Output reports received on the
 * interrupt OUT endpoint are echoed back as Input reports; Feature reports
 * are stored and returned via GET_REPORT/SET_REPORT.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <avr/io.h>
#include <avr/interrupt.h>
#include <avr/pgmspace.h>

#include "nyausb/nyausb.h"
#include "nyausb_backend_atmega32u4.h"

static const uint8_t s_report_desc[] PROGMEM = {
    0x06u, 0x00u, 0xFFu, /* Usage Page (Vendor-Defined 0xFF00) */
    0x09u, 0x01u,        /* Usage (Vendor 1) */
    0xA1u, 0x01u,        /* Collection (Application) */
    0x09u, 0x01u,        /* Usage (Vendor 1) */
    0x15u, 0x00u,        /* Logical Minimum (0) */
    0x26u, 0xFFu, 0x00u, /* Logical Maximum (255) */
    0x75u, 0x08u,        /* Report Size (8) */
    0x95u, 0x08u,        /* Report Count (8) */
    0x81u, 0x02u,        /* Input (Data,Var,Abs) */
    0x09u, 0x02u,        /* Usage (Vendor 2) */
    0x95u, 0x08u,        /* Report Count (8) */
    0x91u, 0x02u,        /* Output (Data,Var,Abs) */
    0x09u, 0x03u,        /* Usage (Vendor 3) */
    0x95u, 0x08u,        /* Report Count (8) */
    0xB1u, 0x02u,        /* Feature (Data,Var,Abs) */
    0xC0u                /* End Collection */
};

static const char s_manufacturer[] PROGMEM = "nyausb";
static const char s_product[] PROGMEM = "nyausb HID";
static const char s_serial[] PROGMEM = "ATmega32U4-HID";

static nyausb_hid_t s_hid;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

static volatile uint8_t s_echo_pending;
static volatile uint8_t s_echo_buf[8];
static uint8_t s_feature[8] = {0x10u, 0x11u, 0x12u, 0x13u,
                               0x14u, 0x15u, 0x16u, 0x17u};

static void error_loop(void)
{
    for (;;) {
    }
}

static void queue_echo(const uint8_t *data, uint16_t len)
{
    if (len == 8u) {
        memcpy((void *)s_echo_buf, data, 8u);
        s_echo_pending = 1u;
    }
}

static void cb_in_done(nyausb_hid_t *hid, void *user, nyausb_status_t status,
                       uint16_t transferred)
{
    (void)hid;
    (void)user;
    (void)status;
    (void)transferred;
}

static void cb_out_ready(nyausb_hid_t *hid, void *user, const uint8_t *data,
                         uint16_t len)
{
    (void)hid;
    (void)user;
    queue_echo(data, len);
}

static uint16_t cb_get_report(nyausb_hid_t *hid, void *user,
                              uint8_t report_type, uint8_t report_id,
                              uint8_t *buf, uint16_t max_len)
{
    (void)hid;
    (void)user;
    (void)report_id;
    if (report_type != NYAUSB_HID_REPORT_FEATURE || max_len < 8u) {
        return 0u;
    }
    memcpy(buf, s_feature, 8u);
    return 8u;
}

static void cb_set_report(nyausb_hid_t *hid, void *user, uint8_t report_type,
                          uint8_t report_id, const uint8_t *data,
                          uint16_t len)
{
    (void)hid;
    (void)user;
    (void)report_id;
    if (report_type == NYAUSB_HID_REPORT_FEATURE && len == 8u) {
        memcpy(s_feature, data, 8u);
    } else if (report_type == NYAUSB_HID_REPORT_OUTPUT) {
        queue_echo(data, len);
    }
}

int main(void)
{
    nyausb_hid_config_t hc;
    nyausb_function_t *functions[1];
    nyausb_status_t status;

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x0004u;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.max_power = 50u;
    s_cfg.manufacturer = nyausb_rom_progmem(s_manufacturer,
                                            (uint16_t)(sizeof(s_manufacturer) - 1u));
    s_cfg.product = nyausb_rom_progmem(s_product,
                                       (uint16_t)(sizeof(s_product) - 1u));
    s_cfg.serial = nyausb_rom_progmem(s_serial,
                                      (uint16_t)(sizeof(s_serial) - 1u));

    memset(&hc, 0, sizeof(hc));
    hc.report_desc = nyausb_rom_progmem(s_report_desc,
                                        (uint16_t)sizeof(s_report_desc));
    hc.subclass = NYAUSB_HID_SUBCLASS_NONE;
    hc.protocol = NYAUSB_HID_PROTOCOL_NONE;
    hc.in_max_packet = 8u;
    hc.out_max_packet = 8u;
    hc.interval = 10u;
    nyausb_hid_callbacks_t cb;

    memset(&cb, 0, sizeof(cb));
    cb.in_done = cb_in_done;
    cb.out_ready = cb_out_ready;
    cb.get_report = cb_get_report;
    cb.set_report = cb_set_report;
    nyausb_hid_init(&s_hid, NULL, &hc, &cb);
    functions[0] = &s_hid.function;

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
        if (s_echo_pending != 0u && !nyausb_hid_in_busy(&s_hid) &&
            nyausb_hid_is_configured(&s_hid)) {
            uint8_t data[8];
            memcpy(data, (const void *)s_echo_buf, 8u);
            s_echo_pending = 0u;
            (void)nyausb_hid_write(&s_hid, data, 8u);
        }
    }
}
