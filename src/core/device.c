/*
 * nyausb - device core: lifecycle, EP0 state machine, standard requests,
 * event dispatch.
 */
#include <string.h>

#include "nyausb/device.h"
#include "internal.h"

/* ------------------------------------------------------------------------- */
/* EP0 helpers                                                               */
/* ------------------------------------------------------------------------- */

static void ep0_fail(nyausb_device_t *dev)
{
    dev->backend.ops->ep0_stall(dev->backend.ctx);
    dev->ep0_state = NYAUSB_EP0_STALLED;
    dev->ep0_set_address_pending = 0u;
    dev->ep0_zlp_pending = 0u;
    dev->ep0_zlp_sent = 0u;
    dev->control.action = NYAUSB_CTL_ACTION_NONE;
}

static nyausb_status_t ep0_start_status_in(nyausb_device_t *dev)
{
    nyausb_status_t status;

    status = dev->backend.ops->ep0_status_in(dev->backend.ctx);
    if (status != NYAUSB_OK) {
        ep0_fail(dev);
        return status;
    }
    dev->ep0_state = NYAUSB_EP0_STATUS_IN;
    return NYAUSB_OK;
}

static nyausb_status_t ep0_start_status_out(nyausb_device_t *dev)
{
    nyausb_status_t status;

    status = dev->backend.ops->ep0_status_out(dev->backend.ctx);
    if (status != NYAUSB_OK) {
        ep0_fail(dev);
        return status;
    }
    dev->ep0_state = NYAUSB_EP0_STATUS_OUT;
    return NYAUSB_OK;
}

static nyausb_status_t ep0_queue_data_packet(nyausb_device_t *dev)
{
    uint16_t remaining = (uint16_t)(dev->ep0_data_total - dev->ep0_data_offset);
    uint16_t n = remaining;
    uint16_t got;
    nyausb_status_t status;

    if (n > dev->ep0_max_packet) {
        n = dev->ep0_max_packet;
    }
    if (n > 0u) {
        got = nyausb_rom_read(&dev->control.source, dev->ep0_data_offset,
                              dev->ep0_buf, n);
        if (got != n) {
            ep0_fail(dev);
            return NYAUSB_ERR_IO;
        }
    }
    status = dev->backend.ops->ep0_send_packet(dev->backend.ctx,
                                               dev->ep0_buf, (uint8_t)n);
    if (status != NYAUSB_OK) {
        ep0_fail(dev);
        return status;
    }
    dev->ep0_data_offset = (uint16_t)(dev->ep0_data_offset + n);
    return NYAUSB_OK;
}

static nyausb_status_t ep0_begin_data_in(nyausb_device_t *dev,
                                         const nyausb_rom_t *source,
                                         uint16_t available)
{
    uint16_t w_length = dev->control.setup.wLength;
    uint16_t total = available;

    if (total > w_length) {
        total = w_length;
    }
    dev->control.source = *source;
    dev->ep0_state = NYAUSB_EP0_DATA_IN;
    dev->ep0_data_offset = 0u;
    dev->ep0_data_total = total;
    dev->ep0_zlp_sent = 0u;
    dev->ep0_zlp_pending =
        (total > 0u && total < w_length &&
         (total % dev->ep0_max_packet) == 0u) ? 1u : 0u;

    if (total == 0u) {
        nyausb_status_t status;
        /* wLength > 0 and zero-length reply: a ZLP is the data stage. */
        status = dev->backend.ops->ep0_send_packet(dev->backend.ctx,
                                                   dev->ep0_buf, 0u);
        if (status != NYAUSB_OK) {
            ep0_fail(dev);
            return status;
        }
        return NYAUSB_OK;
    }
    return ep0_queue_data_packet(dev);
}

/* Starts a data stage for a reply, or status IN when there is no data stage. */
static nyausb_status_t ep0_begin_reply(nyausb_device_t *dev,
                                       const nyausb_rom_t *source,
                                       uint16_t available)
{
    if (dev->control.setup.wLength == 0u) {
        return ep0_start_status_in(dev);
    }
    return ep0_begin_data_in(dev, source, available);
}

static nyausb_status_t ep0_reply_small(nyausb_device_t *dev,
                                       const uint8_t *data, uint16_t len)
{
    nyausb_rom_t rom;

    if (len > (uint16_t)sizeof(dev->ep0_reply)) {
        ep0_fail(dev);
        return NYAUSB_ERR_IO;
    }
    if (len > 0u) {
        memcpy(dev->ep0_reply, data, len);
    }
    rom = nyausb_rom_ram(dev->ep0_reply, len);
    return ep0_begin_reply(dev, &rom, len);
}

