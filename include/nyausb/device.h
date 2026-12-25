/*
 * nyausb - portable USB device logic
 *
 * Device instance and public API.
 */
#ifndef NYAUSB_DEVICE_H
#define NYAUSB_DEVICE_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/config.h"
#include "nyausb/error.h"
#include "nyausb/rom.h"
#include "nyausb/backend.h"
#include "nyausb/control.h"
#include "nyausb/descriptor.h"
#include "nyausb/function.h"
#include "nyausb/endpoint.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Configuration bmAttributes bits (bit 7 is always set by the core). */
#define NYAUSB_CONFIG_ATTR_SELF_POWERED 0x40u
#define NYAUSB_CONFIG_ATTR_REMOTE_WAKEUP 0x20u

/* Device states (nyausb_device_t::state). */
#define NYAUSB_STATE_DEFAULT 0u
#define NYAUSB_STATE_ADDRESS 1u
#define NYAUSB_STATE_CONFIGURED 2u

typedef struct nyausb_device_config {
    uint16_t vid;
    uint16_t pid;
    uint16_t bcd_device;

    uint8_t device_class;
    uint8_t device_subclass;
    uint8_t device_protocol;

    /* bmAttributes without reserved bit 7; bit 7 is set by the core. */
    uint8_t attributes;
    /* bMaxPower in 2 mA units (e.g. 50 == 100 mA). */
    uint8_t max_power;

    /*
     * Optional UTF-8 strings. A source with size == 0 means "no string".
     * Sources must stay valid for the lifetime of the device.
     */
    nyausb_rom_t manufacturer;
    nyausb_rom_t product;
    nyausb_rom_t serial;
    nyausb_rom_t configuration;
} nyausb_device_config_t;

/* Runtime endpoint state (private to the core, exposed for static storage). */
struct nyausb_ep {
    struct nyausb_device *device;
    uint8_t addr;
    nyausb_ep_spec_t spec;
    uint8_t function_index;
    uint8_t interface;
    uint8_t alt;
    uint8_t active;
    uint8_t busy;
    uint8_t halted;
};

/* Internal descriptor-builder state (see descriptor.h for the public API). */
typedef struct nyausb_desc_builder {
    struct nyausb_device *device;
    nyausb_function_t *function;
    uint8_t phase;
    uint8_t current_if_valid;
    uint8_t current_if_ep_count;
    uint8_t has_last_if;
    uint8_t last_if;
    uint8_t last_alt;
    uint16_t length;
    uint16_t current_if_offset;
} nyausb_desc_builder_t;

typedef struct nyausb_string_stream {
    const nyausb_rom_t *source;
    uint16_t units;
} nyausb_string_stream_t;

/*
 * Device instance. Allocate it statically or on the stack of main(); the core
 * never allocates memory. Fields marked "internal" must not be modified by
 * the application.
 */
typedef struct nyausb_device {
    nyausb_backend_t backend;
    nyausb_device_config_t config;

    uint8_t initialized;
    uint8_t ep0_max_packet;
    uint32_t backend_caps;
    uint8_t state;                /* NYAUSB_STATE_* */
    uint8_t address;
    uint8_t configuration_value;
    uint8_t configured;
    uint8_t suspended;
    uint8_t remote_wakeup_enabled;

    uint8_t function_count;
    uint8_t total_interfaces;
    uint8_t endpoint_count;
    uint8_t string_count;
    uint8_t config_string_index;

    nyausb_function_t *functions[NYAUSB_MAX_FUNCTIONS];
    nyausb_ep_t endpoints[NYAUSB_MAX_ENDPOINTS];
    uint8_t interface_alt[NYAUSB_MAX_INTERFACES];
    nyausb_rom_t strings[NYAUSB_MAX_STRINGS];

    uint8_t device_desc[18];
    uint8_t config_desc[NYAUSB_CONFIG_DESC_MAX];
    uint16_t config_desc_len;

    /* internal: control/EP0 state */
    nyausb_control_t control;
    nyausb_string_stream_t string_stream;
    nyausb_desc_builder_t builder;
    uint16_t ep0_data_offset;
    uint16_t ep0_data_total;
    uint16_t ep0_out_offset;
    uint8_t ep0_state;
    uint8_t ep0_zlp_pending;
    uint8_t ep0_zlp_sent;
    uint8_t ep0_set_address_pending;
    uint8_t ep0_set_address_value;
    uint8_t ep0_buf[NYAUSB_EP0_PACKET_MAX];
    uint8_t ep0_reply[4];
} nyausb_device_t;

/*
 * Initialize a device: initialize the backend, register strings, build
 * descriptors, reset protocol state. Does not connect the device to the bus;
 * call nyausb_set_connected() after init.
 *
 * functions is an array of pointers to application-owned function instances;
 * the array itself is only read during init, the function objects must stay
 * alive for the lifetime of the device.
 */
nyausb_status_t nyausb_init(nyausb_device_t *dev,
                            const nyausb_backend_t *backend,
                            const nyausb_device_config_t *config,
                            nyausb_function_t *const *functions,
                            uint8_t function_count);

/* Disconnect/deinitialize and release backend resources. */
void nyausb_deinit(nyausb_device_t *dev);

/* Connect/disconnect the device (pull-up / soft connect). */
nyausb_status_t nyausb_set_connected(nyausb_device_t *dev, bool connected);

/*
 * Process pending backend and protocol events. Must be called from one task
 * context; call it frequently enough to answer control transfers.
 */
void nyausb_task(nyausb_device_t *dev);

/*
 * Process at most one pending event.  Returns true if an event was handled.
 * Useful when the caller needs to run periodic work (e.g. target keep-alive)
 * between USB events.
 */
bool nyausb_task_step(nyausb_device_t *dev);

bool nyausb_is_configured(const nyausb_device_t *dev);
uint8_t nyausb_device_address(const nyausb_device_t *dev);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_DEVICE_H */
