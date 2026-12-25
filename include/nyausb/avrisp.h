/*
 * nyausb - AVRISP mkII (V2 protocol) programmer function over bulk USB.
 *
 * One vendor-specific interface (class 0xFF) with a bulk OUT endpoint and a
 * bulk IN endpoint, 64 bytes each. Requests are AVRISP mkII V2 protocol
 * command packets; responses are returned on the bulk IN endpoint.
 */
#ifndef NYAUSB_AVRISP_H
#define NYAUSB_AVRISP_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/config.h"
#include "nyausb/device.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NYAUSB_AVRISP_PACKET_SIZE 64u
#define NYAUSB_AVRISP_MAX_BUFFER 280u
#define NYAUSB_AVRISP_DEFAULT_POLL_LIMIT 100000u

/* Parameter indices used internally by the parameter table. */
enum {
    NYAUSB_AVRISP_PARAM_BUILD_LOW = 0,
    NYAUSB_AVRISP_PARAM_BUILD_HIGH,
    NYAUSB_AVRISP_PARAM_HW_VERSION,
    NYAUSB_AVRISP_PARAM_SW_MAJOR,
    NYAUSB_AVRISP_PARAM_SW_MINOR,
    NYAUSB_AVRISP_PARAM_VTARGET,
    NYAUSB_AVRISP_PARAM_SCK_DURATION,
    NYAUSB_AVRISP_PARAM_RESET_POLARITY,
    NYAUSB_AVRISP_PARAM_STATUS_TGT_CONN,
    NYAUSB_AVRISP_PARAM_DISCHARGE_DELAY,
    NYAUSB_AVRISP_PARAM_COUNT
};

/*
 * Low-level ISP target callback table provided by the application.
 *
 * transfer:     full-duplex SPI byte exchange (returns MISO byte).
 * set_reset:    drive/release target RESET. asserted=true means "put the
 *               target into reset". polarity is the host-set
 *               PARAM_RESET_POLARITY value: 1 = active-low target RESET
 *               (drive low to assert), 0 = active-high. When asserted=false,
 *               release the line (high-Z/input if possible).
 * set_sck:      optional; apply host SCK duration parameter before entering
 *               programming mode.
 * enable:       optional; called with true after entering programming mode and
 *               with false after leaving it (enable/disable SPI peripheral).
 * delay_ms:     optional millisecond delay used by ISP timing parameters.
 *
 * PDI/XPROG callbacks (optional, for XMEGA via AVRISP mkII XPROG protocol):
 * pdi_connect:  configure PDI_CLK/PDI_DATA, hold DATA high >90 ns and send
 *               idle frames (>=16 PDI clocks with data high), leave in TX.
 * pdi_disconnect: release PDI pins to high-Z.
 * pdi_send:     send one PDI frame (start, 8 data bits LSB-first, even
 *               parity, 2 stop bits; idle bits before the frame are allowed).
 *               Must handle TX/RX direction turn-around and guard time
 *               (PDI_CTRL=0x02 -> 32 bit times). Returns false on failure.
 * pdi_recv:     switch to RX, clock one PDI frame and store its data byte.
 *               Returns false on timeout or parity/stop-bit error.
 * pdi_lock:     optional; called before a multi-frame PDI transaction (e.g.
 *               prep NVM + ST ptr + REPEAT + LD + all response bytes) so the
 *               caller can keep interrupts/preemption off across byte gaps.
 * pdi_unlock:   optional; paired with pdi_lock.
 */
typedef struct nyausb_avrisp_callbacks {
    uint8_t (*transfer)(void *user, uint8_t out);
    void (*set_reset)(void *user, bool asserted, uint8_t polarity);
    void (*set_sck)(void *user, uint8_t sck_duration);
    void (*enable)(void *user, bool enabled);
    void (*delay_ms)(void *user, uint16_t ms);
    void (*pdi_connect)(void *user);
    void (*pdi_disconnect)(void *user);
    bool (*pdi_send)(void *user, uint8_t byte);
    bool (*pdi_recv)(void *user, uint8_t *byte);
    void (*pdi_lock)(void *user);
    void (*pdi_unlock)(void *user);
} nyausb_avrisp_callbacks_t;

typedef struct nyausb_avrisp_config {
    nyausb_rom_t interface_string; /* optional */
    uint8_t build_number_low;
    uint8_t build_number_high;
    uint8_t hw_version;
    uint8_t sw_major;
    uint8_t sw_minor;
    uint8_t vtarget;          /* target voltage in 0.1 V units, e.g. 50 = 5.0 V */
    uint8_t sck_duration;     /* host SCK duration table index */
    uint8_t reset_polarity;   /* 1 = active-low target RESET */
    uint8_t discharge_delay;
    uint32_t poll_limit;      /* max busy/poll iterations; 0 = default */
} nyausb_avrisp_config_t;

typedef struct nyausb_avrisp nyausb_avrisp_t;

struct nyausb_avrisp {
    nyausb_function_t function;
    void *user;
    nyausb_avrisp_config_t config;
    nyausb_avrisp_callbacks_t callbacks;
    uint8_t interface_string_index;
    uint8_t interface;
    uint8_t active;
    uint8_t in_busy;
    uint8_t out_busy;
    uint8_t drop_zlp;
    uint8_t discarding;
    uint8_t discard_cmd;
    uint8_t discard_status;
    uint8_t must_load_extended;
    uint8_t tx_zlp;
    uint8_t tx_is_zlp;
    uint8_t xprog_mode;
    uint8_t xprog_active;
    uint8_t xprog_nvmcmd_reg;
    uint8_t xprog_nvmcsr_reg;
    uint16_t last_in_len;
    uint16_t xprog_eeprom_page_size;
    uint32_t xprog_nvm_base;
    uint32_t address;
    uint32_t poll_limit;
    uint8_t params[NYAUSB_AVRISP_PARAM_COUNT];
    uint8_t rx_buf[NYAUSB_AVRISP_MAX_BUFFER];
    uint16_t rx_len;
    uint16_t rx_expected;
    uint8_t tx_buf[NYAUSB_AVRISP_MAX_BUFFER];
    uint16_t tx_len;
    uint16_t tx_off;
    nyausb_ep_t *ep_in;
    nyausb_ep_t *ep_out;
};

/* Fills config with defaults (SW 1.0, VTARGET 3.3 V, SCK index 6, reset active-low). */
void nyausb_avrisp_config_defaults(nyausb_avrisp_config_t *config);

void nyausb_avrisp_init(nyausb_avrisp_t *avr, void *user,
                        const nyausb_avrisp_config_t *config,
                        const nyausb_avrisp_callbacks_t *callbacks);

bool nyausb_avrisp_is_configured(const nyausb_avrisp_t *avr);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_AVRISP_H */
