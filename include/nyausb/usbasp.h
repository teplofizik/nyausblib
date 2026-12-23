/*
 * nyausb - USBasp (and TPI) programmer function over vendor control requests.
 *
 * Implements the USBasp firmware protocol (fischl.de / nerdralph improved
 * firmware) including the TPI extension for tinyAVR devices (ATtiny4/5/9/10/
 * 20/40). All requests are vendor requests with recipient DEVICE on EP0:
 *   - IN  (bmRequestType 0xC0): commands and read data stages;
 *   - OUT (bmRequestType 0x40): flash/EEPROM/TPI block write data stages.
 * No non-control endpoints are used.
 *
 * Low-level wire operations (ISP SPI/RESET/SCK and TPI single-wire framing)
 * are provided by the application through callbacks.
 */
#ifndef NYAUSB_USBASP_H
#define NYAUSB_USBASP_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/config.h"
#include "nyausb/device.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NYAUSB_USBASP_MAX_TRANSFER 256u
#define NYAUSB_USBASP_DEFAULT_POLL_LIMIT 100000u

/* USBASP_FUNC_GETCAPABILITIES bits. */
#define NYAUSB_USBASP_CAP_TPI 0x00000001u
#define NYAUSB_USBASP_CAP_3MHZ 0x01000000u

/* USBASP_FUNC_SETISPSCK options. */
#define NYAUSB_USBASP_SCK_AUTO 0u
#define NYAUSB_USBASP_SCK_500 1u
#define NYAUSB_USBASP_SCK_1K 2u
#define NYAUSB_USBASP_SCK_2K 3u
#define NYAUSB_USBASP_SCK_4K 4u
#define NYAUSB_USBASP_SCK_8K 5u
#define NYAUSB_USBASP_SCK_16K 6u
#define NYAUSB_USBASP_SCK_32K 7u
#define NYAUSB_USBASP_SCK_93K 8u
#define NYAUSB_USBASP_SCK_187K 9u
#define NYAUSB_USBASP_SCK_375K 10u
#define NYAUSB_USBASP_SCK_750K 11u
#define NYAUSB_USBASP_SCK_1500K 12u
#define NYAUSB_USBASP_SCK_3000K 13u

/*
 * Low-level target callbacks provided by the application.
 *
 * ISP:
 *   isp_enable(enabled)     - true: configure SCK/MOSI/RESET as outputs and
 *                             enable MISO pull-up; false: release pins to
 *                             high-Z and disable pull-ups.
 *   isp_set_reset(asserted) - drive active-low target RESET: true = low
 *                             (reset asserted), false = high. Outputs enabled.
 *   isp_set_sck(option)     - select SCK speed; option is a concrete value
 *                             1..13 (NYAUSB_USBASP_SCK_*); AUTO (0) is
 *                             resolved by the function before calling.
 *   isp_transfer(out)       - SPI mode 0, MSB-first byte exchange; returns
 *                             MISO byte.
 * TPI:
 *   tpi_connect(delay)      - configure TPICLK/TPIDATA (open-drain/pull-up)
 *                             and RESET, run the TPI activation sequence
 *                             (reset pulse) and 32 initial clocks with data
 *                             high, using the host-supplied delay value.
 *   tpi_disconnect()        - reset pulse and release TPI pins to high-Z.
 *   tpi_send(byte)          - send one TPI frame: start (0), 8 data bits
 *                             LSB-first, even parity, 2 stop bits (1).
 *   tpi_recv()              - receive one TPI frame; waits for start bit,
 *                             returns 0 on timeout or parity error.
 * Common:
 *   delay_ms(ms)            - millisecond delay (optional).
 */
typedef struct nyausb_usbasp_callbacks {
    void (*isp_enable)(void *user, bool enabled);
    void (*isp_set_reset)(void *user, bool asserted);
    void (*isp_set_sck)(void *user, uint8_t option);
    uint8_t (*isp_transfer)(void *user, uint8_t out);
    void (*tpi_connect)(void *user, uint16_t delay);
    void (*tpi_disconnect)(void *user);
    void (*tpi_send)(void *user, uint8_t byte);
    uint8_t (*tpi_recv)(void *user);
    void (*delay_ms)(void *user, uint16_t ms);
} nyausb_usbasp_callbacks_t;

typedef struct nyausb_usbasp_config {
    nyausb_rom_t interface_string; /* optional */
    uint32_t capabilities;         /* default NYAUSB_USBASP_CAP_TPI */
    uint32_t poll_limit;           /* TPI NVM busy polls; 0 = default */
} nyausb_usbasp_config_t;

typedef struct nyausb_usbasp nyausb_usbasp_t;

struct nyausb_usbasp {
    nyausb_function_t function;
    void *user;
    nyausb_usbasp_config_t config;
    nyausb_usbasp_callbacks_t callbacks;
    uint8_t interface_string_index;
    uint8_t interface;
    uint8_t active;
    uint8_t isp_connected;
    uint8_t address_newmode;
    uint8_t hiaddr;
    uint8_t block_flags;
    uint8_t pending_cmd;
    uint8_t sck_option;
    uint16_t page_size;
    uint16_t page_counter;
    uint16_t tpi_delay;
    uint32_t address;
    uint32_t poll_limit;
    uint8_t buf[NYAUSB_USBASP_MAX_TRANSFER];
};

void nyausb_usbasp_config_defaults(nyausb_usbasp_config_t *config);

void nyausb_usbasp_init(nyausb_usbasp_t *usbasp, void *user,
                        const nyausb_usbasp_config_t *config,
                        const nyausb_usbasp_callbacks_t *callbacks);

bool nyausb_usbasp_is_configured(const nyausb_usbasp_t *usbasp);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_USBASP_H */