static nyausb_status_t ep0_begin_data_out(nyausb_device_t *dev)
{
    uint16_t w_length = dev->control.setup.wLength;
    uint16_t chunk = w_length;
    nyausb_status_t status;

    if (chunk > dev->ep0_max_packet) {
        chunk = dev->ep0_max_packet;
    }
    if (chunk > 255u) {
        chunk = 255u;
    }
    dev->ep0_state = NYAUSB_EP0_DATA_OUT;
    dev->ep0_out_offset = 0u;
    status = dev->backend.ops->ep0_recv_packet(dev->backend.ctx,
                                               dev->control.out_buf,
                                               (uint8_t)chunk);
    if (status != NYAUSB_OK) {
        ep0_fail(dev);
        return status;
    }
    return NYAUSB_OK;
}

/* ------------------------------------------------------------------------- */
/* Configuration / interface state                                           */
/* ------------------------------------------------------------------------- */

static void notify_configured(nyausb_device_t *dev, bool configured)
{
    uint8_t i;

    for (i = 0u; i < dev->function_count; i++) {
        nyausb_function_t *fn = dev->functions[i];
        if (fn != NULL && fn->ops != NULL && fn->ops->configured != NULL) {
            (void)fn->ops->configured(fn, configured);
        }
    }
}

static void reset_protocol_state(nyausb_device_t *dev)
{
    nyausb__endpoints_disable_all(dev);
    if (dev->configured != 0u) {
        notify_configured(dev, false);
    }
    dev->configured = 0u;
    dev->configuration_value = 0u;
    dev->state = NYAUSB_STATE_DEFAULT;
    dev->address = 0u;
    dev->suspended = 0u;
    dev->remote_wakeup_enabled = 0u;
    memset(dev->interface_alt, 0, sizeof(dev->interface_alt));

    dev->ep0_state = NYAUSB_EP0_IDLE;
    dev->ep0_set_address_pending = 0u;
    dev->ep0_set_address_value = 0u;
    dev->ep0_zlp_pending = 0u;
    dev->ep0_zlp_sent = 0u;
    dev->ep0_data_offset = 0u;
    dev->ep0_data_total = 0u;
    dev->ep0_out_offset = 0u;
    memset(&dev->control, 0, sizeof(dev->control));
}

static nyausb_status_t apply_configuration(nyausb_device_t *dev, uint8_t value)
{
    uint8_t iface;
    uint8_t i;
    nyausb_status_t status;

    if (value == 0u) {
        if (dev->configured != 0u) {
            nyausb__endpoints_disable_all(dev);
            notify_configured(dev, false);
        }
        dev->configured = 0u;
        dev->configuration_value = 0u;
        if (dev->state == NYAUSB_STATE_CONFIGURED) {
            dev->state = NYAUSB_STATE_ADDRESS;
        }
        memset(dev->interface_alt, 0, sizeof(dev->interface_alt));
        return NYAUSB_OK;
    }
    if (value != 1u) {
        return NYAUSB_ERR_UNSUPPORTED;
    }
    if (dev->configured != 0u) {
        return NYAUSB_OK; /* already in the only supported configuration */
    }

    memset(dev->interface_alt, 0, sizeof(dev->interface_alt));
    for (iface = 0u; iface < dev->total_interfaces; iface++) {
        status = nyausb__endpoint_enable_group(dev, iface, 0u);
        if (status != NYAUSB_OK) {
            nyausb__endpoints_disable_all(dev);
            return status;
        }
    }
    for (i = 0u; i < dev->function_count; i++) {
        nyausb_function_t *fn = dev->functions[i];
        if (fn->ops->configured == NULL) {
            continue;
        }
        status = fn->ops->configured(fn, true);
        if (status != NYAUSB_OK) {
            uint8_t j = (uint8_t)(i + 1u);
            nyausb__endpoints_disable_all(dev);
            while (j > 0u) {
                nyausb_function_t *undo;
                j--;
                undo = dev->functions[j];
                if (undo->ops->configured != NULL) {
                    (void)undo->ops->configured(undo, false);
                }
            }
            return status;
        }
    }
    dev->configured = 1u;
    dev->configuration_value = value;
    dev->state = NYAUSB_STATE_CONFIGURED;
    return NYAUSB_OK;
}

static nyausb_status_t switch_interface(nyausb_device_t *dev, uint8_t iface,
                                        uint8_t alt)
{
    nyausb_function_t *fn;
    uint8_t old_alt = dev->interface_alt[iface];
    nyausb_status_t status;

    if (old_alt == alt) {
        return NYAUSB_OK;
    }
    nyausb__endpoint_disable_group(dev, iface, old_alt);
    status = nyausb__endpoint_enable_group(dev, iface, alt);
    if (status != NYAUSB_OK) {
        (void)nyausb__endpoint_enable_group(dev, iface, old_alt);
        return status;
    }
    fn = nyausb__function_for_interface(dev, iface);
    if (fn != NULL && fn->ops != NULL && fn->ops->set_interface != NULL) {
        status = fn->ops->set_interface(fn, iface, alt);
        if (status != NYAUSB_OK) {
            nyausb__endpoint_disable_group(dev, iface, alt);
            (void)nyausb__endpoint_enable_group(dev, iface, old_alt);
            return status;
        }
    }
    dev->interface_alt[iface] = alt;
    return NYAUSB_OK;
}

