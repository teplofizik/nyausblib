/*
 * nyausb - descriptor builder, configuration assembly, string encoding.
 */
#include <string.h>

#include "nyausb/descriptor.h"
#include "internal.h"

#define NYAUSB_STRING_MAX_UNITS 126u /* 2 + 2*126 = 254 <= 255 */

#if NYAUSB_CONFIG_DESC_MAX < 9
#error "NYAUSB_CONFIG_DESC_MAX must be at least 9"
#endif

/* ------------------------------------------------------------------------- */
/* UTF-8 -> UTF-16LE string descriptors                                      */
/* ------------------------------------------------------------------------- */

static bool rom_byte(const nyausb_rom_t *src, uint16_t pos, uint8_t *out)
{
    return nyausb_rom_read(src, pos, out, 1u) == 1u;
}

static uint32_t utf8_next(const nyausb_rom_t *src, uint16_t *pos)
{
    uint16_t p = *pos;
    uint8_t b0;
    uint8_t need;
    uint8_t i;
    uint32_t cp;
    uint32_t min_cp;

    if (!rom_byte(src, p, &b0)) {
        *pos = p;
        return 0xFFFDu;
    }
    p++;
    if (b0 < 0x80u) {
        *pos = p;
        return (uint32_t)b0;
    }
    if ((b0 & 0xE0u) == 0xC0u) {
        need = 1u;
        cp = (uint32_t)(b0 & 0x1Fu);
        min_cp = 0x80u;
    } else if ((b0 & 0xF0u) == 0xE0u) {
        need = 2u;
        cp = (uint32_t)(b0 & 0x0Fu);
        min_cp = 0x800u;
    } else if ((b0 & 0xF8u) == 0xF0u) {
        need = 3u;
        cp = (uint32_t)(b0 & 0x07u);
        min_cp = 0x10000u;
    } else {
        *pos = p;
        return 0xFFFDu;
    }
    for (i = 0u; i < need; i++) {
        uint8_t b;
        if (!rom_byte(src, p, &b)) {
            *pos = p;
            return 0xFFFDu;
        }
        if ((b & 0xC0u) != 0x80u) {
            *pos = p;
            return 0xFFFDu;
        }
        p++;
        cp = (cp << 6) | (uint32_t)(b & 0x3Fu);
    }
    *pos = p;
    if (cp < min_cp || cp > 0x10FFFFu ||
        (cp >= 0xD800u && cp <= 0xDFFFu)) {
        return 0xFFFDu;
    }
    return cp;
}

