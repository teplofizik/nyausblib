/*
 * Minimal polled driver for the CH32V307 internal 10BASE-T Ethernet PHY + MAC.
 * Used by the nyausb RNDIS USB-Ethernet dongle firmware.
 */
#ifndef NYAUSB_WCH32V307_ETH10_H
#define NYAUSB_WCH32V307_ETH10_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Reset and configure MAC/PHY, prepare DMA descriptor rings. */
void eth10_init(const uint8_t mac[6]);

/* Poll PHY link status and (re)start MAC when link comes up. */
void eth10_poll(void);

bool eth10_link_up(void);

/*
 * Fetch one received Ethernet frame (without FCS) into buf.
 * buf must have room for at least 1524 bytes.
 * Returns frame length (>=14) or 0 when no valid frame is available.
 */
uint32_t eth10_rx(uint8_t *buf);

/*
 * Queue one Ethernet frame (without FCS, 14..1514 bytes) for transmission.
 * Frames shorter than 60 bytes are padded with zeros. Returns false if the
 * link is down or all TX descriptors are busy.
 */
bool eth10_tx(const uint8_t *frame, uint16_t len);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_WCH32V307_ETH10_H */
