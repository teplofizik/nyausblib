/* nyausb - portable USB MIDI 1.0 function (MIDI Streaming, bulk). */
#include <stddef.h>
#include <string.h>
#include "nyausb/midi.h"

static const uint8_t midi_ms_header[9] = {
    9u, 0x24u, 0x01u, 0x00u, 0x01u, 0x22u, 0x00u, 0x01u, 0x01u
};
static const uint8_t midi_in_jack[6] = {
    6u, 0x24u, 0x02u, 0x01u, 0x01u, 0x00u
};
static const uint8_t midi_out_jack[9] = {
    9u, 0x24u, 0x03u, 0x01u, 0x02u, 0x01u, 0x01u, 0x01u, 0x00u
};
static const uint8_t midi_ep_out_cs[5] = { 5u, 0x25u, 0x01u, 0x01u, 0x01u };
static const uint8_t midi_ep_in_cs[5] = { 5u, 0x25u, 0x01u, 0x01u, 0x02u };

static void midi_arm_out(nyausb_midi_t *midi)
{
    if (midi->active == 0u || midi->ep_out == NULL) {
        return;
    }
    if (nyausb_ep_read(midi->ep_out, midi->out_buf,
                       (uint16_t)sizeof(midi->out_buf), 0u) == NYAUSB_OK) {
        midi->out_busy = 1u;
    }
}

static nyausb_status_t midi_declare(nyausb_function_t *fn,
                                    nyausb_desc_builder_t *builder)
{
    nyausb_midi_t *midi = (nyausb_midi_t *)fn->ctx;
    nyausb_status_t status = nyausb_desc_declare(builder, 1u, NULL);
    if (status != NYAUSB_OK) {
        return status;
    }
    if (midi->config.interface_string.size > 0u) {
        return nyausb_desc_add_string(builder, &midi->config.interface_string,
                                      &midi->interface_string_index);
    }
    midi->interface_string_index = 0u;
    return NYAUSB_OK;
}

static nyausb_status_t midi_describe(nyausb_function_t *fn,
                                     nyausb_desc_builder_t *builder)
{
    nyausb_midi_t *midi = (nyausb_midi_t *)fn->ctx;
    nyausb_ep_spec_t spec;
    nyausb_status_t status;
    uint8_t iface = nyausb_function_interface(fn, 0u);

    if (iface == 0xFFu) {
        return NYAUSB_ERR_INVALID;
    }
    midi->interface = iface;
    midi->ep_in = NULL;
    midi->ep_out = NULL;
    status = nyausb_desc_interface(builder, iface, 0u, NYAUSB_MIDI_CLASS,
                                   NYAUSB_MIDI_SUBCLASS, NYAUSB_MIDI_PROTOCOL,
                                   midi->interface_string_index);
    if (status == NYAUSB_OK) {
        status = nyausb_desc_raw_ram(builder, midi_ms_header, 9u);
    }
    if (status == NYAUSB_OK) {
        status = nyausb_desc_raw_ram(builder, midi_in_jack, 6u);
    }
    if (status == NYAUSB_OK) {
        status = nyausb_desc_raw_ram(builder, midi_out_jack, 9u);
    }
    if (status != NYAUSB_OK) {
        return status;
    }
    spec.type = NYAUSB_EP_TYPE_BULK;
    spec.interval = 0u;
    spec.max_packet = (uint16_t)NYAUSB_MIDI_PACKET_SIZE;
    spec.direction = NYAUSB_EP_DIR_OUT;
    status = nyausb_desc_endpoint(builder, &spec, &midi->ep_out);
    if (status == NYAUSB_OK) {
        status = nyausb_desc_raw_ram(builder, midi_ep_out_cs, 5u);
    }
    if (status != NYAUSB_OK) {
        return status;
    }
    spec.direction = NYAUSB_EP_DIR_IN;
    status = nyausb_desc_endpoint(builder, &spec, &midi->ep_in);
    if (status == NYAUSB_OK) {
        status = nyausb_desc_raw_ram(builder, midi_ep_in_cs, 5u);
    }
    return status;
}