/* ------------------------------------------------------------------------- */
/* Request routing                                                           */
/* ------------------------------------------------------------------------- */

typedef nyausb_status_t (*nyausb_fn_ctl_cb_t)(nyausb_function_t *fn,
                                             nyausb_control_t *ctl);

static void route_to_function_cb(nyausb_device_t *dev, nyausb_function_t *fn,
                                 nyausb_fn_ctl_cb_t cb)
{
    nyausb_control_t *ctl = &dev->control;
    nyausb_setup_t *setup = &ctl->setup;
    nyausb_status_t status;

    ctl->function = fn;
    ctl->action = NYAUSB_CTL_ACTION_NONE;
    if (fn == NULL || cb == NULL) {
        ep0_fail(dev);
        return;
    }
    status = cb(fn, ctl);
    if (status != NYAUSB_OK) {
        ep0_fail(dev);
        return;
    }
    if (setup->wLength == 0u) {
        if (ctl->action != NYAUSB_CTL_ACTION_NONE) {
            ep0_fail(dev);
            return;
        }
        (void)ep0_start_status_in(dev);
        return;
    }
    if ((setup->bmRequestType & NYAUSB_REQ_DIR_MASK) != 0u) {
        if (ctl->action != NYAUSB_CTL_ACTION_REPLY) {
            ep0_fail(dev);
            return;
        }
        (void)ep0_begin_reply(dev, &ctl->source, ctl->source_len);
    } else {
        if (ctl->action != NYAUSB_CTL_ACTION_RECEIVE || ctl->out_buf == NULL ||
            ctl->out_capacity < setup->wLength) {
            ep0_fail(dev);
            return;
        }
        (void)ep0_begin_data_out(dev);
    }
}

static nyausb_function_t *function_for_endpoint_addr(nyausb_device_t *dev,
                                                     uint8_t addr)
{
    nyausb_ep_t *ep = nyausb__endpoint_by_addr(dev, addr);
    if (ep == NULL) {
        return NULL;
    }
    return dev->functions[ep->function_index];
}

static void route_to_function(nyausb_device_t *dev, nyausb_function_t *fn)
{
    nyausb_fn_ctl_cb_t cb = NULL;
    if (fn != NULL && fn->ops != NULL) {
        cb = fn->ops->control;
    }
    route_to_function_cb(dev, fn, cb);
}

static nyausb_function_t *function_for_os_string(nyausb_device_t *dev)
{
    uint8_t i;
    for (i = 0u; i < dev->function_count; i++) {
        nyausb_function_t *fn = dev->functions[i];
        if (fn != NULL && fn->ops != NULL && fn->ops->os_vendor_code != 0u &&
            fn->ops->get_os_string != NULL) {
            return fn;
        }
    }
    return NULL;
}

static nyausb_function_t *function_for_os_vendor(nyausb_device_t *dev,
                                                 uint8_t vendor_code)
{
    uint8_t i;
    if (vendor_code == 0u) {
        return NULL;
    }
    for (i = 0u; i < dev->function_count; i++) {
        nyausb_function_t *fn = dev->functions[i];
        if (fn != NULL && fn->ops != NULL &&
            fn->ops->os_vendor_code == vendor_code &&
            fn->ops->os_control != NULL) {
            return fn;
        }
    }
    return NULL;
}

