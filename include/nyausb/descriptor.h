/*
 * nyausb - portable USB device logic
 *
 * Descriptor builder API used by functions during device initialization.
 */
#ifndef NYAUSB_DESCRIPTOR_H
#define NYAUSB_DESCRIPTOR_H

#include <stdint.h>

#include "nyausb/error.h"
#include "nyausb/rom.h"
#include "nyausb/endpoint.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct nyausb_desc_builder nyausb_desc_builder_t;

typedef struct nyausb_iad {
    uint8_t function_class;
    uint8_t function_subclass;
    uint8_t function_protocol;
} nyausb_iad_t;

/*
 * Called from function->ops->declare. Claims interface_count consecutive
 * interface numbers for the function and optionally requests an Interface
 * Association Descriptor (IAD) covering all of them. Must be called exactly
 * once per function.
 */
nyausb_status_t nyausb_desc_declare(nyausb_desc_builder_t *builder,
                                    uint8_t interface_count,
                                    const nyausb_iad_t *iad);

/*
 * Registers a UTF-8 string source and returns its string descriptor index.
 * Works in declare and describe phases. The source must remain valid for the
 * lifetime of the device. Index 0 is reserved for the language descriptor.
 */
nyausb_status_t nyausb_desc_add_string(nyausb_desc_builder_t *builder,
                                       const nyausb_rom_t *source,
                                       uint8_t *out_index);

/*
 * Emit a standard interface descriptor for a previously declared interface
 * in the current function. interface is the absolute interface number
 * obtained from nyausb_function_interface(). Alternate settings must be
 * emitted in ascending order; each interface must have an alt 0 descriptor.
 *
 * bNumEndpoints is filled in automatically as endpoints are emitted.
 */
nyausb_status_t nyausb_desc_interface(nyausb_desc_builder_t *builder,
                                      uint8_t interface, uint8_t alt,
                                      uint8_t class_code, uint8_t subclass,
                                      uint8_t protocol, uint8_t string_index);

/*
 * Emit a standard endpoint descriptor and reserve a physical endpoint.
 * Returns a handle used for runtime transfers. Endpoints can only be added
 * while an interface (alt setting) is open.
 */
nyausb_status_t nyausb_desc_endpoint(nyausb_desc_builder_t *builder,
                                     const nyausb_ep_spec_t *spec,
                                     nyausb_ep_t **out_ep);

/* Append raw class-specific descriptor bytes (copied from ROM/RAM). */
nyausb_status_t nyausb_desc_raw_rom(nyausb_desc_builder_t *builder,
                                    const nyausb_rom_t *source, uint16_t len);
nyausb_status_t nyausb_desc_raw_ram(nyausb_desc_builder_t *builder,
                                    const void *data, uint16_t len);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_DESCRIPTOR_H */
