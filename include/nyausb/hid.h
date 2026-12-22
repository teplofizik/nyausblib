/*
 * nyausb - portable HID function (USB Human Interface Device, HID 1.11).
 *
 * The function owns one HID interface with a caller-supplied report
 * descriptor (ROM source), an interrupt IN endpoint and an optional interrupt
 * OUT endpoint. It implements the standard HID class requests
 * (GET_DESCRIPTOR for HID/report, GET_IDLE/SET_IDLE, GET_PROTOCOL/SET_PROTOCOL
 * for boot interfaces, optional GET_REPORT/SET_REPORT callbacks) and exposes a
 * one-report-at-a-time input API plus an output-report callback.
 */
#ifndef NYAUSB_HID_H
#define NYAUSB_HID_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/config.h"
#include "nyausb/device.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NYAUSB_HID_CLASS 0x03u
#define NYAUSB_HID_SUBCLASS_NONE 0x00u
#define NYAUSB_HID_SUBCLASS_BOOT 0x01u
#define NYAUSB_HID_PROTOCOL_NONE 0x00u
#define NYAUSB_HID_PROTOCOL_KEYBOARD 0x01u
#define NYAUSB_HID_PROTOCOL_MOUSE 0x02u

#define NYAUSB_HID_DESC_HID 0x21u
#define NYAUSB_HID_DESC_REPORT 0x22u

#define NYAUSB_HID_REPORT_INPUT 0x01u
#define NYAUSB_HID_REPORT_OUTPUT 0x02u
#define NYAUSB_HID_REPORT_FEATURE 0x03u

#define NYAUSB_HID_DEFAULT_INTERVAL 10u
#define NYAUSB_HID_MAX_PACKET_SIZE 64u

#if NYAUSB_HID_CTRL_BUFFER_SIZE < 1
#error "NYAUSB_HID_CTRL_BUFFER_SIZE must be at least 1"
#endif
#if NYAUSB_HID_IN_BUFFER_SIZE < 1
#error "NYAUSB_HID_IN_BUFFER_SIZE must be at least 1"
#endif
#if NYAUSB_HID_OUT_BUFFER_SIZE < 1
#error "NYAUSB_HID_OUT_BUFFER_SIZE must be at least 1"
#endif

typedef struct nyausb_hid_config {
    /* HID report descriptor (required; size > 0, read != NULL). */
    nyausb_rom_t report_desc;

    /* Optional UTF-8 interface string (size == 0 means no string). */
    nyausb_rom_t interface_string;

    uint8_t subclass;       /* NYAUSB_HID_SUBCLASS_* */
    uint8_t protocol;       /* NYAUSB_HID_PROTOCOL_* */
    uint8_t in_max_packet;  /* 1..NYAUSB_HID_IN_BUFFER_SIZE (max 64) */
    uint8_t out_max_packet; /* 0 = no interrupt OUT endpoint, else 1..64 */
    uint8_t interval;       /* 0 -> NYAUSB_HID_DEFAULT_INTERVAL */
    uint8_t country_code;   /* HID descriptor bCountryCode */
} nyausb_hid_config_t;

typedef struct nyausb_hid nyausb_hid_t;

typedef struct nyausb_hid_callbacks {
    /* Input report transfer completed (status is NYAUSB_XFER_*). */
    void (*in_done)(nyausb_hid_t *hid, void *user, nyausb_status_t status,
                    uint16_t transferred);

    /* Output report received on the interrupt OUT endpoint. */
    void (*out_ready)(nyausb_hid_t *hid, void *user, const uint8_t *data,
                      uint16_t len);

    /*
     * Optional GET_REPORT handler: fill buf with up to max_len bytes and
     * return the report length (<= max_len). NULL -> GET_REPORT STALLs.
     */
    uint16_t (*get_report)(nyausb_hid_t *hid, void *user,
                           uint8_t report_type, uint8_t report_id,
                           uint8_t *buf, uint16_t max_len);

    /* Optional SET_REPORT handler. NULL -> SET_REPORT STALLs. */
    void (*set_report)(nyausb_hid_t *hid, void *user, uint8_t report_type,
                       uint8_t report_id, const uint8_t *data, uint16_t len);
} nyausb_hid_callbacks_t;

struct nyausb_hid {
    /* Function instance passed to nyausb_init(): &hid->function. */
    nyausb_function_t function;

    void *user;
    nyausb_hid_config_t config;
    nyausb_hid_callbacks_t callbacks;

    /* internal */
    uint8_t interface_string_index;
    uint8_t interface;
    uint8_t active;
    uint8_t in_busy;
    uint8_t out_busy;
    uint8_t idle;
    uint8_t protocol;
    uint8_t hid_desc[9];
    nyausb_ep_t *ep_in;
    nyausb_ep_t *ep_out;
    uint8_t ctrl_buf[NYAUSB_HID_CTRL_BUFFER_SIZE];
    uint8_t in_buf[NYAUSB_HID_IN_BUFFER_SIZE];
    uint8_t out_buf[NYAUSB_HID_OUT_BUFFER_SIZE];
};

/*
 * Initialize the function object with the supplied configuration and
 * callbacks (both are copied; either pointer may be NULL). Call before
 * nyausb_init(). Pass &hid->function in the function list.
 */
void nyausb_hid_init(nyausb_hid_t *hid, void *user,
                     const nyausb_hid_config_t *config,
                     const nyausb_hid_callbacks_t *callbacks);

/*
 * Queue one input report for the interrupt IN endpoint. Returns NYAUSB_OK
 * when the report was accepted (one transfer may be in flight at a time),
 * NYAUSB_ERR_BUSY if a report is still in flight, NYAUSB_ERR_STATE if not
 * configured, NYAUSB_ERR_INVALID for a bad length/buffer. The data is copied
 * into an internal buffer and may be reused by the caller immediately.
 */
nyausb_status_t nyausb_hid_write(nyausb_hid_t *hid, const void *data,
                                 uint16_t len);

bool nyausb_hid_is_configured(const nyausb_hid_t *hid);
bool nyausb_hid_in_busy(const nyausb_hid_t *hid);

/* Current idle rate (HID units of 4 ms; 0 = indefinite). */
uint8_t nyausb_hid_idle(const nyausb_hid_t *hid);

/* Current protocol (0 = boot, 1 = report). */
uint8_t nyausb_hid_protocol(const nyausb_hid_t *hid);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_HID_H */
