/*
 * nyausb - portable CDC-ECM (Ethernet Control Model) USB Ethernet function.
 *
 * Composite CDC function: Interface Association Descriptor (class 0x02,
 * subclass 0x06 ECM, protocol 0x00), Communication interface (ECM control,
 * interrupt IN notifications) and Data interface (class 0x0A, subclass 0x00,
 * protocol 0x00; alternate setting 0 has no endpoints, alternate setting 1
 * has bulk IN/OUT). Each bulk transfer carries one Ethernet frame.
 *
 * The function is transport-agnostic; the application exchanges Ethernet
 * frames through the frame_rx callback and nyausb_ecm_send().
 */
#ifndef NYAUSB_ECM_H
#define NYAUSB_ECM_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/config.h"
#include "nyausb/device.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct nyausb_ecm_config {
    uint8_t mac[6];             /* Ethernet MAC address */
    nyausb_rom_t interface_string;
    uint8_t notify_interval;    /* interrupt IN bInterval, 0 -> 32 ms */
    uint32_t link_bitrate;      /* CONNECTION_SPEED_CHANGE value, 0 -> 100M */
} nyausb_ecm_config_t;

typedef struct nyausb_ecm nyausb_ecm_t;

typedef struct nyausb_ecm_callbacks {
    /* One Ethernet frame (without FCS) received from the host. */
    void (*frame_rx)(nyausb_ecm_t *ecm, void *user,
                     const uint8_t *frame, uint16_t len);
} nyausb_ecm_callbacks_t;

struct nyausb_ecm {
    nyausb_function_t function;
    void *user;
    nyausb_ecm_config_t config;
    nyausb_ecm_callbacks_t callbacks;

    uint8_t interface_string_index;
    uint8_t mac_string_index;
    uint8_t comm_interface;
    uint8_t data_interface;
    uint8_t active;             /* USB configured */
    uint8_t data_active;        /* data interface alternate setting 1 */
    uint8_t link_up;            /* notified link state, 1 = up */
    uint16_t packet_filter;     /* SET_ETHERNET_PACKET_FILTER value */

    uint8_t notify_buf[NYAUSB_ECM_NOTIFY_SIZE];
    uint8_t notify_busy;
    uint8_t notify_speed_pending;
    uint8_t notify_link_pending;
    uint8_t notify_link_value;

    uint8_t rx_armed;
    uint8_t rx_buf[NYAUSB_ECM_FRAME_MAX];

    uint8_t tx_busy;
    uint8_t tx_need_zlp;
    uint8_t tx_zlp_sent;
    uint8_t tx_sending_zlp;
    uint8_t tx_buf[NYAUSB_ECM_FRAME_MAX];

    /* Frame counters for diagnostics. */
    uint32_t rx_frames;
    uint32_t tx_frames;

    uint8_t mac_string[12];     /* "AABBCCDDEEFF" for iMACAddress */
    nyausb_ep_t *ep_notify;
    nyausb_ep_t *ep_in;
    nyausb_ep_t *ep_out;
};

/* Defaults: zero MAC (set a real MAC), 32 ms notify, 100M. */
void nyausb_ecm_config_defaults(nyausb_ecm_config_t *config);

void nyausb_ecm_init(nyausb_ecm_t *ecm, void *user,
                     const nyausb_ecm_config_t *config,
                     const nyausb_ecm_callbacks_t *callbacks);

/* Queue one Ethernet frame (14..NYAUSB_ECM_FRAME_MAX bytes) device -> host. */
nyausb_status_t nyausb_ecm_send(nyausb_ecm_t *ecm,
                                const void *frame, uint16_t len);

bool nyausb_ecm_is_configured(const nyausb_ecm_t *ecm);
bool nyausb_ecm_tx_busy(const nyausb_ecm_t *ecm);

/* Update link state and send a NETWORK_CONNECTION notification if active. */
void nyausb_ecm_set_link(nyausb_ecm_t *ecm, bool up);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_ECM_H */
