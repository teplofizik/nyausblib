/*
 * nyausb - portable CMSIS-DAP (HID v1) debug probe function.
 *
 * Implements the CMSIS-DAP HID command protocol (DAP_Info, DAP_Connect,
 * DAP_Transfer/TransferBlock, SWJ/SWD/JTAG commands) and delegates the
 * physical SWD/JTAG wire operations to application callbacks. The function
 * owns one vendor-defined HID interface with 64-byte interrupt IN/OUT reports
 * (CMSIS-DAP USB HID v1).
 */
#ifndef NYAUSB_CMSIS_DAP_H
#define NYAUSB_CMSIS_DAP_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/config.h"
#include "nyausb/device.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NYAUSB_CMSIS_DAP_PACKET_SIZE 64u
#define NYAUSB_CMSIS_DAP_MAX_JTAG_DEVICES 8u

/* Debug ports (DAP_Connect / DAP_Info). */
#define NYAUSB_CMSIS_DAP_PORT_AUTODETECT 0u
#define NYAUSB_CMSIS_DAP_PORT_DISABLED 0u
#define NYAUSB_CMSIS_DAP_PORT_SWD 1u
#define NYAUSB_CMSIS_DAP_PORT_JTAG 2u

/* Capability bits (DAP_Info capabilities). */
#define NYAUSB_CMSIS_DAP_CAP_SWD 0x01u
#define NYAUSB_CMSIS_DAP_CAP_JTAG 0x02u

/* SWJ pin bits (DAP_SWJ_Pins / set_pins). */
#define NYAUSB_CMSIS_DAP_PIN_SWCLK_TCK (1u << 0)
#define NYAUSB_CMSIS_DAP_PIN_SWDIO_TMS (1u << 1)
#define NYAUSB_CMSIS_DAP_PIN_TDI (1u << 2)
#define NYAUSB_CMSIS_DAP_PIN_TDO (1u << 3)
#define NYAUSB_CMSIS_DAP_PIN_NTRST (1u << 5)
#define NYAUSB_CMSIS_DAP_PIN_NRESET (1u << 7)

/* LED indices (DAP_HostStatus). */
#define NYAUSB_CMSIS_DAP_LED_CONNECTED 0u
#define NYAUSB_CMSIS_DAP_LED_RUNNING 1u

/* DAP_Transfer request bits. */
#define NYAUSB_CMSIS_DAP_XFER_APNDP (1u << 0)
#define NYAUSB_CMSIS_DAP_XFER_RNW (1u << 1)
#define NYAUSB_CMSIS_DAP_XFER_A2 (1u << 2)
#define NYAUSB_CMSIS_DAP_XFER_A3 (1u << 3)
#define NYAUSB_CMSIS_DAP_XFER_MATCH_VALUE (1u << 4)
#define NYAUSB_CMSIS_DAP_XFER_MATCH_MASK (1u << 5)

/* DAP_Transfer response ACK bits (callback return value). */
#define NYAUSB_CMSIS_DAP_ACK_OK (1u << 0)
#define NYAUSB_CMSIS_DAP_ACK_WAIT (1u << 1)
#define NYAUSB_CMSIS_DAP_ACK_FAULT (1u << 2)
#define NYAUSB_CMSIS_DAP_ACK_ERROR (1u << 3)
#define NYAUSB_CMSIS_DAP_ACK_MISMATCH (1u << 4)

#define NYAUSB_CMSIS_DAP_OK 0u
#define NYAUSB_CMSIS_DAP_ERROR 0xFFu

typedef struct nyausb_cmsis_dap nyausb_cmsis_dap_t;

typedef struct nyausb_cmsis_dap_config {
    nyausb_rom_t vendor;           /* DAP_Info vendor (default "nyausb") */
    nyausb_rom_t product;          /* DAP_Info product (default "CMSIS-DAP") */
    nyausb_rom_t serial;           /* DAP_Info serial (default "0000") */
    nyausb_rom_t fw_version;       /* DAP_Info firmware version (default "1.0") */
    nyausb_rom_t device_vendor;    /* optional fixed target vendor */
    nyausb_rom_t device_name;      /* optional fixed target name */
    nyausb_rom_t interface_string; /* optional UTF-8 interface string */
    uint8_t capabilities;          /* CAP_*; 0 = auto from callbacks */
    uint8_t jtag_dev_count;        /* max JTAG devices, 0 -> 1, <= 8 */
    uint8_t interval;              /* HID interval, 0 -> 1 ms */
} nyausb_cmsis_dap_config_t;