static nyausb_status_t midi_configured(nyausb_function_t *fn, bool configured)
{
    nyausb_midi_t *midi = (nyausb_midi_t *)fn->ctx;
    midi->in_busy = 0u;
    midi->out_busy = 0u;
    midi->active = 0u;
    if (!configured) {
        return NYAUSB_OK;
    }
    if (midi->ep_in == NULL || midi->ep_out == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    midi->active = 1u;
    midi_arm_out(midi);
    return NYAUSB_OK;
}

static void midi_ep_complete(nyausb_function_t *fn, nyausb_ep_t *ep,
                             nyausb_status_t status, uint16_t transferred)
{
    nyausb_midi_t *midi = (nyausb_midi_t *)fn->ctx;
    if (ep == midi->ep_in) {
        midi->in_busy = 0u;
        if (midi->callbacks.in_done != NULL) {
            midi->callbacks.in_done(midi, midi->user, status, transferred);
        }
    } else if (ep == midi->ep_out) {
        midi->out_busy = 0u;
        if (status == NYAUSB_XFER_OK && transferred > 0u &&
            midi->callbacks.out_ready != NULL) {
            midi->callbacks.out_ready(midi, midi->user, midi->out_buf,
                                      transferred);
        }
        if (status != NYAUSB_XFER_STALL) {
            midi_arm_out(midi);
        }
    }
}

static void midi_ep_halt(nyausb_function_t *fn, nyausb_ep_t *ep, bool halted)
{
    nyausb_midi_t *midi = (nyausb_midi_t *)fn->ctx;
    if (halted) {
        if (ep == midi->ep_in) {
            midi->in_busy = 0u;
        } else if (ep == midi->ep_out) {
            midi->out_busy = 0u;
        }
        return;
    }
    if (ep == midi->ep_out) {
        midi_arm_out(midi);
    }
}

static const nyausb_function_ops_t midi_ops = {
    midi_declare, midi_describe, NULL, NULL, midi_configured, NULL,
    midi_ep_complete, midi_ep_halt, NULL, NULL, NULL
};

void nyausb_midi_init(nyausb_midi_t *midi, void *user,
                      const nyausb_midi_config_t *config,
                      const nyausb_midi_callbacks_t *callbacks)
{
    if (midi == NULL) {
        return;
    }
    memset(midi, 0, sizeof(*midi));
    midi->function.ops = &midi_ops;
    midi->function.ctx = midi;
    midi->user = user;
    if (config != NULL) {
        midi->config = *config;
    }
    if (callbacks != NULL) {
        midi->callbacks = *callbacks;
    }
}

nyausb_status_t nyausb_midi_write(nyausb_midi_t *midi, const void *data,
                                  uint16_t len)
{
    nyausb_status_t status;
    if (midi == NULL || data == NULL || len == 0u ||
        len > NYAUSB_MIDI_PACKET_SIZE ||
        (len % NYAUSB_MIDI_EVENT_SIZE) != 0u) {
        return NYAUSB_ERR_INVALID;
    }
    if (midi->active == 0u || midi->ep_in == NULL) {
        return NYAUSB_ERR_STATE;
    }
    if (midi->in_busy != 0u) {
        return NYAUSB_ERR_BUSY;
    }
    memcpy(midi->in_buf, data, len);
    status = nyausb_ep_write(midi->ep_in, midi->in_buf, len, 0u);
    if (status == NYAUSB_OK) {
        midi->in_busy = 1u;
    }
    return status;
}

bool nyausb_midi_is_configured(const nyausb_midi_t *midi)
{
    return midi != NULL && midi->active != 0u;
}

bool nyausb_midi_in_busy(const nyausb_midi_t *midi)
{
    return midi != NULL && midi->in_busy != 0u;
}