static nyausb_status_t string_count_units(const nyausb_rom_t *src,
                                          uint16_t *out_units)
{
    uint16_t pos = 0u;
    uint16_t units = 0u;

    if (src == NULL || out_units == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (src->size > 0u && src->read == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    while (pos < src->size) {
        uint16_t prev = pos;
        uint32_t cp = utf8_next(src, &pos);
        if (pos == prev) {
            return NYAUSB_ERR_IO;
        }
        units = (uint16_t)(units + ((cp > 0xFFFFu) ? 2u : 1u));
        if (units > NYAUSB_STRING_MAX_UNITS) {
            return NYAUSB_ERR_INVALID;
        }
    }
    *out_units = units;
    return NYAUSB_OK;
}

static void stream_fill_unit(uint8_t *out, uint16_t first, uint16_t last,
                             uint16_t unit_index, uint16_t unit)
{
    uint16_t lo = (uint16_t)(2u + (unit_index * 2u));
    uint16_t hi = (uint16_t)(lo + 1u);

    if (lo >= first && lo < last) {
        out[lo - first] = (uint8_t)(unit & 0xFFu);
    }
    if (hi >= first && hi < last) {
        out[hi - first] = (uint8_t)(unit >> 8);
    }
}

static uint16_t string_stream_read(const void *ctx, uint16_t offset,
                                   void *dst, uint16_t len)
{
    const nyausb_string_stream_t *stream = (const nyausb_string_stream_t *)ctx;
    const nyausb_rom_t *src;
    uint8_t *out = (uint8_t *)dst;
    uint16_t total;
    uint16_t first;
    uint16_t last;
    uint16_t i;
    uint16_t spos = 0u;
    uint16_t unit_index = 0u;

    if (stream == NULL || stream->source == NULL || dst == NULL || len == 0u) {
        return 0u;
    }
    src = stream->source;
    total = (uint16_t)(2u + (stream->units * 2u));
    if (offset >= total) {
        return 0u;
    }
    if (len > (uint16_t)(total - offset)) {
        len = (uint16_t)(total - offset);
    }
    first = offset;
    last = (uint16_t)(offset + len);

    for (i = 0u; i < len; i++) {
        uint16_t p = (uint16_t)(offset + i);
        if (p == 0u) {
            out[i] = (uint8_t)total; /* bLength */
        } else if (p == 1u) {
            out[i] = NYAUSB_DESC_STRING;
        } else {
            out[i] = 0u;
        }
    }

    while (spos < src->size && unit_index < stream->units) {
        uint32_t cp = utf8_next(src, &spos);
        if (cp > 0xFFFFu) {
            uint32_t v = cp - 0x10000u;
            uint16_t hi = (uint16_t)(0xD800u + (v >> 10));
            uint16_t lo = (uint16_t)(0xDC00u + (v & 0x3FFu));
            stream_fill_unit(out, first, last, unit_index, hi);
            unit_index++;
            if (unit_index < stream->units) {
                stream_fill_unit(out, first, last, unit_index, lo);
                unit_index++;
            }
        } else {
            stream_fill_unit(out, first, last, unit_index, (uint16_t)cp);
            unit_index++;
        }
    }
    return len;
}

nyausb_status_t nyausb__add_string(nyausb_device_t *dev,
                                   const nyausb_rom_t *source,
                                   uint8_t *out_index)
{
    uint16_t units = 0u;
    uint8_t index;
    nyausb_status_t status;

    if (dev == NULL || source == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    status = string_count_units(source, &units);
    if (status != NYAUSB_OK) {
        return status;
    }
    /* Keep at least one free slot for the trailing index check. */
    if (dev->string_count >= NYAUSB_MAX_STRINGS || dev->string_count == 254u) {
        return NYAUSB_ERR_NO_MEMORY;
    }
    index = (uint8_t)(dev->string_count + 1u);
    dev->strings[dev->string_count] = *source;
    dev->string_count++;
    if (out_index != NULL) {
        *out_index = index;
    }
    return NYAUSB_OK;
}

nyausb_status_t nyausb__string_begin(nyausb_device_t *dev, uint8_t index,
                                     nyausb_rom_t *out_source)
{
    const nyausb_rom_t *src;
    uint16_t units = 0u;
    nyausb_status_t status;

    if (dev == NULL || out_source == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (index == 0u || index > dev->string_count) {
        return NYAUSB_ERR_NOT_FOUND;
    }
    src = &dev->strings[index - 1u];
    status = string_count_units(src, &units);
    if (status != NYAUSB_OK) {
        return status;
    }
    dev->string_stream.source = src;
    dev->string_stream.units = units;

    out_source->ctx = &dev->string_stream;
    out_source->size = (uint16_t)(2u + (units * 2u));
    out_source->read = string_stream_read;
    return NYAUSB_OK;
}

/* ------------------------------------------------------------------------- */
/* Descriptor scanning                                                       */
/* ------------------------------------------------------------------------- */

bool nyausb__find_interface(const uint8_t *cfg, uint16_t len,
                            uint8_t iface, uint8_t alt)
{
    uint16_t offset = 0u;

    if (cfg == NULL) {
        return false;
    }
    while (offset + 2u <= len) {
        uint8_t b_length = cfg[offset];
        uint8_t b_type = cfg[offset + 1u];

        if (b_length < 2u || (uint16_t)(offset + b_length) > len) {
            break;
        }
        if (b_type == NYAUSB_DESC_INTERFACE && b_length >= 9u &&
            cfg[offset + 2u] == iface && cfg[offset + 3u] == alt) {
            return true;
        }
        offset = (uint16_t)(offset + b_length);
    }
    return false;
}

/* ------------------------------------------------------------------------- */
/* Builder API                                                               */
/* ------------------------------------------------------------------------- */

static bool builder_valid(const nyausb_desc_builder_t *builder)
{
    return builder != NULL && builder->device != NULL &&
           builder->function != NULL && builder->phase != NYAUSB_BUILDER_IDLE;
}

nyausb_status_t nyausb_desc_add_string(nyausb_desc_builder_t *builder,
                                       const nyausb_rom_t *source,
                                       uint8_t *out_index)
{
    if (!builder_valid(builder)) {
        return NYAUSB_ERR_INVALID;
    }
    return nyausb__add_string(builder->device, source, out_index);
}

nyausb_status_t nyausb_desc_declare(nyausb_desc_builder_t *builder,
                                    uint8_t interface_count,
                                    const nyausb_iad_t *iad)
{
    nyausb_function_t *fn;

    if (!builder_valid(builder) || builder->phase != NYAUSB_BUILDER_DECLARE) {
        return NYAUSB_ERR_INVALID;
    }
    fn = builder->function;
    if (fn->declared != 0u || interface_count == 0u) {
        return NYAUSB_ERR_INVALID;
    }
    fn->declared = 1u;
    fn->interface_count = interface_count;
    if (iad != NULL) {
        fn->has_iad = 1u;
        fn->iad_class = iad->function_class;
        fn->iad_subclass = iad->function_subclass;
        fn->iad_protocol = iad->function_protocol;
    } else {
        fn->has_iad = 0u;
        fn->iad_class = 0u;
        fn->iad_subclass = 0u;
        fn->iad_protocol = 0u;
    }
    return NYAUSB_OK;
}

nyausb_status_t nyausb_desc_interface(nyausb_desc_builder_t *builder,
                                      uint8_t interface, uint8_t alt,
                                      uint8_t class_code, uint8_t subclass,
                                      uint8_t protocol, uint8_t string_index)
{
    nyausb_device_t *dev;
    nyausb_function_t *fn;
    uint8_t *cfg;
    uint8_t *d;
    uint16_t len;
    uint8_t offset_in_fn;

    if (!builder_valid(builder) || builder->phase != NYAUSB_BUILDER_EMIT) {
        return NYAUSB_ERR_INVALID;
    }
    dev = builder->device;
    fn = builder->function;
    if (interface < fn->first_interface) {
        return NYAUSB_ERR_INVALID;
    }
    offset_in_fn = (uint8_t)(interface - fn->first_interface);
    if (offset_in_fn >= fn->interface_count) {
        return NYAUSB_ERR_INVALID;
    }
    if (string_index > dev->string_count) {
        return NYAUSB_ERR_INVALID;
    }
    if (nyausb__find_interface(dev->config_desc, builder->length,
                               interface, alt)) {
        return NYAUSB_ERR_INVALID;
    }
    if (builder->has_last_if != 0u) {
        if (interface < builder->last_if) {
            return NYAUSB_ERR_INVALID;
        }
        if (interface == builder->last_if && alt <= builder->last_alt) {
            return NYAUSB_ERR_INVALID;
        }
    }
    len = builder->length;
    if ((uint32_t)len + 9u > (uint32_t)NYAUSB_CONFIG_DESC_MAX) {
        return NYAUSB_ERR_FULL;
    }
    cfg = dev->config_desc;
    d = cfg + len;
    d[0] = 9u;
    d[1] = NYAUSB_DESC_INTERFACE;
    d[2] = interface;
    d[3] = alt;
    d[4] = 0u; /* bNumEndpoints, patched by endpoint descriptors */
    d[5] = class_code;
    d[6] = subclass;
    d[7] = protocol;
    d[8] = string_index;

    builder->current_if_valid = 1u;
    builder->current_if_offset = len;
    builder->current_if_ep_count = 0u;
    builder->has_last_if = 1u;
    builder->last_if = interface;
    builder->last_alt = alt;
    builder->length = (uint16_t)(len + 9u);
    return NYAUSB_OK;
}

nyausb_status_t nyausb_desc_raw_rom(nyausb_desc_builder_t *builder,
                                    const nyausb_rom_t *source, uint16_t len)
{
    nyausb_device_t *dev;
    uint16_t got;
    uint16_t old_len;

    if (!builder_valid(builder) || builder->phase != NYAUSB_BUILDER_EMIT ||
        builder->current_if_valid == 0u) {
        return NYAUSB_ERR_INVALID;
    }
    if (len == 0u) {
        return NYAUSB_OK;
    }
    if (source == NULL || source->read == NULL || source->size < len) {
        return NYAUSB_ERR_INVALID;
    }
    dev = builder->device;
    if ((uint32_t)builder->length + (uint32_t)len >
        (uint32_t)NYAUSB_CONFIG_DESC_MAX) {
        return NYAUSB_ERR_FULL;
    }
    old_len = builder->length;
    got = nyausb_rom_read(source, 0u, dev->config_desc + old_len, len);
    if (got != len) {
        return NYAUSB_ERR_IO;
    }
    builder->length = (uint16_t)(old_len + len);
    return NYAUSB_OK;
}

nyausb_status_t nyausb_desc_raw_ram(nyausb_desc_builder_t *builder,
                                    const void *data, uint16_t len)
{
    nyausb_rom_t rom;

    if (!builder_valid(builder) || builder->phase != NYAUSB_BUILDER_EMIT ||
        builder->current_if_valid == 0u) {
        return NYAUSB_ERR_INVALID;
    }
    if (len == 0u) {
        return NYAUSB_OK;
    }
    if (data == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    rom = nyausb_rom_ram(data, len);
    return nyausb_desc_raw_rom(builder, &rom, len);
}

nyausb_status_t nyausb_desc_endpoint(nyausb_desc_builder_t *builder,
                                     const nyausb_ep_spec_t *spec,
                                     nyausb_ep_t **out_ep)
{
    nyausb_device_t *dev;
    nyausb_function_t *fn;
    nyausb_ep_t *ep;
    nyausb_ep_spec_t copy;
    uint8_t addr = 0u;
    uint8_t *cfg;
    uint8_t *d;
    uint16_t len;
    uint16_t i;
    uint16_t max_packet;
    nyausb_status_t status;

    if (out_ep != NULL) {
        *out_ep = NULL;
    }
    if (!builder_valid(builder) || builder->phase != NYAUSB_BUILDER_EMIT ||
        builder->current_if_valid == 0u || spec == NULL || out_ep == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    copy = *spec;
    if (copy.direction != NYAUSB_EP_DIR_OUT && copy.direction != NYAUSB_EP_DIR_IN) {
        return NYAUSB_ERR_INVALID;
    }
    if (copy.type == NYAUSB_EP_TYPE_BULK) {
        if (copy.interval != 0u || copy.max_packet == 0u ||
            copy.max_packet > 64u) {
            return NYAUSB_ERR_INVALID;
        }
    } else if (copy.type == NYAUSB_EP_TYPE_INTERRUPT ||
               copy.type == NYAUSB_EP_TYPE_ISO) {
        if (copy.interval == 0u || copy.max_packet == 0u) {
            return NYAUSB_ERR_INVALID;
        }
        if (copy.type == NYAUSB_EP_TYPE_INTERRUPT && copy.max_packet > 64u) {
            return NYAUSB_ERR_INVALID;
        }
        if (copy.type == NYAUSB_EP_TYPE_ISO && copy.max_packet > 1023u) {
            return NYAUSB_ERR_INVALID;
        }
        if (copy.type == NYAUSB_EP_TYPE_ISO && copy.attributes != 0u &&
            (copy.attributes & 0x03u) != NYAUSB_EP_TYPE_ISO) {
            return NYAUSB_ERR_INVALID;
        }
    } else {
        return NYAUSB_ERR_INVALID;
    }

    dev = builder->device;
    fn = builder->function;
    if (builder->current_if_ep_count >= 255u ||
        dev->endpoint_count >= NYAUSB_MAX_ENDPOINTS) {
        return NYAUSB_ERR_NO_MEMORY;
    }
    len = builder->length;
    if ((uint32_t)len + 7u > (uint32_t)NYAUSB_CONFIG_DESC_MAX) {
        return NYAUSB_ERR_FULL;
    }

    status = dev->backend.ops->ep_reserve(dev->backend.ctx, &copy, &addr);
    if (status != NYAUSB_OK) {
        return status;
    }
    if ((addr & 0x80u) != copy.direction || (addr & 0x0Fu) == 0u) {
        dev->backend.ops->ep_release(dev->backend.ctx, addr);
        return NYAUSB_ERR_IO;
    }
    for (i = 0u; i < dev->endpoint_count; i++) {
        if (dev->endpoints[i].addr == addr) {
            dev->backend.ops->ep_release(dev->backend.ctx, addr);
            return NYAUSB_ERR_IO;
        }
    }

    cfg = dev->config_desc;
    ep = &dev->endpoints[dev->endpoint_count];
    memset(ep, 0, sizeof(*ep));
    ep->device = dev;
    ep->addr = addr;
    ep->spec = copy;
    ep->function_index = fn->index;
    ep->interface = cfg[builder->current_if_offset + 2u];
    ep->alt = cfg[builder->current_if_offset + 3u];

    d = cfg + len;
    max_packet = copy.max_packet;
    d[0] = 7u;
    d[1] = NYAUSB_DESC_ENDPOINT;
    d[2] = addr;
    d[3] = (copy.type == NYAUSB_EP_TYPE_ISO && copy.attributes != 0u) ?
           copy.attributes : copy.type;
    d[4] = (uint8_t)(max_packet & 0xFFu);
    d[6] = copy.interval;
    if (copy.type == NYAUSB_EP_TYPE_ISO) {
        d[5] = (uint8_t)((max_packet >> 8) & 0x07u);
    } else {
        d[5] = 0u;
    }

    cfg[builder->current_if_offset + 4u] =
        (uint8_t)(builder->current_if_ep_count + 1u);
    builder->current_if_ep_count++;
    builder->length = (uint16_t)(len + 7u);
    dev->endpoint_count++;
    *out_ep = ep;
    return NYAUSB_OK;
}

uint8_t nyausb_function_interface(const nyausb_function_t *fn, uint8_t offset)
{
    uint16_t iface;

    if (fn == NULL || fn->declared == 0u || offset >= fn->interface_count) {
        return 0xFFu;
    }
    iface = (uint16_t)fn->first_interface + (uint16_t)offset;
    return (iface > 254u) ? 0xFFu : (uint8_t)iface;
}

/* ------------------------------------------------------------------------- */
/* Device and configuration descriptor assembly                              */
/* ------------------------------------------------------------------------- */

static nyausb_status_t register_device_strings(nyausb_device_t *dev,
                                               uint8_t *mfg_idx,
                                               uint8_t *prod_idx,
                                               uint8_t *serial_idx)
{
    nyausb_status_t status;

    *mfg_idx = 0u;
    *prod_idx = 0u;
    *serial_idx = 0u;
    dev->config_string_index = 0u;

    if (dev->config.manufacturer.size > 0u) {
        status = nyausb__add_string(dev, &dev->config.manufacturer, mfg_idx);
        if (status != NYAUSB_OK) {
            return status;
        }
    }
    if (dev->config.product.size > 0u) {
        status = nyausb__add_string(dev, &dev->config.product, prod_idx);
        if (status != NYAUSB_OK) {
            return status;
        }
    }
    if (dev->config.serial.size > 0u) {
        status = nyausb__add_string(dev, &dev->config.serial, serial_idx);
        if (status != NYAUSB_OK) {
            return status;
        }
    }
    if (dev->config.configuration.size > 0u) {
        status = nyausb__add_string(dev, &dev->config.configuration,
                                    &dev->config_string_index);
        if (status != NYAUSB_OK) {
            return status;
        }
    }
    return NYAUSB_OK;
}

static void build_device_descriptor(nyausb_device_t *dev, uint8_t mfg_idx,
                                    uint8_t prod_idx, uint8_t serial_idx)
{
    uint8_t *d = dev->device_desc;

    d[0] = 18u;
    d[1] = NYAUSB_DESC_DEVICE;
    d[2] = 0x00u; /* bcdUSB 2.00 */
    d[3] = 0x02u;
    d[4] = dev->config.device_class;
    d[5] = dev->config.device_subclass;
    d[6] = dev->config.device_protocol;
    d[7] = dev->ep0_max_packet;
    d[8] = (uint8_t)(dev->config.vid & 0xFFu);
    d[9] = (uint8_t)(dev->config.vid >> 8);
    d[10] = (uint8_t)(dev->config.pid & 0xFFu);
    d[11] = (uint8_t)(dev->config.pid >> 8);
    d[12] = (uint8_t)(dev->config.bcd_device & 0xFFu);
    d[13] = (uint8_t)(dev->config.bcd_device >> 8);
    d[14] = mfg_idx;
    d[15] = prod_idx;
    d[16] = serial_idx;
    d[17] = 1u; /* bNumConfigurations */
}

nyausb_status_t nyausb__build_descriptors(nyausb_device_t *dev)
{
    nyausb_desc_builder_t *b;
    uint8_t *cfg;
    uint8_t mfg_idx;
    uint8_t prod_idx;
    uint8_t serial_idx;
    uint16_t next_if = 0u;
    uint16_t i;
    uint16_t offset;
    nyausb_status_t status;

    status = register_device_strings(dev, &mfg_idx, &prod_idx, &serial_idx);
    if (status != NYAUSB_OK) {
        return status;
    }
    if ((dev->config.attributes & NYAUSB_CONFIG_ATTR_REMOTE_WAKEUP) != 0u &&
        (dev->backend_caps & NYAUSB_BACKEND_CAP_REMOTE_WAKEUP) == 0u) {
        return NYAUSB_ERR_UNSUPPORTED;
    }

    b = &dev->builder;
    memset(b, 0, sizeof(*b));
    b->device = dev;
    b->phase = NYAUSB_BUILDER_DECLARE;

    /* Phase 1: claim interfaces and IADs. */
    for (i = 0u; i < dev->function_count; i++) {
        nyausb_function_t *fn = dev->functions[i];

        if (fn == NULL || fn->ops == NULL || fn->ops->declare == NULL ||
            fn->ops->describe == NULL) {
            return NYAUSB_ERR_INVALID;
        }
        fn->device = dev;
        fn->index = (uint8_t)i;
        fn->first_interface = 0u;
        fn->interface_count = 0u;
        fn->has_iad = 0u;
        fn->declared = 0u;

        b->function = fn;
        b->phase = NYAUSB_BUILDER_DECLARE;
        status = fn->ops->declare(fn, b);
        if (status != NYAUSB_OK) {
            return status;
        }
        if (fn->declared == 0u) {
            return NYAUSB_ERR_INVALID;
        }
        if ((uint32_t)next_if + (uint32_t)fn->interface_count >
            (uint32_t)NYAUSB_MAX_INTERFACES) {
            return NYAUSB_ERR_NO_MEMORY;
        }
        fn->first_interface = (uint8_t)next_if;
        next_if = (uint16_t)(next_if + fn->interface_count);
    }
    if (next_if == 0u || next_if > 255u) {
        return NYAUSB_ERR_INVALID;
    }
    dev->total_interfaces = (uint8_t)next_if;

    /* Phase 2: configuration header, IADs, functions. */
    cfg = dev->config_desc;
    b->length = 0u;
    b->phase = NYAUSB_BUILDER_EMIT;
    b->function = NULL;
    b->current_if_valid = 0u;
    b->current_if_ep_count = 0u;
    b->has_last_if = 0u;

    cfg[0] = 9u;
    cfg[1] = NYAUSB_DESC_CONFIGURATION;
    cfg[2] = 0u; /* wTotalLength, patched at the end */
    cfg[3] = 0u;
    cfg[4] = dev->total_interfaces;
    cfg[5] = 1u; /* bConfigurationValue */
    cfg[6] = dev->config_string_index;
    cfg[7] = (uint8_t)((dev->config.attributes & 0x7Fu) | 0x80u);
    cfg[8] = dev->config.max_power;
    b->length = 9u;

    for (i = 0u; i < dev->function_count; i++) {
        nyausb_function_t *fn = dev->functions[i];

        if (fn->has_iad == 0u) {
            continue;
        }
        offset = b->length;
        if ((uint32_t)offset + 8u > (uint32_t)NYAUSB_CONFIG_DESC_MAX) {
            return NYAUSB_ERR_FULL;
        }
        cfg[offset + 0u] = 8u;
        cfg[offset + 1u] = 0x0Bu; /* IAD */
        cfg[offset + 2u] = fn->first_interface;
        cfg[offset + 3u] = fn->interface_count;
        cfg[offset + 4u] = fn->iad_class;
        cfg[offset + 5u] = fn->iad_subclass;
        cfg[offset + 6u] = fn->iad_protocol;
        cfg[offset + 7u] = 0u; /* iFunction */
        b->length = (uint16_t)(offset + 8u);
    }

    for (i = 0u; i < dev->function_count; i++) {
        nyausb_function_t *fn = dev->functions[i];
        uint8_t iface_offset;

        b->function = fn;
        b->phase = NYAUSB_BUILDER_EMIT;
        b->current_if_valid = 0u;
        b->current_if_ep_count = 0u;
        b->has_last_if = 0u;

        status = fn->ops->describe(fn, b);
        if (status != NYAUSB_OK) {
            return status;
        }
        b->current_if_valid = 0u;
        for (iface_offset = 0u; iface_offset < fn->interface_count;
             iface_offset++) {
            uint8_t iface = (uint8_t)(fn->first_interface + iface_offset);
            if (!nyausb__find_interface(cfg, b->length, iface, 0u)) {
                return NYAUSB_ERR_INVALID;
            }
        }
    }

    if (b->length < 9u) {
        return NYAUSB_ERR_INVALID;
    }
    cfg[2] = (uint8_t)(b->length & 0xFFu);
    cfg[3] = (uint8_t)(b->length >> 8);
    dev->config_desc_len = b->length;

    b->phase = NYAUSB_BUILDER_IDLE;
    b->function = NULL;
    build_device_descriptor(dev, mfg_idx, prod_idx, serial_idx);
    return NYAUSB_OK;
}

const uint8_t *nyausb__device_descriptor(const nyausb_device_t *dev)
{
    return (dev != NULL) ? dev->device_desc : NULL;
}

const uint8_t *nyausb__config_descriptor(const nyausb_device_t *dev,
                                         uint16_t *len)
{
    if (dev == NULL) {
        return NULL;
    }
    if (len != NULL) {
        *len = dev->config_desc_len;
    }
    return dev->config_desc;
}
