/*
 * Virtual USB host for host tests.
 */
#ifndef VHOST_H
#define VHOST_H

#include <stdint.h>
#include <stdbool.h>

#include "mock_backend.h"

#define VHOST_DATA_MAX 512u
#define VHOST_PACKET_MAX 32u

typedef struct vhost_result {
    nyausb_status_t status;
    uint16_t length;
    uint8_t data[VHOST_DATA_MAX];
    uint8_t packet_lengths[VHOST_PACKET_MAX];
    uint8_t packet_count;
} vhost_result_t;

/* Simulate bus reset and process the RESET event in the core. */
void vhost_reset(nyausb_device_t *dev, mock_backend_t *mock);

/*
 * Run one complete control transfer. For an OUT data stage, out_data/out_len
 * describe the bytes the host actually sends (out_len may be smaller than
 * wLength to test short data stages). Returns the final status.
 */
nyausb_status_t vhost_control(nyausb_device_t *dev, mock_backend_t *mock,
                              uint8_t bmRequestType, uint8_t bRequest,
                              uint16_t wValue, uint16_t wIndex, uint16_t wLength,
                              const void *out_data, uint16_t out_len,
                              vhost_result_t *result);

/* Deliver one OUT transfer to a pending device read. */
bool vhost_ep_out(nyausb_device_t *dev, mock_backend_t *mock, uint8_t addr,
                  const uint8_t *data, uint16_t len, uint8_t status,
                  uint16_t *transferred);

/* Consume one pending IN transfer and complete it on the host side. */
bool vhost_ep_in(nyausb_device_t *dev, mock_backend_t *mock, uint8_t addr,
                 uint8_t *out, uint16_t out_cap, uint8_t status,
                 uint16_t *transferred);

/* Push a SOF event and process it. */
bool vhost_sof(nyausb_device_t *dev, mock_backend_t *mock, uint16_t frame);

#endif /* VHOST_H */
