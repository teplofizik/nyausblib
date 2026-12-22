/*
 * nyausb - portable CDC-NCM (Network Control Model) USB Ethernet function.
 *
 * Composite CDC function: Interface Association Descriptor (class 0x02,
 * subclass 0x0D NCM, protocol 0x00), Communication interface (NCM control,
 * interrupt IN notifications) and Data interface (class 0x0A, subclass 0x00,
 * protocol 0x01; alternate setting 0 has no endpoints, alternate setting 1
 * has bulk IN/OUT). Ethernet frames travel inside 16-bit NCM Transfer Blocks
 * (NTB16: NTH16 + NDP16 + datagrams).
 *
 * The function is transport-agnostic; the application exchanges Ethernet
 * frames through the frame_rx callback and nyausb_ncm_send().
 */
#ifndef NYAUSB_NCM_H
#define NYAUSB_NCM_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/config.h"
#include "nyausb/device.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct nyausb_ncm_config {
    uint8_t mac[6];             /* Ethernet MAC address */
    nyausb_rom_t interface_string;
    uint8_t notify_interval;    /* interrupt IN bInterval, 0 -> 32 ms */
    uint16_t max_datagrams;     /* datagrams per NTB, 0 -> 6 (1..15) */
    uint32_t link_bitrate;      /* CONNECTION_SPEED_CHANGE value, 0 -> 100M */
} nyausb_ncm_config_t;

typedef struct nyausb_ncm nyausb_ncm_t;

typedef struct nyausb_ncm_callbacks {
    /* One Ethernet frame (without FCS) received from the host. */
    void (*frame_rx)(nyausb_ncm_t *ncm, void *user,
                     const uint8_t *frame, uint16_t len);
} nyausb_ncm_callbacks_t;

struct nyausb_ncm {
    nyausb_function_t function;
    void *user;
    nyausb_ncm_config_t config;
    nyausb_ncm_callbacks_t callbacks;

    uint8_t interface_string_index;
    uint8_t mac_string_index;
    uint8_t comm_interface;
    uint8_t data_interface;
    uint8_t active;             /* USB configured */
    uint8_t data_active;        /* data interface alternate setting 1 */
    uint8_t link_up;            /* notified link state, 1 = up */
    uint16_t packet_filter;     /* SET_ETHERNET_PACKET_FILTER value */

    uint16_t max_datagrams;     /* effective wNtbOutMaxDatagrams */
    uint16_t xmit_max_ntb_size; /* host-selected device->host NTB limit */
    uint16_t xmit_max_datagrams;

    uint8_t ctrl_pending;
    uint8_t ctrl_buf[NYAUSB_NCM_CTRL_BUFFER_SIZE];
    uint8_t reply_buf[NYAUSB_NCM_REPLY_SIZE];

    uint8_t notify_buf[NYAUSB_NCM_NOTIFY_SIZE];
    uint8_t notify_busy;
    uint8_t notify_speed_pending;
    uint8_t notify_link_pending;
    uint8_t notify_link_value;

    uint8_t rx_armed;
    uint8_t rx_buf[NYAUSB_NCM_OUT_NTB_MAX];

    uint8_t tx_busy;
    uint8_t tx_need_zlp;
    uint8_t tx_zlp_sent;
    uint8_t tx_sending_zlp;
    uint16_t tx_sequence;
    uint8_t tx_buf[NYAUSB_NCM_IN_NTB_MAX];

    /* Frame counters for diagnostics. */
    uint32_t rx_frames;
    uint32_t rx_ntb_errors;
    uint32_t tx_frames;

    uint8_t mac_string[12];     /* "AABBCCDDEEFF" for iMACAddress */
    uint8_t os_compat_buf[40];  /* MS OS 1.0 extended compatible ID reply */
    nyausb_ep_t *ep_notify;
    nyausb_ep_t *ep_in;
    nyausb_ep_t *ep_out;
};

/* Defaults: zero MAC (set a real MAC), 32 ms notify, 6 datagrams, 100M. */
void nyausb_ncm_config_defaults(nyausb_ncm_config_t *config);

void nyausb_ncm_init(nyausb_ncm_t *ncm, void *user,
                     const nyausb_ncm_config_t *config,
                     const nyausb_ncm_callbacks_t *callbacks);

/* Queue one Ethernet frame (14..NYAUSB_NCM_FRAME_MAX bytes) device -> host. */
nyausb_status_t nyausb_ncm_send(nyausb_ncm_t *ncm,
                                const void *frame, uint16_t len);

bool nyausb_ncm_is_configured(const nyausb_ncm_t *ncm);
bool nyausb_ncm_tx_busy(const nyausb_ncm_t *ncm);

/* Update link state and send a NETWORK_CONNECTION notification if active. */
void nyausb_ncm_set_link(nyausb_ncm_t *ncm, bool up);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_NCM_H */