static void standard_get_descriptor(nyausb_device_t *dev, bool from_interface)
{
    nyausb_setup_t *s = &dev->control.setup;
    uint8_t type = (uint8_t)(s->wValue >> 8);
    uint8_t index = (uint8_t)(s->wValue & 0xFFu);
    nyausb_rom_t rom;

    if (from_interface) {
        uint8_t iface = (uint8_t)(s->wIndex & 0xFFu);
        nyausb_function_t *fn;
        if ((s->wIndex & 0xFF00u) != 0u || iface >= dev->total_interfaces) {
            ep0_fail(dev);
            return;
        }
        fn = nyausb__function_for_interface(dev, iface);
        route_to_function(dev, fn);
        return;
    }

    switch (type) {
    case NYAUSB_DESC_DEVICE:
        if (index != 0u) {
            ep0_fail(dev);
            return;
        }
        rom = nyausb_rom_ram(dev->device_desc, 18u);
        (void)ep0_begin_reply(dev, &rom, 18u);
        return;
    case NYAUSB_DESC_CONFIGURATION:
        if (index != 0u) {
            ep0_fail(dev);
            return;
        }
        rom = nyausb_rom_ram(dev->config_desc, dev->config_desc_len);
        (void)ep0_begin_reply(dev, &rom, dev->config_desc_len);
        return;
    case NYAUSB_DESC_STRING:
        if (index == 0u) {
            static const uint8_t lang_desc[4] = {
                4u, NYAUSB_DESC_STRING, 0x09u, 0x04u
            };
            (void)ep0_reply_small(dev, lang_desc, 4u);
            return;
        }
        if (s->wIndex != 0u && s->wIndex != NYAUSB_LANGID_EN_US) {
            ep0_fail(dev);
            return;
        }
        if (index == 0xEEu) {
            nyausb_function_t *fn = function_for_os_string(dev);
            if (fn == NULL) {
                ep0_fail(dev);
                return;
            }
            route_to_function_cb(dev, fn, fn->ops->get_os_string);
            return;
        }
        if (nyausb__string_begin(dev, index, &rom) != NYAUSB_OK) {
            ep0_fail(dev);
            return;
        }
        (void)ep0_begin_reply(dev, &rom, rom.size);
        return;
    case NYAUSB_DESC_DEVICE_QUALIFIER:
    case NYAUSB_DESC_OTHER_SPEED_CONFIG:
    case NYAUSB_DESC_BOS:
    case NYAUSB_DESC_INTERFACE:
    case NYAUSB_DESC_ENDPOINT:
        ep0_fail(dev);
        return;
    default: {
        /* Class-specific descriptor requested with device recipient. */
        uint8_t iface = (uint8_t)(s->wIndex & 0xFFu);
        nyausb_function_t *fn = nyausb__function_for_interface(dev, iface);
        route_to_function(dev, fn);
        return;
    }
    }
}

static void standard_device_request(nyausb_device_t *dev)
{
    nyausb_setup_t *s = &dev->control.setup;

    switch (s->bRequest) {
    case NYAUSB_REQ_GET_STATUS:
        if (s->wValue != 0u || s->wIndex != 0u) {
            ep0_fail(dev);
            return;
        }
        {
            uint8_t reply[2];
            reply[0] = 0u;
            if ((dev->config.attributes & NYAUSB_CONFIG_ATTR_SELF_POWERED) != 0u) {
                reply[0] |= 0x01u;
            }
            if (dev->remote_wakeup_enabled != 0u) {
                reply[0] |= 0x02u;
            }
            reply[1] = 0u;
            (void)ep0_reply_small(dev, reply, 2u);
        }
        return;
    case NYAUSB_REQ_CLEAR_FEATURE:
    case NYAUSB_REQ_SET_FEATURE:
        if (s->wLength != 0u) {
            ep0_fail(dev);
            return;
        }
        if (s->wValue == NYAUSB_FEATURE_DEVICE_REMOTE_WAKEUP &&
            s->wIndex == 0u &&
            (dev->backend_caps & NYAUSB_BACKEND_CAP_REMOTE_WAKEUP) != 0u) {
            dev->remote_wakeup_enabled =
                (s->bRequest == NYAUSB_REQ_SET_FEATURE) ? 1u : 0u;
            (void)ep0_start_status_in(dev);
        } else {
            ep0_fail(dev);
        }
        return;
    case NYAUSB_REQ_SET_ADDRESS:
        if (s->wValue > 127u || s->wIndex != 0u || s->wLength != 0u ||
            dev->configured != 0u) {
            ep0_fail(dev);
            return;
        }
        dev->ep0_set_address_pending = 1u;
        dev->ep0_set_address_value = (uint8_t)s->wValue;
        if (dev->backend.ops->set_address_prepare != NULL) {
            dev->backend.ops->set_address_prepare(dev->backend.ctx,
                                                  dev->ep0_set_address_value);
        }
        if (ep0_start_status_in(dev) != NYAUSB_OK) {
            dev->ep0_set_address_pending = 0u;
        }
        return;
    case NYAUSB_REQ_GET_DESCRIPTOR:
        standard_get_descriptor(dev, false);
        return;
    case NYAUSB_REQ_GET_CONFIGURATION:
        if (s->wValue != 0u || s->wIndex != 0u) {
            ep0_fail(dev);
            return;
        }
        {
            uint8_t value = dev->configured ? dev->configuration_value : 0u;
            (void)ep0_reply_small(dev, &value, 1u);
        }
        return;
    case NYAUSB_REQ_SET_CONFIGURATION:
        if (s->wIndex != 0u || s->wLength != 0u || s->wValue > 1u) {
            ep0_fail(dev);
            return;
        }
        if (apply_configuration(dev, (uint8_t)s->wValue) != NYAUSB_OK) {
            ep0_fail(dev);
            return;
        }
        (void)ep0_start_status_in(dev);
        return;
    case NYAUSB_REQ_SET_DESCRIPTOR:
    default:
        ep0_fail(dev);
        return;
    }
}

