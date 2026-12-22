/*
 * nyausb - portable RNDIS (Remote NDIS over USB) function.
 *
 * One CDC communication interface (class 0x02, subclass 0x02, protocol 0xFF)
 * with an interrupt IN notification endpoint, plus one CDC data interface
 * (class 0x0A) with bulk IN/OUT endpoints. RNDIS control messages are
 * exchanged over EP0 (SEND_ENCAPSULATED_COMMAND / GET_ENCAPSULATED_RESPONSE);
 * Ethernet frames are encapsulated in REMOTE_NDIS_PACKET_MSG on the bulk
 * endpoints.
 */
#ifndef NYAUSB_RNDIS_H
#define NYAUSB_RNDIS_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/config.h"
#include "nyausb/device.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NYAUSB_RNDIS_PACKET_SIZE 64u
#define NYAUSB_RNDIS_NOTIFY_SIZE 8u
#define NYAUSB_RNDIS_HEADER_SIZE 44u

typedef struct nyausb_rndis_config {
    uint8_t mac[6];            /* Ethernet MAC address */
    nyausb_rom_t interface_string;
    uint8_t notify_interval;   /* 0 -> 9 ms */
    uint32_t max_transfer_size; /* 0 -> NYAUSB_RNDIS_BUFFER_SIZE */
} nyausb_rndis_config_t;

typedef struct nyausb_rndis nyausb_rndis_t;

typedef struct nyausb_rndis_callbacks {
    /* One Ethernet frame received from the host (without RNDIS header). */
    void (*frame_rx)(nyausb_rndis_t *rndis, void *user,
                     const uint8_t *frame, uint16_t len);
} nyausb_rndis_callbacks_t;

struct nyausb_rndis {
    nyausb_function_t function;
    void *user;
    nyausb_rndis_config_t config;
    nyausb_rndis_callbacks_t callbacks;

    uint8_t interface_string_index;
    uint8_t comm_interface;
    uint8_t data_interface;
    uint8_t active;
    uint8_t link_up;            /* application may update; 1 = connected */
    uint32_t packet_filter;
    uint32_t max_transfer_size;

    uint8_t ctrl_pending;
    uint8_t response_ready;
    uint8_t notify_pending;
    uint8_t notify_busy;

    uint8_t rx_buf[NYAUSB_RNDIS_BUFFER_SIZE];
    uint16_t rx_len;
    uint16_t rx_expected;
    uint8_t out_busy;

    uint8_t tx_buf[NYAUSB_RNDIS_BUFFER_SIZE];
    uint16_t tx_len;
    uint16_t tx_off;
    uint8_t tx_busy;
    uint8_t tx_last_len;
    uint8_t tx_need_zlp;
    uint8_t tx_zlp_sent;
    uint8_t tx_is_zlp;

    uint8_t ctrl_buf[NYAUSB_RNDIS_CTRL_BUFFER_SIZE];
    uint16_t resp_len;
    uint8_t resp_buf[NYAUSB_RNDIS_CTRL_BUFFER_SIZE];

    uint8_t notify_buf[NYAUSB_RNDIS_NOTIFY_SIZE];
    uint8_t os_compat_buf[40];

    nyausb_ep_t *ep_notify;
    nyausb_ep_t *ep_in;
    nyausb_ep_t *ep_out;
};

/* Defaults: zero MAC (use nyausb_rndis_config with real MAC), 9 ms notify. */
void nyausb_rndis_config_defaults(nyausb_rndis_config_t *config);

void nyausb_rndis_init(nyausb_rndis_t *rndis, void *user,
                       const nyausb_rndis_config_t *config,
                       const nyausb_rndis_callbacks_t *callbacks);

/* Queue one Ethernet frame (device -> host) for bulk IN. */
nyausb_status_t nyausb_rndis_send(nyausb_rndis_t *rndis,
                                   const void *frame, uint16_t len);

bool nyausb_rndis_is_configured(const nyausb_rndis_t *rndis);
bool nyausb_rndis_tx_busy(const nyausb_rndis_t *rndis);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_RNDIS_H */