typedef struct nyausb_cmsis_dap_callbacks {
    /*
     * Configure SWJ pins for port (0 = disabled/high-Z, 1 = SWD, 2 = JTAG).
     * Return the selected port, or 0 if not supported. Required.
     */
    uint8_t (*connect)(nyausb_cmsis_dap_t *dap, void *user, uint8_t port);

    /*
     * Drive output pins selected by 'select' to levels in 'value' and return
     * the current sampled pin levels (same NYAUSB_CMSIS_DAP_PIN_* bits).
     * Required.
     */
    uint8_t (*set_pins)(nyausb_cmsis_dap_t *dap, void *user,
                        uint8_t value, uint8_t select);

    /* Set SWJ clock in Hz; required. */
    nyausb_status_t (*set_clock)(nyausb_cmsis_dap_t *dap, void *user,
                                 uint32_t hz);

    /* Shift count bits LSB-first on SWDIO/TMS + SWCLK/TCK; required. */
    void (*swj_sequence)(nyausb_cmsis_dap_t *dap, void *user,
                         uint32_t count, const uint8_t *data);

    /*
     * Perform one SWD transfer. request is A[3:2]|RnW|APnDP
     * (NYAUSB_CMSIS_DAP_XFER_*). Return ACK bits
     * (NYAUSB_CMSIS_DAP_ACK_*). For writes *data is input; for reads store
     * value if data != NULL. Required for SWD.
     */
    uint8_t (*swd_transfer)(nyausb_cmsis_dap_t *dap, void *user,
                            uint32_t request, uint32_t *data);

    /* Optional SWD turnaround (1..4) and data-phase configuration. */
    void (*swd_configure)(nyausb_cmsis_dap_t *dap, void *user,
                          uint8_t turnaround, bool data_phase);

    /* JTAG wire operations; all required for JTAG capability. */
    void (*jtag_sequence)(nyausb_cmsis_dap_t *dap, void *user, uint8_t info,
                          const uint8_t *tdi, uint8_t *tdo);
    void (*jtag_ir)(nyausb_cmsis_dap_t *dap, void *user, uint32_t ir);
    uint32_t (*jtag_idcode)(nyausb_cmsis_dap_t *dap, void *user);
    void (*jtag_write_abort)(nyausb_cmsis_dap_t *dap, void *user,
                             uint32_t data);
    uint8_t (*jtag_transfer)(nyausb_cmsis_dap_t *dap, void *user,
                             uint32_t request, uint32_t *data);

    /* Delay in microseconds (DAP_Delay and DAP_SWJ_Pins wait). */
    void (*delay_us)(nyausb_cmsis_dap_t *dap, void *user, uint32_t us);

    /* Optional LED control. */
    void (*led)(nyausb_cmsis_dap_t *dap, void *user, uint8_t led, bool on);

    /* Optional DAP_ResetTarget hook returning target reset status byte. */
    uint8_t (*reset_target)(nyausb_cmsis_dap_t *dap, void *user);
} nyausb_cmsis_dap_callbacks_t;

struct nyausb_cmsis_dap {
    /* Function instance passed to nyausb_init(): &dap->function. */
    nyausb_function_t function;

    void *user;
    nyausb_cmsis_dap_config_t config;
    nyausb_cmsis_dap_callbacks_t callbacks;

    /* internal */
    uint8_t interface_string_index;
    uint8_t interface;
    uint8_t active;
    uint8_t in_busy;
    uint8_t out_busy;
    uint8_t debug_port;
    uint8_t capabilities;
    uint8_t idle;
    uint8_t protocol;
    uint8_t feature;
    uint8_t transfer_idle_cycles;
    uint8_t swd_turnaround;
    uint8_t swd_data_phase;
    uint8_t jtag_count;
    uint8_t jtag_index;
    uint8_t resp_pending;
    uint8_t resp_len;
    uint16_t retry_count;
    uint16_t match_retry;
    uint32_t match_mask;
    uint8_t jtag_ir_length[NYAUSB_CMSIS_DAP_MAX_JTAG_DEVICES];
    uint16_t jtag_ir_before[NYAUSB_CMSIS_DAP_MAX_JTAG_DEVICES];
    uint16_t jtag_ir_after[NYAUSB_CMSIS_DAP_MAX_JTAG_DEVICES];
    uint8_t hid_desc[9];
    nyausb_ep_t *ep_in;
    nyausb_ep_t *ep_out;
    uint8_t ctrl_buf[NYAUSB_CMSIS_DAP_PACKET_SIZE];
    uint8_t out_buf[NYAUSB_CMSIS_DAP_PACKET_SIZE];
    uint8_t in_buf[NYAUSB_CMSIS_DAP_PACKET_SIZE];
    uint8_t resp_buf[NYAUSB_CMSIS_DAP_PACKET_SIZE];
};

/* Initialize the function before nyausb_init(); config/callbacks are copied. */
void nyausb_cmsis_dap_init(nyausb_cmsis_dap_t *dap, void *user,
                           const nyausb_cmsis_dap_config_t *config,
                           const nyausb_cmsis_dap_callbacks_t *callbacks);

bool nyausb_cmsis_dap_is_configured(const nyausb_cmsis_dap_t *dap);
uint8_t nyausb_cmsis_dap_port(const nyausb_cmsis_dap_t *dap);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_CMSIS_DAP_H */