static void standard_interface_request(nyausb_device_t *dev)
{
    nyausb_setup_t *s = &dev->control.setup;
    uint8_t iface = (uint8_t)(s->wIndex & 0xFFu);

    if (s->bRequest == NYAUSB_REQ_GET_DESCRIPTOR) {
        standard_get_descriptor(dev, true);
        return;
    }
    if ((s->wIndex & 0xFF00u) != 0u || iface >= dev->total_interfaces) {
        ep0_fail(dev);
        return;
    }
    switch (s->bRequest) {
    case NYAUSB_REQ_GET_STATUS:
        if (s->wValue != 0u) {
            ep0_fail(dev);
            return;
        }
        {
            uint8_t reply[2] = {0u, 0u};
            (void)ep0_reply_small(dev, reply, 2u);
        }
        return;
    case NYAUSB_REQ_GET_INTERFACE:
        if (s->wValue != 0u) {
            ep0_fail(dev);
            return;
        }
        {
            uint8_t alt = dev->interface_alt[iface];
            (void)ep0_reply_small(dev, &alt, 1u);
        }
        return;
    case NYAUSB_REQ_SET_INTERFACE:
        if (s->wValue > 255u || s->wLength != 0u ||
            dev->configured == 0u ||
            !nyausb__find_interface(dev->config_desc, dev->config_desc_len,
                                    iface, (uint8_t)s->wValue)) {
            ep0_fail(dev);
            return;
        }
        if (switch_interface(dev, iface, (uint8_t)s->wValue) != NYAUSB_OK) {
            ep0_fail(dev);
            return;
        }
        (void)ep0_start_status_in(dev);
        return;
    default:
        ep0_fail(dev);
        return;
    }
}

static void standard_endpoint_request(nyausb_device_t *dev)
{
    nyausb_setup_t *s = &dev->control.setup;
    uint8_t addr = (uint8_t)(s->wIndex & 0xFFu);
    nyausb_ep_t *ep;

    if ((s->wIndex & 0xFF00u) != 0u) {
        ep0_fail(dev);
        return;
    }
    switch (s->bRequest) {
    case NYAUSB_REQ_GET_STATUS:
        if (s->wValue != 0u) {
            ep0_fail(dev);
            return;
        }
        {
            uint8_t reply[2] = {0u, 0u};
            if (addr != 0x00u && addr != 0x80u) {
                ep = nyausb__endpoint_by_addr(dev, addr);
                if (ep == NULL) {
                    ep0_fail(dev);
                    return;
                }
                reply[0] = ep->halted ? 0x01u : 0x00u;
            }
            (void)ep0_reply_small(dev, reply, 2u);
        }
        return;
    case NYAUSB_REQ_CLEAR_FEATURE:
    case NYAUSB_REQ_SET_FEATURE:
        if (s->wValue != NYAUSB_FEATURE_ENDPOINT_HALT || s->wLength != 0u ||
            addr == 0x00u || addr == 0x80u) {
            ep0_fail(dev);
            return;
        }
        ep = nyausb__endpoint_by_addr(dev, addr);
        if (ep == NULL) {
            ep0_fail(dev);
            return;
        }
        {
            bool halt = (s->bRequest == NYAUSB_REQ_SET_FEATURE);
            nyausb_function_t *fn;
            if (dev->backend.ops->ep_set_stall(dev->backend.ctx, addr,
                                               halt) != NYAUSB_OK) {
                ep0_fail(dev);
                return;
            }
            ep->halted = halt ? 1u : 0u;
            /*
             * Setting halt cancels a pending transfer; the backend must not
             * report its completion. The function is notified via ep_halt and
             * may re-arm the endpoint after the host clears halt.
             */
            ep->busy = 0u;
            fn = dev->functions[ep->function_index];
            if (fn != NULL && fn->ops != NULL && fn->ops->ep_halt != NULL) {
                fn->ops->ep_halt(fn, ep, halt);
            }
            (void)ep0_start_status_in(dev);
        }
        return;
    default:
        ep0_fail(dev);
        return;
    }
}

