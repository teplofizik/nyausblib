/*
 * nyausb - portable USB device logic
 *
 * CDC-ACM function (Abstract Control Model virtual serial port).
 *
 * Descriptors: IAD + communication interface + data interface, interrupt IN
 * notification endpoint (16 bytes), bulk IN and bulk OUT (64 bytes each in
 * full speed). Class requests: SET_LINE_CODING, GET_LINE_CODING,
 * SET_CONTROL_LINE_STATE. Serial State notifications are sent through
 * nyausb_cdc_acm_notify_serial_state().
 */
#ifndef NYAUSB_CDC_ACM_H
#define NYAUSB_CDC_ACM_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/config.h"
#include "nyausb/device.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NYAUSB_CDC_ACM_DATA_PACKET_SIZE 64u
#define NYAUSB_CDC_ACM_NOTIFY_PACKET_SIZE 16u
#define NYAUSB_CDC_ACM_NOTIFY_INTERVAL 16u
#define NYAUSB_CDC_ACM_NOTIFY_DATA_SIZE 10u

#if NYAUSB_CDC_ACM_RX_BUFFER_SIZE < 64
#error "NYAUSB_CDC_ACM_RX_BUFFER_SIZE must be at least 64"
#endif
#if NYAUSB_CDC_ACM_TX_BUFFER_SIZE < 64
#error "NYAUSB_CDC_ACM_TX_BUFFER_SIZE must be at least 64"
#endif

/* Serial State notification bits (CDC PSTN 1.2, table 31). */
#define NYAUSB_CDC_SERIAL_STATE_DCD 0x0001u
#define NYAUSB_CDC_SERIAL_STATE_DSR 0x0002u
#define NYAUSB_CDC_SERIAL_STATE_BREAK 0x0004u
#define NYAUSB_CDC_SERIAL_STATE_RING 0x0008u
#define NYAUSB_CDC_SERIAL_STATE_FRAMING 0x0010u
#define NYAUSB_CDC_SERIAL_STATE_PARITY 0x0020u
#define NYAUSB_CDC_SERIAL_STATE_OVERRUN 0x0040u

/* Line Coding fields. */
#define NYAUSB_CDC_STOP_BITS_1 0u
#define NYAUSB_CDC_STOP_BITS_1_5 1u
#define NYAUSB_CDC_STOP_BITS_2 2u

#define NYAUSB_CDC_PARITY_NONE 0u
#define NYAUSB_CDC_PARITY_ODD 1u
#define NYAUSB_CDC_PARITY_EVEN 2u
#define NYAUSB_CDC_PARITY_MARK 3u
#define NYAUSB_CDC_PARITY_SPACE 4u

/* Control line state bits (wValue of SET_CONTROL_LINE_STATE). */
#define NYAUSB_CDC_LINE_STATE_DTR 0x01u
#define NYAUSB_CDC_LINE_STATE_RTS 0x02u

typedef struct nyausb_cdc_line_coding {
    uint32_t bit_rate;
    uint8_t stop_bits;
    uint8_t parity;
    uint8_t data_bits;
} nyausb_cdc_line_coding_t;

typedef struct nyausb_cdc_acm nyausb_cdc_acm_t;

typedef struct nyausb_cdc_acm_config {
    /* Optional UTF-8 interface string for both interfaces (size 0 = none). */
    nyausb_rom_t interface_string;
} nyausb_cdc_acm_config_t;

typedef struct nyausb_cdc_acm_callbacks {
    /* DTR/RTS changed via SET_CONTROL_LINE_STATE. */
    void (*line_state)(nyausb_cdc_acm_t *cdc, void *user,
                       bool dtr, bool rts);
    /* Line coding changed via SET_LINE_CODING and passed validation. */
    void (*line_coding)(nyausb_cdc_acm_t *cdc, void *user,
                        const nyausb_cdc_line_coding_t *coding);
    /* New data has been placed into the RX ring buffer. */
    void (*rx_ready)(nyausb_cdc_acm_t *cdc, void *user);
    /* A TX bulk transfer completed successfully. */
    void (*tx_done)(nyausb_cdc_acm_t *cdc, void *user);
    /* A notification transfer completed (status is NYAUSB_XFER_*). */
    void (*notify_done)(nyausb_cdc_acm_t *cdc, void *user,
                        nyausb_status_t status);
} nyausb_cdc_acm_callbacks_t;

