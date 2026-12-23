/*
 * nyausb - portable USB device logic
 *
 * USB function (class/interface implementation) contract.
 */
#ifndef NYAUSB_FUNCTION_H
#define NYAUSB_FUNCTION_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/error.h"
#include "nyausb/control.h"
#include "nyausb/descriptor.h"
#include "nyausb/endpoint.h"

#ifdef __cplusplus
extern "C" {
#endif

struct nyausb_device;
struct nyausb_control;
struct nyausb_ep;

typedef struct nyausb_function_ops {
    /*
     * Initialization phase 1: reserve interfaces/IAD/strings.
     * Called once during nyausb_init() before descriptors are emitted.
     */
    nyausb_status_t (*declare)(struct nyausb_function *fn,
                               nyausb_desc_builder_t *builder);

    /*
     * Initialization phase 2: emit interface, class-specific and endpoint
     * descriptors for the interfaces claimed in declare().
     */
    nyausb_status_t (*describe)(struct nyausb_function *fn,
                                nyausb_desc_builder_t *builder);

    /*
     * Handle a class/vendor request or a class-specific GET_DESCRIPTOR.
     * Return NYAUSB_OK if accepted; call nyausb_ctl_reply_* for an IN data
     * stage or nyausb_ctl_receive for an OUT data stage. Any non-OK status
     * stalls the request.
     */
    nyausb_status_t (*control)(struct nyausb_function *fn,
                               nyausb_control_t *ctl);

    /*
     * Called after a control OUT data stage has been fully received. Return
     * NYAUSB_OK to complete the request (status IN is sent afterwards) or a
     * non-OK status to stall it.
     */
    nyausb_status_t (*control_data)(struct nyausb_function *fn,
                                    nyausb_control_t *ctl,
                                    const uint8_t *data, uint16_t len);

    /* Device configured/deconfigured. Required for using endpoints. */
    nyausb_status_t (*configured)(struct nyausb_function *fn, bool configured);

    /* Alternate setting selected for an owned interface. */
    nyausb_status_t (*set_interface)(struct nyausb_function *fn,
                                     uint8_t interface, uint8_t alt);

    /* Non-control endpoint transfer completed. */
    void (*ep_complete)(struct nyausb_function *fn, struct nyausb_ep *ep,
                        nyausb_status_t status, uint16_t transferred);

    /* Host set or cleared ENDPOINT_HALT (or core cleared it). */
    void (*ep_halt)(struct nyausb_function *fn, struct nyausb_ep *ep,
                    bool halted);

    void (*sof)(struct nyausb_function *fn, uint16_t frame);
    void (*suspend)(struct nyausb_function *fn);
    void (*resume)(struct nyausb_function *fn);

    /*
     * Optional Microsoft OS 1.0 descriptor support. os_vendor_code != 0
     * enables returning the OS string descriptor (0xEE) via get_os_string()
     * and handling vendor requests with bRequest == os_vendor_code via
     * os_control(). Both callbacks use nyausb_ctl_reply_ram().
     */
    uint8_t os_vendor_code;
    nyausb_status_t (*get_os_string)(struct nyausb_function *fn,
                                     nyausb_control_t *ctl);
    nyausb_status_t (*os_control)(struct nyausb_function *fn,
                                  nyausb_control_t *ctl);

    /*
     * Optional handler for vendor requests with recipient DEVICE
     * (bmRequestType 0x40/0xC0). Only one function may provide it; its
     * control_data() callback receives OUT data stages for accepted requests.
     * Used by protocols such as USBasp that address the device directly.
     */
    nyausb_status_t (*device_control)(struct nyausb_function *fn,
                                      nyausb_control_t *ctl);
} nyausb_function_ops_t;

/*
 * Function instance. The application initializes ops and ctx; the remaining
 * fields are private binding state owned by the core.
 */
typedef struct nyausb_function {
    const nyausb_function_ops_t *ops;
    void *ctx;

    /* internal */
    struct nyausb_device *device;
    uint8_t index;
    uint8_t first_interface;
    uint8_t interface_count;
    uint8_t has_iad;
    uint8_t iad_class;
    uint8_t iad_subclass;
    uint8_t iad_protocol;
    uint8_t declared;
} nyausb_function_t;

/*
 * Absolute interface number assigned to the function's offset-th interface
 * (0-based). Returns 0xFF if offset is out of range. Valid after declare().
 */
uint8_t nyausb_function_interface(const nyausb_function_t *fn,
                                  uint8_t offset);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_FUNCTION_H */