static void class_vendor_request(nyausb_device_t *dev, uint8_t recipient)
{
    nyausb_setup_t *s = &dev->control.setup;

    /* Microsoft OS 1.0 feature descriptor requests (vendor IN, wIndex 4/5). */
    if ((s->bmRequestType & NYAUSB_REQ_TYPE_MASK) == NYAUSB_REQ_TYPE_VENDOR &&
        (s->bmRequestType & NYAUSB_REQ_DIR_MASK) != 0u &&
        (s->wIndex == 0x0004u || s->wIndex == 0x0005u)) {
        nyausb_function_t *fn = function_for_os_vendor(dev, s->bRequest);
        if (fn != NULL) {
            route_to_function_cb(dev, fn, fn->ops->os_control);
            return;
        }
    }

    if (recipient == NYAUSB_REQ_RECIP_INTERFACE) {
        uint8_t iface = (uint8_t)(s->wIndex & 0xFFu);
        nyausb_function_t *fn;
        /*
         * The high byte of wIndex is class-specific for class interface
         * requests (for example UAC1 puts the Entity ID there). Vendor
         * interface requests keep the reserved high byte as zero.
         */
        if ((s->bmRequestType & NYAUSB_REQ_TYPE_MASK) ==
                NYAUSB_REQ_TYPE_VENDOR &&
            (s->wIndex & 0xFF00u) != 0u) {
            ep0_fail(dev);
            return;
        }
        if (iface >= dev->total_interfaces) {
            ep0_fail(dev);
            return;
        }
        fn = nyausb__function_for_interface(dev, iface);
        route_to_function(dev, fn);
    } else if (recipient == NYAUSB_REQ_RECIP_ENDPOINT) {
        uint8_t addr = (uint8_t)(s->wIndex & 0xFFu);
        nyausb_function_t *fn;
        if ((s->wIndex & 0xFF00u) != 0u) {
            ep0_fail(dev);
            return;
        }
        fn = function_for_endpoint_addr(dev, addr);
        route_to_function(dev, fn);
    } else if (recipient == NYAUSB_REQ_RECIP_DEVICE &&
               (s->bmRequestType & NYAUSB_REQ_TYPE_MASK) ==
                   NYAUSB_REQ_TYPE_VENDOR) {
        /* Vendor requests addressed to the device (e.g. USBasp). */
        nyausb_function_t *fn = NULL;
        uint8_t i;
        for (i = 0u; i < dev->function_count; i++) {
            nyausb_function_t *cand = dev->functions[i];
            if (cand != NULL && cand->ops != NULL &&
                cand->ops->device_control != NULL) {
                fn = cand;
                break;
            }
        }
        if (fn == NULL) {
            ep0_fail(dev);
            return;
        }
        route_to_function_cb(dev, fn, fn->ops->device_control);
    } else {
        /* Other recipient class/vendor requests are not supported. */
        ep0_fail(dev);
    }
}

static void store_setup(nyausb_device_t *dev, const uint8_t raw[8])
{
    nyausb_setup_t *s = &dev->control.setup;

    s->bmRequestType = raw[0];
    s->bRequest = raw[1];
    s->wValue = (uint16_t)((uint16_t)raw[2] | ((uint16_t)raw[3] << 8));
    s->wIndex = (uint16_t)((uint16_t)raw[4] | ((uint16_t)raw[5] << 8));
    s->wLength = (uint16_t)((uint16_t)raw[6] | ((uint16_t)raw[7] << 8));
}

static void handle_setup(nyausb_device_t *dev, const uint8_t raw[8])
{
    uint8_t type;
    uint8_t recipient;

    memset(&dev->control, 0, sizeof(dev->control));
    store_setup(dev, raw);
    dev->ep0_state = NYAUSB_EP0_IDLE;
    dev->ep0_set_address_pending = 0u;
    dev->ep0_data_offset = 0u;
    dev->ep0_data_total = 0u;
    dev->ep0_zlp_pending = 0u;
    dev->ep0_zlp_sent = 0u;

    type = (uint8_t)(dev->control.setup.bmRequestType & NYAUSB_REQ_TYPE_MASK);
    recipient =
        (uint8_t)(dev->control.setup.bmRequestType & NYAUSB_REQ_RECIP_MASK);

    if (type == NYAUSB_REQ_TYPE_STANDARD) {
        if (recipient == NYAUSB_REQ_RECIP_DEVICE) {
            standard_device_request(dev);
        } else if (recipient == NYAUSB_REQ_RECIP_INTERFACE) {
            standard_interface_request(dev);
        } else if (recipient == NYAUSB_REQ_RECIP_ENDPOINT) {
            standard_endpoint_request(dev);
        } else {
            ep0_fail(dev);
        }
    } else if (type == NYAUSB_REQ_TYPE_CLASS ||
               type == NYAUSB_REQ_TYPE_VENDOR) {
        class_vendor_request(dev, recipient);
    } else {
        ep0_fail(dev);
    }
}

/* ------------------------------------------------------------------------- */
/* EP0 events                                                                */
/* ------------------------------------------------------------------------- */