struct nyausb_cdc_acm {
    /* Function instance passed to nyausb_init(): &cdc->function. */
    nyausb_function_t function;

    void *user;
    nyausb_cdc_acm_config_t config;
    nyausb_cdc_acm_callbacks_t callbacks;

    /* internal */
    uint8_t interface_string_index;
    uint8_t comm_interface;
    uint8_t data_interface;
    uint8_t active;
    uint8_t line_state;
    uint8_t rx_busy;
    uint8_t tx_busy;
    uint8_t tx_zlp;
    uint8_t notify_busy;
    uint8_t line_coding[7];
    uint8_t line_coding_rx[7];
    nyausb_ep_t *ep_notify;
    nyausb_ep_t *ep_in;
    nyausb_ep_t *ep_out;

    uint8_t rx_buf[NYAUSB_CDC_ACM_RX_BUFFER_SIZE];
    uint16_t rx_head;
    uint16_t rx_tail;
    uint16_t rx_count;

    uint8_t tx_buf[NYAUSB_CDC_ACM_TX_BUFFER_SIZE];
    uint16_t tx_head;
    uint16_t tx_tail;
    uint16_t tx_count;

    uint8_t rx_ep_buf[NYAUSB_CDC_ACM_DATA_PACKET_SIZE];
    uint8_t tx_ep_buf[NYAUSB_CDC_ACM_DATA_PACKET_SIZE];
    uint8_t notify_buf[NYAUSB_CDC_ACM_NOTIFY_DATA_SIZE];
};

/*
 * Initialize the function object and its default state (115200 8N1).
 * Call before nyausb_init(); config and callbacks are copied into the object
 * (either pointer may be NULL). Pass &cdc->function to nyausb_init().
 */
void nyausb_cdc_acm_init(nyausb_cdc_acm_t *cdc, void *user,
                         const nyausb_cdc_acm_config_t *config,
                         const nyausb_cdc_acm_callbacks_t *callbacks);

/*
 * Queue application data for transmission. Returns the number of bytes
 * accepted (may be less than len when the TX ring is full, or 0 when the
 * function is not configured).
 */
uint16_t nyausb_cdc_acm_write(nyausb_cdc_acm_t *cdc,
                              const void *data, uint16_t len);

/*
 * Read received data into buf. Returns the number of bytes copied (0 when no
 * data is available). Reading frees RX space and re-arms the OUT endpoint.
 */
uint16_t nyausb_cdc_acm_read(nyausb_cdc_acm_t *cdc,
                             void *buf, uint16_t max_len);

/*
 * Number of bytes currently available in the RX ring / free space in the TX
 * ring. Bytes already handed to an in-flight transfer are not part of the TX
 * ring and do not reduce tx_available().
 */
uint16_t nyausb_cdc_acm_rx_available(const nyausb_cdc_acm_t *cdc);
uint16_t nyausb_cdc_acm_tx_available(const nyausb_cdc_acm_t *cdc);

/*
 * Try to resume transmission (for example after a failed transfer or after
 * the host cleared ENDPOINT_HALT). Normal writes start transmission
 * automatically.
 */
nyausb_status_t nyausb_cdc_acm_flush(nyausb_cdc_acm_t *cdc);

/*
 * Send a Serial State notification (10 bytes) through the interrupt IN
 * endpoint. Returns NYAUSB_ERR_BUSY if the previous notification is still in
 * flight, NYAUSB_ERR_STATE if not configured.
 */
nyausb_status_t nyausb_cdc_acm_notify_serial_state(nyausb_cdc_acm_t *cdc,
                                                   uint16_t state);

/* Current DTR/RTS bits (NYAUSB_CDC_LINE_STATE_*). */
uint8_t nyausb_cdc_acm_line_state(const nyausb_cdc_acm_t *cdc);

/* Current line coding in decoded form. */
void nyausb_cdc_acm_get_line_coding(const nyausb_cdc_acm_t *cdc,
                                    nyausb_cdc_line_coding_t *out);

/* True between configured(true) and configured(false)/reset. */
bool nyausb_cdc_acm_is_configured(const nyausb_cdc_acm_t *cdc);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_CDC_ACM_H */
