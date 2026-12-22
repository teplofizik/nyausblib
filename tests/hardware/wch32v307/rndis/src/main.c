/*
 * nyausb CH32V307 RNDIS USB-Ethernet dongle firmware.
 *
 * Board: CH32V307VCT6, HSE 8 MHz, USBFS 48 MHz, internal 10BASE-T Ethernet
 * PHY. VID:PID 1209:000C ("nyausb RNDIS"). Ethernet frames received from the
 * host over RNDIS bulk OUT are transmitted on the Ethernet MAC/PHY, and frames
 * received from Ethernet are sent to the host over RNDIS bulk IN.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ch32v30x.h"
#include "debug.h"
#include "nyausb/nyausb.h"
#include "nyausb/rndis.h"
#include "nyausb_backend_wch32v307.h"
#include "eth10.h"

static const char s_manufacturer[] = "nyausb";
static const char s_product[] = "nyausb RNDIS";
static const char s_serial[] = "WCH32V307-RNDIS";
static const uint8_t s_mac[6] = { 0x02u, 0x12u, 0x09u, 0x00u, 0x0Bu, 0x04u };

static nyausb_rndis_t s_rndis;
static nyausb_device_t s_dev;
static nyausb_backend_t s_backend;
static nyausb_device_config_t s_cfg;

/* Ethernet -> USB pending frame (kept while nyausb_rndis_send() is busy). */
static uint8_t s_rx_pending[NYAUSB_RNDIS_BUFFER_SIZE] __attribute__((aligned(4)));
static uint16_t s_rx_pending_len;
static uint8_t s_eth_link;

/* Frame counters (readable through the debugger). */
volatile uint32_t g_rndis_rx_to_usb;
volatile uint32_t g_rndis_rx_drop;
volatile uint32_t g_rndis_usb_to_tx;
volatile uint32_t g_rndis_usb_tx_drop;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

/* USB host -> Ethernet: called from nyausb_task() context, frame is valid
 * only during the call and is copied into the ETH TX descriptor buffer. */
static void cb_frame_rx(nyausb_rndis_t *rndis, void *user,
                        const uint8_t *frame, uint16_t len)
{
    (void)rndis;
    (void)user;
    if (eth10_tx(frame, len)) {
        g_rndis_usb_to_tx++;
    } else {
        g_rndis_usb_tx_drop++;
    }
}

static void error_loop(void)
{
    for (;;) {
    }
}

int main(void)
{
    nyausb_rndis_config_t rc;
    nyausb_function_t *functions[1];
    nyausb_status_t status;
    uint32_t link_poll = 0u;

    SystemCoreClockUpdate();
    Delay_Init();

    eth10_init(s_mac);

    memset(&rc, 0, sizeof(rc));
    nyausb_rndis_config_defaults(&rc);
    memcpy(rc.mac, s_mac, 6u);
    rc.interface_string = rom_str("RNDIS");
    nyausb_rndis_callbacks_t cb;

    memset(&cb, 0, sizeof(cb));
    cb.frame_rx = cb_frame_rx;
    nyausb_rndis_init(&s_rndis, NULL, &rc, &cb);
    /* Keep link_up = 1: the RNDIS virtual Ethernet link is always present. */

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.vid = 0x1209u;
    s_cfg.pid = 0x000Cu;
    s_cfg.bcd_device = 0x0100u;
    s_cfg.device_class = 0xEFu;
    s_cfg.device_subclass = 0x02u;
    s_cfg.device_protocol = 0x01u;
    s_cfg.max_power = 50u;
    s_cfg.manufacturer = rom_str(s_manufacturer);
    s_cfg.product = rom_str(s_product);
    s_cfg.serial = rom_str(s_serial);

    functions[0] = &s_rndis.function;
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

        if (++link_poll >= 50000u) {
            link_poll = 0u;
            eth10_poll();
            if (eth10_link_up() != s_eth_link) {
                s_eth_link = eth10_link_up() ? 1u : 0u;
                if (s_eth_link == 0u) {
                    s_rx_pending_len = 0u;
                }
            }
        }

        /* Ethernet -> USB. Pull a frame only if we have room to hold it. */
        if (s_eth_link != 0u && s_rx_pending_len == 0u &&
            nyausb_rndis_is_configured(&s_rndis)) {
            uint32_t n = eth10_rx(s_rx_pending);
            if (n >= 14u && n <= (uint32_t)NYAUSB_RNDIS_FRAME_MAX) {
                s_rx_pending_len = (uint16_t)n;
            }
        }
        if (s_rx_pending_len != 0u) {
            nyausb_status_t st = nyausb_rndis_send(&s_rndis, s_rx_pending,
                                                    s_rx_pending_len);
            if (st == NYAUSB_OK) {
                s_rx_pending_len = 0u;
                g_rndis_rx_to_usb++;
            } else if (st != NYAUSB_ERR_BUSY) {
                s_rx_pending_len = 0u;
                g_rndis_rx_drop++;
            }
        }
    }
}