static void handle_ep0_tx_done(nyausb_device_t *dev)
{
    if (dev->ep0_state != NYAUSB_EP0_DATA_IN) {
        return; /* stale or unexpected event */
    }
    if (dev->ep0_data_offset < dev->ep0_data_total) {
        (void)ep0_queue_data_packet(dev);
        return;
    }
    if (dev->ep0_zlp_pending != 0u && dev->ep0_zlp_sent == 0u) {
        nyausb_status_t status;
        dev->ep0_zlp_sent = 1u;
        status = dev->backend.ops->ep0_send_packet(dev->backend.ctx,
                                                   dev->ep0_buf, 0u);
        if (status != NYAUSB_OK) {
            ep0_fail(dev);
        }
        return;
    }
    (void)ep0_start_status_out(dev);
}

static void handle_ep0_rx_done(nyausb_device_t *dev, uint16_t len)
{
    nyausb_setup_t *s;
    uint16_t w_length;
    uint16_t chunk;
    bool done;

    if (dev->ep0_state != NYAUSB_EP0_DATA_OUT) {
        return;
    }
    s = &dev->control.setup;
    w_length = s->wLength;
    chunk = (uint16_t)(w_length - dev->ep0_out_offset);
    if (chunk > dev->ep0_max_packet) {
        chunk = dev->ep0_max_packet;
    }
    if (len > chunk || chunk == 0u) {
        ep0_fail(dev);
        return;
    }
    dev->ep0_out_offset = (uint16_t)(dev->ep0_out_offset + len);
    done = (len < dev->ep0_max_packet) || (dev->ep0_out_offset >= w_length);
    if (!done) {
        nyausb_status_t status;
        uint16_t next_chunk = (uint16_t)(w_length - dev->ep0_out_offset);
        if (next_chunk > dev->ep0_max_packet) {
            next_chunk = dev->ep0_max_packet;
        }
        status = dev->backend.ops->ep0_recv_packet(
            dev->backend.ctx,
            dev->control.out_buf + dev->ep0_out_offset,
            (uint8_t)next_chunk);
        if (status != NYAUSB_OK) {
            ep0_fail(dev);
        }
        return;
    }

    {
        nyausb_function_t *fn = dev->control.function;
        nyausb_status_t status;
        if (fn == NULL || fn->ops == NULL || fn->ops->control_data == NULL) {
            ep0_fail(dev);
            return;
        }
        status = fn->ops->control_data(fn, &dev->control,
                                       dev->control.out_buf,
                                       dev->ep0_out_offset);
        if (status != NYAUSB_OK) {
            ep0_fail(dev);
            return;
        }
        (void)ep0_start_status_in(dev);
    }
}

static void handle_ep0_status_done(nyausb_device_t *dev)
{
    if (dev->ep0_state != NYAUSB_EP0_STATUS_IN &&
        dev->ep0_state != NYAUSB_EP0_STATUS_OUT) {
        return;
    }
    if (dev->ep0_set_address_pending != 0u) {
        uint8_t addr = dev->ep0_set_address_value;
        dev->ep0_set_address_pending = 0u;
        dev->backend.ops->set_address(dev->backend.ctx, addr);
        dev->address = addr;
        if (dev->configured == 0u) {
            dev->state = (addr == 0u) ? NYAUSB_STATE_DEFAULT
                                      : NYAUSB_STATE_ADDRESS;
        }
    }
    dev->ep0_state = NYAUSB_EP0_IDLE;
    dev->control.action = NYAUSB_CTL_ACTION_NONE;
}

/* ------------------------------------------------------------------------- */
/* Event dispatch                                                            */
/* ------------------------------------------------------------------------- */

