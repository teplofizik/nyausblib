/*
 * nyausb - non-control endpoint runtime.
 */
#include <string.h>

#include "nyausb/endpoint.h"
#include "internal.h"

nyausb_function_t *nyausb__function_for_interface(nyausb_device_t *dev,
                                                   uint8_t iface)
{
    uint8_t i;

    if (dev == NULL) {
        return NULL;
    }
    for (i = 0u; i < dev->function_count; i++) {
        nyausb_function_t *fn = dev->functions[i];
        if (fn != NULL && iface >= fn->first_interface &&
            (uint16_t)iface <
                (uint16_t)fn->first_interface + fn->interface_count) {
            return fn;
        }
    }
    return NULL;
}

nyausb_ep_t *nyausb__endpoint_by_addr(nyausb_device_t *dev, uint8_t addr)
{
    uint8_t i;

    if (dev == NULL) {
        return NULL;
    }
    for (i = 0u; i < dev->endpoint_count; i++) {
        if (dev->endpoints[i].addr == addr) {
            return &dev->endpoints[i];
        }
    }
    return NULL;
}

nyausb_status_t nyausb__endpoint_enable_group(nyausb_device_t *dev,
                                              uint8_t iface, uint8_t alt)
{
    uint8_t i;
    nyausb_status_t status;

    for (i = 0u; i < dev->endpoint_count; i++) {
        nyausb_ep_t *ep = &dev->endpoints[i];
        if (ep->interface != iface || ep->alt != alt || ep->active != 0u) {
            continue;
        }
        status = dev->backend.ops->ep_enable(dev->backend.ctx, ep->addr);
        if (status != NYAUSB_OK) {
            nyausb__endpoint_disable_group(dev, iface, alt);
            return status;
        }
        ep->active = 1u;
        ep->busy = 0u;
        ep->halted = 0u;
    }
    return NYAUSB_OK;
}

void nyausb__endpoint_disable_group(nyausb_device_t *dev,
                                    uint8_t iface, uint8_t alt)
{
    uint8_t i;

    for (i = 0u; i < dev->endpoint_count; i++) {
        nyausb_ep_t *ep = &dev->endpoints[i];
        if (ep->interface != iface || ep->alt != alt) {
            continue;
        }
        if (ep->active != 0u) {
            dev->backend.ops->ep_disable(dev->backend.ctx, ep->addr);
        }
        ep->active = 0u;
        ep->busy = 0u;
        ep->halted = 0u;
    }
}

void nyausb__endpoints_disable_all(nyausb_device_t *dev)
{
    uint8_t i;

    for (i = 0u; i < dev->endpoint_count; i++) {
        nyausb_ep_t *ep = &dev->endpoints[i];
        if (ep->active != 0u) {
            dev->backend.ops->ep_disable(dev->backend.ctx, ep->addr);
        }
        ep->active = 0u;
        ep->busy = 0u;
        ep->halted = 0u;
    }
}

void nyausb__endpoint_complete(nyausb_device_t *dev,
                               const nyausb_event_t *event)
{
    nyausb_ep_t *ep;
    nyausb_function_t *fn;

    if (dev == NULL || event == NULL) {
        return;
    }
    ep = nyausb__endpoint_by_addr(dev, event->u.ep_complete.addr);
    if (ep == NULL || ep->busy == 0u) {
        return; /* stale completion after disable/reset is ignored */
    }
    ep->busy = 0u;
    fn = dev->functions[ep->function_index];
    if (fn != NULL && fn->ops != NULL &&
        fn->ops->ep_complete != NULL) {
        fn->ops->ep_complete(fn, ep, event->u.ep_complete.status,
                             event->u.ep_complete.transferred);
    }
}

static nyausb_status_t ep_check(nyausb_ep_t *ep)
{
    if (ep == NULL || ep->device == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (ep->active == 0u) {
        return NYAUSB_ERR_STATE;
    }
    return NYAUSB_OK;
}

nyausb_status_t nyausb_ep_write(nyausb_ep_t *ep, const void *data,
                                uint16_t len, uint32_t flags)
{
    nyausb_device_t *dev;
    nyausb_status_t status;

    status = ep_check(ep);
    if (status != NYAUSB_OK) {
        return status;
    }
    if (ep->spec.direction != NYAUSB_EP_DIR_IN) {
        return NYAUSB_ERR_INVALID;
    }
    if (len > 0u && data == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (ep->busy != 0u) {
        return NYAUSB_ERR_BUSY;
    }
    if (ep->halted != 0u) {
        return NYAUSB_ERR_STATE;
    }
    dev = ep->device;
    status = dev->backend.ops->ep_start_xfer(dev->backend.ctx, ep->addr,
                                             (void *)(uintptr_t)data, len,
                                             flags);
    if (status == NYAUSB_OK) {
        ep->busy = 1u;
    }
    return status;
}

nyausb_status_t nyausb_ep_read(nyausb_ep_t *ep, void *buf,
                               uint16_t max_len, uint32_t flags)
{
    nyausb_device_t *dev;
    nyausb_status_t status;

    status = ep_check(ep);
    if (status != NYAUSB_OK) {
        return status;
    }
    if (ep->spec.direction != NYAUSB_EP_DIR_OUT) {
        return NYAUSB_ERR_INVALID;
    }
    if (buf == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (ep->busy != 0u) {
        return NYAUSB_ERR_BUSY;
    }
    if (ep->halted != 0u) {
        return NYAUSB_ERR_STATE;
    }
    dev = ep->device;
    status = dev->backend.ops->ep_start_xfer(dev->backend.ctx, ep->addr,
                                             buf, max_len, flags);
    if (status == NYAUSB_OK) {
        ep->busy = 1u;
    }
    return status;
}

nyausb_status_t nyausb_ep_set_stall(nyausb_ep_t *ep, bool stall)
{
    nyausb_device_t *dev;
    nyausb_status_t status;

    status = ep_check(ep);
    if (status != NYAUSB_OK) {
        return status;
    }
    dev = ep->device;
    status = dev->backend.ops->ep_set_stall(dev->backend.ctx, ep->addr, stall);
    if (status == NYAUSB_OK) {
        ep->halted = stall ? 1u : 0u;
        if (stall) {
            ep->busy = 0u; /* backend cancels the pending transfer */
        }
    }
    return status;
}

uint8_t nyausb_ep_address(const nyausb_ep_t *ep)
{
    return (ep != NULL) ? ep->addr : 0u;
}
