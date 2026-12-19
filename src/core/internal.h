/*
 * nyausb - internal declarations shared by core translation units.
 * Not part of the public API.
 */
#ifndef NYAUSB_INTERNAL_H
#define NYAUSB_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "nyausb/device.h"

/* EP0 state machine states. */
enum {
    NYAUSB_EP0_IDLE = 0,
    NYAUSB_EP0_DATA_IN = 1,
    NYAUSB_EP0_DATA_OUT = 2,
    NYAUSB_EP0_STATUS_IN = 3,
    NYAUSB_EP0_STATUS_OUT = 4,
    NYAUSB_EP0_STALLED = 5
};

/* Descriptor builder phases. */
enum {
    NYAUSB_BUILDER_IDLE = 0,
    NYAUSB_BUILDER_DECLARE = 1,
    NYAUSB_BUILDER_EMIT = 2
};

/* descriptor.c */
nyausb_status_t nyausb__add_string(nyausb_device_t *dev,
                                   const nyausb_rom_t *source,
                                   uint8_t *out_index);
nyausb_status_t nyausb__build_descriptors(nyausb_device_t *dev);
nyausb_status_t nyausb__string_begin(nyausb_device_t *dev, uint8_t index,
                                     nyausb_rom_t *out_source);
bool nyausb__find_interface(const uint8_t *cfg, uint16_t len,
                            uint8_t iface, uint8_t alt);

/* endpoint.c */
nyausb_function_t *nyausb__function_for_interface(nyausb_device_t *dev,
                                                   uint8_t iface);
nyausb_ep_t *nyausb__endpoint_by_addr(nyausb_device_t *dev, uint8_t addr);
nyausb_status_t nyausb__endpoint_enable_group(nyausb_device_t *dev,
                                              uint8_t iface, uint8_t alt);
void nyausb__endpoint_disable_group(nyausb_device_t *dev,
                                    uint8_t iface, uint8_t alt);
void nyausb__endpoints_disable_all(nyausb_device_t *dev);
void nyausb__endpoint_complete(nyausb_device_t *dev,
                               const nyausb_event_t *event);

/* device.c (used by tests via white-box helpers when necessary) */
const uint8_t *nyausb__device_descriptor(const nyausb_device_t *dev);
const uint8_t *nyausb__config_descriptor(const nyausb_device_t *dev,
                                         uint16_t *len);

#endif /* NYAUSB_INTERNAL_H */