static void handle_event(nyausb_device_t *dev, const nyausb_event_t *event)
{
    uint8_t i;

    switch (event->type) {
    case NYAUSB_EVENT_RESET:
        reset_protocol_state(dev);
        break;
    case NYAUSB_EVENT_SETUP:
        handle_setup(dev, event->u.setup.setup);
        break;
    case NYAUSB_EVENT_EP0_TX_DONE:
        handle_ep0_tx_done(dev);
        break;
    case NYAUSB_EVENT_EP0_RX_DONE:
        handle_ep0_rx_done(dev, event->u.ep0_rx.len);
        break;
    case NYAUSB_EVENT_EP0_STATUS_DONE:
        handle_ep0_status_done(dev);
        break;
    case NYAUSB_EVENT_EP_COMPLETE:
        nyausb__endpoint_complete(dev, event);
        break;
    case NYAUSB_EVENT_SOF:
        for (i = 0u; i < dev->function_count; i++) {
            nyausb_function_t *fn = dev->functions[i];
            if (fn != NULL && fn->ops != NULL && fn->ops->sof != NULL) {
                fn->ops->sof(fn, event->u.sof.frame);
            }
        }
        break;
    case NYAUSB_EVENT_SUSPEND:
        dev->suspended = 1u;
        for (i = 0u; i < dev->function_count; i++) {
            nyausb_function_t *fn = dev->functions[i];
            if (fn != NULL && fn->ops != NULL && fn->ops->suspend != NULL) {
                fn->ops->suspend(fn);
            }
        }
        break;
    case NYAUSB_EVENT_RESUME:
        dev->suspended = 0u;
        for (i = 0u; i < dev->function_count; i++) {
            nyausb_function_t *fn = dev->functions[i];
            if (fn != NULL && fn->ops != NULL && fn->ops->resume != NULL) {
                fn->ops->resume(fn);
            }
        }
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

static bool backend_ops_valid(const nyausb_backend_ops_t *ops)
{
    if (ops == NULL) {
        return false;
    }
    return ops->init != NULL && ops->deinit != NULL && ops->info != NULL &&
           ops->set_connected != NULL && ops->poll_event != NULL &&
           ops->ep_reserve != NULL && ops->ep_release != NULL &&
           ops->ep_enable != NULL && ops->ep_disable != NULL &&
           ops->ep_set_stall != NULL && ops->ep_start_xfer != NULL &&
           ops->ep0_send_packet != NULL && ops->ep0_recv_packet != NULL &&
           ops->ep0_status_in != NULL && ops->ep0_status_out != NULL &&
           ops->ep0_stall != NULL && ops->set_address != NULL;
}

nyausb_status_t nyausb_init(nyausb_device_t *dev,
                            const nyausb_backend_t *backend,
                            const nyausb_device_config_t *config,
                            nyausb_function_t *const *functions,
                            uint8_t function_count)
{
    nyausb_backend_info_t info;
    nyausb_status_t status;
    uint8_t i;

    if (dev == NULL || backend == NULL || config == NULL ||
        functions == NULL || function_count == 0u ||
        function_count > NYAUSB_MAX_FUNCTIONS ||
        !backend_ops_valid(backend->ops)) {
        return NYAUSB_ERR_INVALID;
    }
    memset(dev, 0, sizeof(*dev));
    dev->backend = *backend;
    dev->config = *config;
    dev->function_count = function_count;
    for (i = 0u; i < function_count; i++) {
        if (functions[i] == NULL || functions[i]->ops == NULL) {
            return NYAUSB_ERR_INVALID;
        }
        dev->functions[i] = functions[i];
    }

    status = backend->ops->init(backend->ctx);
    if (status != NYAUSB_OK) {
        return status;
    }
    memset(&info, 0, sizeof(info));
    status = backend->ops->info(backend->ctx, &info);
    if (status != NYAUSB_OK) {
        backend->ops->deinit(backend->ctx);
        return status;
    }
    if ((info.caps & NYAUSB_BACKEND_CAP_FULL_SPEED) == 0u ||
        (info.ep0_max_packet != 8u && info.ep0_max_packet != 16u &&
         info.ep0_max_packet != 32u && info.ep0_max_packet != 64u) ||
        info.ep0_max_packet > NYAUSB_EP0_PACKET_MAX) {
        backend->ops->deinit(backend->ctx);
        return NYAUSB_ERR_UNSUPPORTED;
    }
    dev->backend_caps = info.caps;
    dev->ep0_max_packet = info.ep0_max_packet;

    status = nyausb__build_descriptors(dev);
    if (status != NYAUSB_OK) {
        backend->ops->deinit(backend->ctx);
        return status;
    }
    dev->initialized = 1u;
    reset_protocol_state(dev);
    return NYAUSB_OK;
}

void nyausb_deinit(nyausb_device_t *dev)
{
    if (dev == NULL || dev->initialized == 0u) {
        return;
    }
    nyausb__endpoints_disable_all(dev);
    dev->backend.ops->deinit(dev->backend.ctx);
    dev->initialized = 0u;
}

nyausb_status_t nyausb_set_connected(nyausb_device_t *dev, bool connected)
{
    if (dev == NULL || dev->initialized == 0u) {
        return NYAUSB_ERR_INVALID;
    }
    return dev->backend.ops->set_connected(dev->backend.ctx, connected);
}

bool nyausb_task_step(nyausb_device_t *dev)
{
    nyausb_event_t event;

    if (dev == NULL || dev->initialized == 0u) {
        return false;
    }
    if (!dev->backend.ops->poll_event(dev->backend.ctx, &event)) {
        return false;
    }
    handle_event(dev, &event);
    return true;
}

void nyausb_task(nyausb_device_t *dev)
{
    while (nyausb_task_step(dev)) {
    }
}

bool nyausb_is_configured(const nyausb_device_t *dev)
{
    return dev != NULL && dev->configured != 0u;
}

uint8_t nyausb_device_address(const nyausb_device_t *dev)
{
    return (dev != NULL) ? dev->address : 0u;
}
