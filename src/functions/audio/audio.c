/* nyausb - portable USB Audio Class 1.0 (UAC1) function. */
#include <stddef.h>
#include <string.h>

#include "nyausb/audio.h"

#define UAC_CS_INTERFACE 0x24u
#define UAC_CS_ENDPOINT 0x25u
#define UAC_HEADER 0x01u
#define UAC_INPUT_TERMINAL 0x02u
#define UAC_OUTPUT_TERMINAL 0x03u
#define UAC_FEATURE_UNIT 0x06u
#define UAC_AS_GENERAL 0x01u
#define UAC_FORMAT_TYPE 0x02u

#define UAC_TERMINAL_USB_STREAMING 0x0101u
#define UAC_TERMINAL_SPEAKER 0x0301u
#define UAC_TERMINAL_MICROPHONE 0x0201u

#define UAC_FU_PLAYBACK 2u
#define UAC_FU_CAPTURE 5u

#define AUDIO_CTL_NONE 0u
#define AUDIO_CTL_SAMPLE 1u
#define AUDIO_CTL_MUTE 2u
#define AUDIO_CTL_VOLUME 3u

static uint8_t audio_channel_config(uint8_t channels)
{
    return (channels == 1u) ? 0x00u : 0x03u;
}

static uint16_t audio_feature_desc(uint8_t *p, uint8_t id, uint8_t source,
                                   uint8_t channels)
{
    uint16_t len = (uint16_t)(7u + (uint16_t)channels + 1u);
    uint8_t i;

    p[0] = (uint8_t)len;
    p[1] = UAC_CS_INTERFACE;
    p[2] = UAC_FEATURE_UNIT;
    p[3] = id;
    p[4] = source;
    p[5] = 1u;    /* bControlSize */
    p[6] = 0x03u; /* master: mute + volume */
    for (i = 0u; i < channels; i++) {
        p[7u + i] = 0x00u;
    }
    p[7u + channels] = 0x00u; /* iFeature */
    return len;
}

static void audio_input_terminal_desc(uint8_t *p, uint8_t id,
                                      uint16_t terminal_type,
                                      uint8_t channels)
{
    uint16_t chcfg = audio_channel_config(channels);

    p[0] = 12u;
    p[1] = UAC_CS_INTERFACE;
    p[2] = UAC_INPUT_TERMINAL;
    p[3] = id;
    p[4] = (uint8_t)(terminal_type & 0xFFu);
    p[5] = (uint8_t)(terminal_type >> 8);
    p[6] = 0u; /* bAssocTerminal */
    p[7] = channels;
    p[8] = (uint8_t)(chcfg & 0xFFu);
    p[9] = (uint8_t)(chcfg >> 8);
    p[10] = 0u; /* iChannelNames */
    p[11] = 0u; /* iTerminal */
}

static void audio_output_terminal_desc(uint8_t *p, uint8_t id,
                                       uint16_t terminal_type, uint8_t source)
{
    p[0] = 9u;
    p[1] = UAC_CS_INTERFACE;
    p[2] = UAC_OUTPUT_TERMINAL;
    p[3] = id;
    p[4] = (uint8_t)(terminal_type & 0xFFu);
    p[5] = (uint8_t)(terminal_type >> 8);
    p[6] = 0u; /* bAssocTerminal */
    p[7] = source;
    p[8] = 0u; /* iTerminal */
}

static nyausb_status_t audio_validate(const nyausb_audio_t *audio)
{
    if (audio->play_enabled == 0u && audio->cap_enabled == 0u) {
        return NYAUSB_ERR_INVALID;
    }
    if (audio->sample_rate != 44100u && audio->sample_rate != 48000u) {
        return NYAUSB_ERR_INVALID;
    }
    if (audio->play_enabled != 0u) {
        if (audio->play_channels < 1u || audio->play_channels > 2u ||
            audio->play_max_packet == 0u ||
            audio->play_max_packet > (uint16_t)NYAUSB_AUDIO_MAX_PACKET) {
            return NYAUSB_ERR_INVALID;
        }
    }
    if (audio->cap_enabled != 0u) {
        if (audio->cap_channels < 1u || audio->cap_channels > 2u ||
            audio->cap_max_packet == 0u ||
            audio->cap_max_packet > (uint16_t)NYAUSB_AUDIO_MAX_PACKET) {
            return NYAUSB_ERR_INVALID;
        }
    }
    return NYAUSB_OK;
}

static nyausb_status_t audio_declare(nyausb_function_t *fn,
                                     nyausb_desc_builder_t *builder)
{
    nyausb_audio_t *audio = (nyausb_audio_t *)fn->ctx;
    uint8_t count = 1u;
    nyausb_status_t status;

    status = audio_validate(audio);
    if (status != NYAUSB_OK) {
        return status;
    }
    if (audio->play_enabled != 0u) {
        count++;
    }
    if (audio->cap_enabled != 0u) {
        count++;
    }
    status = nyausb_desc_declare(builder, count, NULL);
    if (status != NYAUSB_OK) {
        return status;
    }
    audio->interface_string_index = 0u;
    audio->playback_string_index = 0u;
    audio->capture_string_index = 0u;
    if (audio->config.interface_string.size > 0u) {
        status = nyausb_desc_add_string(builder, &audio->config.interface_string,
                                        &audio->interface_string_index);
        if (status != NYAUSB_OK) {
            return status;
        }
    }
    if (audio->play_enabled != 0u && audio->config.playback_string.size > 0u) {
        status = nyausb_desc_add_string(builder, &audio->config.playback_string,
                                        &audio->playback_string_index);
        if (status != NYAUSB_OK) {
            return status;
        }
    }
    if (audio->cap_enabled != 0u && audio->config.capture_string.size > 0u) {
        status = nyausb_desc_add_string(builder, &audio->config.capture_string,
                                        &audio->capture_string_index);
        if (status != NYAUSB_OK) {
            return status;
        }
    }
    return NYAUSB_OK;
}

static nyausb_status_t audio_describe_as(nyausb_desc_builder_t *builder,
                                         nyausb_audio_t *audio, bool playback)
{
    uint8_t iface = playback ? audio->play_if : audio->cap_if;
    uint8_t str = playback ? audio->playback_string_index
                           : audio->capture_string_index;
    uint8_t channels = playback ? audio->play_channels : audio->cap_channels;
    uint16_t mps = playback ? audio->play_max_packet : audio->cap_max_packet;
    uint8_t term_link = playback ? 1u : 6u;
    nyausb_ep_spec_t spec;
    nyausb_status_t status;
    uint8_t d[16];

    /* Alternate setting 0: zero-bandwidth. */
    status = nyausb_desc_interface(builder, iface, 0u,
                                   NYAUSB_AUDIO_CLASS,
                                   NYAUSB_AUDIO_SUBCLASS_STREAMING, 0u, str);
    if (status != NYAUSB_OK) {
        return status;
    }
    /* Alternate setting 1: active streaming. */
    status = nyausb_desc_interface(builder, iface, 1u,
                                   NYAUSB_AUDIO_CLASS,
                                   NYAUSB_AUDIO_SUBCLASS_STREAMING, 0u, 0u);
    if (status != NYAUSB_OK) {
        return status;
    }
    /* AS General descriptor. */
    d[0] = 7u;
    d[1] = UAC_CS_INTERFACE;
    d[2] = UAC_AS_GENERAL;
    d[3] = term_link;
    d[4] = 1u; /* bDelay */
    d[5] = 0x01u; /* wFormatTag = PCM */
    d[6] = 0x00u;
    status = nyausb_desc_raw_ram(builder, d, 7u);
    if (status != NYAUSB_OK) {
        return status;
    }
    /* Type I PCM format descriptor. */
    d[0] = 11u;
    d[1] = UAC_CS_INTERFACE;
    d[2] = UAC_FORMAT_TYPE;
    d[3] = 0x01u; /* bFormatType = FORMAT_TYPE_I */
    d[4] = channels;
    d[5] = 2u;  /* bSubframeSize */
    d[6] = 16u; /* bBitResolution */
    d[7] = 1u;  /* bSamFreqType = discrete */
    d[8] = (uint8_t)(audio->sample_rate & 0xFFu);
    d[9] = (uint8_t)((audio->sample_rate >> 8) & 0xFFu);
    d[10] = (uint8_t)((audio->sample_rate >> 16) & 0xFFu);
    status = nyausb_desc_raw_ram(builder, d, 11u);
    if (status != NYAUSB_OK) {
        return status;
    }

    memset(&spec, 0, sizeof(spec));
    spec.type = NYAUSB_EP_TYPE_ISO;
    spec.direction = playback ? NYAUSB_EP_DIR_OUT : NYAUSB_EP_DIR_IN;
    spec.max_packet = mps;
    spec.interval = 1u;
    /* Isochronous, synchronous, data (UAC1 fixed-rate PCM). */
    spec.attributes = 0x0Du;
    status = nyausb_desc_endpoint(builder, &spec,
                                  playback ? &audio->play_ep : &audio->cap_ep);
    if (status != NYAUSB_OK) {
        return status;
    }
    /* Class-specific ISO endpoint descriptor: sampling frequency control. */
    d[0] = 7u;
    d[1] = UAC_CS_ENDPOINT;
    d[2] = 0x01u; /* GENERAL */
    d[3] = 0x01u; /* bmAttributes: sampling frequency control */
    d[4] = 0u;    /* bLockDelayUnits */
    d[5] = 0u;
    d[6] = 0u;
    return nyausb_desc_raw_ram(builder, d, 7u);
}

static nyausb_status_t audio_describe(nyausb_function_t *fn,
                                      nyausb_desc_builder_t *builder)
{
    nyausb_audio_t *audio = (nyausb_audio_t *)fn->ctx;
    nyausb_status_t status;
    uint8_t cs[80];
    uint16_t pos = 0u;
    uint16_t total_pos;
    uint8_t n_as = 0u;
    uint8_t hdr_len;

    audio->ac_if = nyausb_function_interface(fn, 0u);
    audio->play_if = 0xFFu;
    audio->cap_if = 0xFFu;
    audio->play_ep = NULL;
    audio->cap_ep = NULL;
    if (audio->ac_if == 0xFFu) {
        return NYAUSB_ERR_INVALID;
    }
    if (audio->play_enabled != 0u) {
        n_as++;
        audio->play_if = nyausb_function_interface(fn, n_as);
        if (audio->play_if == 0xFFu) {
            return NYAUSB_ERR_INVALID;
        }
    }
    if (audio->cap_enabled != 0u) {
        n_as++;
        audio->cap_if = nyausb_function_interface(fn, n_as);
        if (audio->cap_if == 0xFFu) {
            return NYAUSB_ERR_INVALID;
        }
    }

    /* AudioControl standard interface. */
    status = nyausb_desc_interface(builder, audio->ac_if, 0u,
                                   NYAUSB_AUDIO_CLASS,
                                   NYAUSB_AUDIO_SUBCLASS_CONTROL, 0u,
                                   audio->interface_string_index);
    if (status != NYAUSB_OK) {
        return status;
    }
    /* AC class-specific descriptors. */
    hdr_len = (uint8_t)(8u + n_as);
    cs[pos++] = hdr_len;
    cs[pos++] = UAC_CS_INTERFACE;
    cs[pos++] = UAC_HEADER;
    cs[pos++] = 0x00u; /* bcdADC 1.00 */
    cs[pos++] = 0x01u;
    total_pos = pos;
    pos = (uint16_t)(pos + 2u);
    cs[pos++] = n_as;
    if (audio->play_enabled != 0u) {
        cs[pos++] = audio->play_if;
    }
    if (audio->cap_enabled != 0u) {
        cs[pos++] = audio->cap_if;
    }
    if (audio->play_enabled != 0u) {
        /* IT 1 (USB streaming) -> FU 2 -> OT 3 (speaker). */
        audio_input_terminal_desc(&cs[pos], 1u, UAC_TERMINAL_USB_STREAMING,
                                  audio->play_channels);
        pos = (uint16_t)(pos + 12u);
        pos = (uint16_t)(pos + audio_feature_desc(&cs[pos], UAC_FU_PLAYBACK,
                                                  1u, audio->play_channels));
        audio_output_terminal_desc(&cs[pos], 3u, UAC_TERMINAL_SPEAKER,
                                   UAC_FU_PLAYBACK);
        pos = (uint16_t)(pos + 9u);
    }
    if (audio->cap_enabled != 0u) {
        /* IT 4 (microphone) -> FU 5 -> OT 6 (USB streaming). */
        audio_input_terminal_desc(&cs[pos], 4u, UAC_TERMINAL_MICROPHONE,
                                  audio->cap_channels);
        pos = (uint16_t)(pos + 12u);
        pos = (uint16_t)(pos + audio_feature_desc(&cs[pos], UAC_FU_CAPTURE,
                                                  4u, audio->cap_channels));
        audio_output_terminal_desc(&cs[pos], 6u, UAC_TERMINAL_USB_STREAMING,
                                   UAC_FU_CAPTURE);
        pos = (uint16_t)(pos + 9u);
    }
    cs[total_pos] = (uint8_t)(pos & 0xFFu);
    cs[total_pos + 1u] = (uint8_t)(pos >> 8);
    status = nyausb_desc_raw_ram(builder, cs, pos);
    if (status != NYAUSB_OK) {
        return status;
    }

    if (audio->play_enabled != 0u) {
        status = audio_describe_as(builder, audio, true);
        if (status != NYAUSB_OK) {
            return status;
        }
    }
    if (audio->cap_enabled != 0u) {
        status = audio_describe_as(builder, audio, false);
        if (status != NYAUSB_OK) {
            return status;
        }
    }
    return NYAUSB_OK;
}

/* ------------------------------------------------------------------------- */
/* Streaming                                                                 */
/* ------------------------------------------------------------------------- */

static nyausb_status_t audio_arm_play(nyausb_audio_t *audio)
{
    nyausb_status_t status;

    if (audio->play_active == 0u || audio->play_ep == NULL ||
        audio->play_armed != 0u) {
        return NYAUSB_OK;
    }
    status = nyausb_ep_read(audio->play_ep, audio->play_buf,
                            audio->play_max_packet, 0u);
    if (status == NYAUSB_OK) {
        audio->play_armed = 1u;
    }
    return status;
}

static nyausb_status_t audio_arm_capture(nyausb_audio_t *audio)
{
    nyausb_status_t status;
    uint16_t got = 0u;

    if (audio->cap_active == 0u || audio->cap_ep == NULL ||
        audio->cap_armed != 0u) {
        return NYAUSB_OK;
    }
    if (audio->callbacks.capture != NULL) {
        got = audio->callbacks.capture(audio, audio->user, audio->cap_buf,
                                       audio->cap_max_packet);
    }
    if (got > audio->cap_max_packet) {
        got = audio->cap_max_packet;
    }
    if (got < audio->cap_max_packet) {
        memset(audio->cap_buf + got, 0,
               (size_t)(audio->cap_max_packet - got));
    }
    status = nyausb_ep_write(audio->cap_ep, audio->cap_buf,
                             audio->cap_max_packet, 0u);
    if (status == NYAUSB_OK) {
        audio->cap_armed = 1u;
    }
    return status;
}

static nyausb_status_t audio_configured(nyausb_function_t *fn, bool configured)
{
    nyausb_audio_t *audio = (nyausb_audio_t *)fn->ctx;

    audio->play_active = 0u;
    audio->cap_active = 0u;
    audio->play_armed = 0u;
    audio->cap_armed = 0u;
    audio->ctl_pending = AUDIO_CTL_NONE;
    audio->ctl_path = 0u;
    (void)configured;
    return NYAUSB_OK;
}

static nyausb_status_t audio_set_interface(nyausb_function_t *fn,
                                           uint8_t iface, uint8_t alt)
{
    nyausb_audio_t *audio = (nyausb_audio_t *)fn->ctx;

    if (iface == audio->ac_if) {
        return (alt == 0u) ? NYAUSB_OK : NYAUSB_ERR_INVALID;
    }
    if (audio->play_enabled != 0u && iface == audio->play_if) {
        if (alt > 1u) {
            return NYAUSB_ERR_INVALID;
        }
        if (alt == 1u) {
            audio->play_active = 1u;
            audio->play_armed = 0u;
            return audio_arm_play(audio);
        }
        audio->play_active = 0u;
        audio->play_armed = 0u;
        return NYAUSB_OK;
    }
    if (audio->cap_enabled != 0u && iface == audio->cap_if) {
        if (alt > 1u) {
            return NYAUSB_ERR_INVALID;
        }
        if (alt == 1u) {
            audio->cap_active = 1u;
            audio->cap_armed = 0u;
            return audio_arm_capture(audio);
        }
        audio->cap_active = 0u;
        audio->cap_armed = 0u;
        return NYAUSB_OK;
    }
    return NYAUSB_ERR_INVALID;
}

static void audio_ep_complete(nyausb_function_t *fn, nyausb_ep_t *ep,
                              nyausb_status_t status, uint16_t transferred)
{
    nyausb_audio_t *audio = (nyausb_audio_t *)fn->ctx;

    if (ep == audio->play_ep) {
        audio->play_armed = 0u;
        if (status == NYAUSB_XFER_OK && transferred > 0u &&
            audio->callbacks.playback != NULL) {
            audio->callbacks.playback(audio, audio->user, audio->play_buf,
                                      transferred);
        }
        if (audio->play_active != 0u && status != NYAUSB_XFER_STALL) {
            (void)audio_arm_play(audio);
        }
    } else if (ep == audio->cap_ep) {
        audio->cap_armed = 0u;
        if (audio->cap_active != 0u && status != NYAUSB_XFER_STALL) {
            (void)audio_arm_capture(audio);
        }
    }
}

static void audio_ep_halt(nyausb_function_t *fn, nyausb_ep_t *ep, bool halted)
{
    nyausb_audio_t *audio = (nyausb_audio_t *)fn->ctx;

    if (ep == audio->play_ep) {
        if (halted) {
            audio->play_armed = 0u;
        } else if (audio->play_active != 0u) {
            (void)audio_arm_play(audio);
        }
    } else if (ep == audio->cap_ep) {
        if (halted) {
            audio->cap_armed = 0u;
        } else if (audio->cap_active != 0u) {
            (void)audio_arm_capture(audio);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Class-specific control requests                                           */
/* ------------------------------------------------------------------------- */

static uint8_t audio_ep_path(const nyausb_audio_t *audio, uint8_t addr)
{
    if (audio->play_enabled != 0u && audio->play_ep != NULL &&
        nyausb_ep_address(audio->play_ep) == addr) {
        return 0u;
    }
    if (audio->cap_enabled != 0u && audio->cap_ep != NULL &&
        nyausb_ep_address(audio->cap_ep) == addr) {
        return 1u;
    }
    return 0xFFu;
}

static uint8_t audio_fu_path(const nyausb_audio_t *audio, uint8_t unit)
{
    if (unit == UAC_FU_PLAYBACK && audio->play_enabled != 0u) {
        return 0u;
    }
    if (unit == UAC_FU_CAPTURE && audio->cap_enabled != 0u) {
        return 1u;
    }
    return 0xFFu;
}

static nyausb_status_t audio_reply_sample(nyausb_audio_t *audio,
                                          nyausb_control_t *ctl)
{
    audio->ctl_buf[0] = (uint8_t)(audio->sample_rate & 0xFFu);
    audio->ctl_buf[1] = (uint8_t)((audio->sample_rate >> 8) & 0xFFu);
    audio->ctl_buf[2] = (uint8_t)((audio->sample_rate >> 16) & 0xFFu);
    return nyausb_ctl_reply_ram(ctl, audio->ctl_buf, 3u);
}

static nyausb_status_t audio_reply_volume(nyausb_audio_t *audio,
                                          nyausb_control_t *ctl,
                                          uint16_t raw)
{
    audio->ctl_buf[0] = (uint8_t)(raw & 0xFFu);
    audio->ctl_buf[1] = (uint8_t)(raw >> 8);
    return nyausb_ctl_reply_ram(ctl, audio->ctl_buf, 2u);
}

static nyausb_status_t audio_control(nyausb_function_t *fn,
                                     nyausb_control_t *ctl)
{
    nyausb_audio_t *audio = (nyausb_audio_t *)fn->ctx;
    const nyausb_setup_t *s = &ctl->setup;
    uint8_t type = (uint8_t)(s->bmRequestType & NYAUSB_REQ_TYPE_MASK);
    uint8_t recip = (uint8_t)(s->bmRequestType & NYAUSB_REQ_RECIP_MASK);
    uint8_t req = s->bRequest;
    uint8_t cs = (uint8_t)(s->wValue >> 8);
    uint8_t channel = (uint8_t)(s->wValue & 0xFFu);
    bool in = nyausb_ctl_is_in(ctl);

    if (type != NYAUSB_REQ_TYPE_CLASS) {
        return NYAUSB_ERR_INVALID;
    }

    if (recip == NYAUSB_REQ_RECIP_ENDPOINT) {
        uint8_t path;
        if ((s->wIndex & 0xFF00u) != 0u ||
            cs != NYAUSB_AUDIO_CS_SAM_FREQ || channel != 0u) {
            return NYAUSB_ERR_INVALID;
        }
        path = audio_ep_path(audio, (uint8_t)(s->wIndex & 0xFFu));
        if (path == 0xFFu) {
            return NYAUSB_ERR_INVALID;
        }
        if (req == NYAUSB_AUDIO_REQ_SET_CUR) {
            if (in || s->wLength != 3u) {
                return NYAUSB_ERR_INVALID;
            }
            audio->ctl_pending = AUDIO_CTL_SAMPLE;
            audio->ctl_path = path;
            return nyausb_ctl_receive(ctl, audio->ctl_buf, 3u);
        }
        if (req == NYAUSB_AUDIO_REQ_GET_CUR ||
            req == NYAUSB_AUDIO_REQ_GET_MIN ||
            req == NYAUSB_AUDIO_REQ_GET_MAX ||
            req == NYAUSB_AUDIO_REQ_GET_RES) {
            if (!in) {
                return NYAUSB_ERR_INVALID;
            }
            return audio_reply_sample(audio, ctl);
        }
        return NYAUSB_ERR_INVALID;
    }

    if (recip == NYAUSB_REQ_RECIP_INTERFACE) {
        uint8_t unit = (uint8_t)(s->wIndex >> 8);
        uint8_t path;
        if ((uint8_t)(s->wIndex & 0xFFu) != audio->ac_if) {
            return NYAUSB_ERR_INVALID;
        }
        path = audio_fu_path(audio, unit);
        if (path == 0xFFu || channel != 0u) {
            return NYAUSB_ERR_INVALID;
        }
        if (cs == NYAUSB_AUDIO_CS_MUTE) {
            if (req == NYAUSB_AUDIO_REQ_GET_CUR && in) {
                audio->ctl_buf[0] = (path == 0u) ? audio->play_mute
                                                 : audio->cap_mute;
                return nyausb_ctl_reply_ram(ctl, audio->ctl_buf, 1u);
            }
            if (req == NYAUSB_AUDIO_REQ_SET_CUR && !in && s->wLength == 1u) {
                audio->ctl_pending = AUDIO_CTL_MUTE;
                audio->ctl_path = path;
                return nyausb_ctl_receive(ctl, audio->ctl_buf, 1u);
            }
            return NYAUSB_ERR_INVALID;
        }
        if (cs == NYAUSB_AUDIO_CS_VOLUME) {
            if (req == NYAUSB_AUDIO_REQ_GET_CUR && in) {
                int16_t vol = (path == 0u) ? audio->play_volume
                                           : audio->cap_volume;
                return audio_reply_volume(audio, ctl, (uint16_t)vol);
            }
            if (req == NYAUSB_AUDIO_REQ_GET_MIN && in) {
                return audio_reply_volume(audio, ctl, 0x8100u); /* -127 dB */
            }
            if (req == NYAUSB_AUDIO_REQ_GET_MAX && in) {
                return audio_reply_volume(audio, ctl, 0x7F00u); /* +127 dB */
            }
            if (req == NYAUSB_AUDIO_REQ_GET_RES && in) {
                return audio_reply_volume(audio, ctl, 0x0100u); /* 1 dB */
            }
            if (req == NYAUSB_AUDIO_REQ_SET_CUR && !in && s->wLength == 2u) {
                audio->ctl_pending = AUDIO_CTL_VOLUME;
                audio->ctl_path = path;
                return nyausb_ctl_receive(ctl, audio->ctl_buf, 2u);
            }
            return NYAUSB_ERR_INVALID;
        }
    }
    return NYAUSB_ERR_INVALID;
}

static void audio_notify_control(nyausb_audio_t *audio, uint8_t path)
{
    if (audio->callbacks.control_changed != NULL) {
        audio->callbacks.control_changed(
            audio, audio->user, (path != 0u),
            (path != 0u) ? audio->cap_mute : audio->play_mute,
            (path != 0u) ? audio->cap_volume : audio->play_volume);
    }
}

static nyausb_status_t audio_control_data(nyausb_function_t *fn,
                                          nyausb_control_t *ctl,
                                          const uint8_t *data, uint16_t len)
{
    nyausb_audio_t *audio = (nyausb_audio_t *)fn->ctx;
    uint8_t kind = audio->ctl_pending;
    uint8_t path = audio->ctl_path;
    (void)ctl;

    audio->ctl_pending = AUDIO_CTL_NONE;
    if (kind == AUDIO_CTL_NONE || data == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (kind == AUDIO_CTL_SAMPLE) {
        uint32_t rate;
        if (len != 3u) {
            return NYAUSB_ERR_INVALID;
        }
        rate = (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
               ((uint32_t)data[2] << 16);
        return (rate == audio->sample_rate) ? NYAUSB_OK : NYAUSB_ERR_INVALID;
    }
    if (kind == AUDIO_CTL_MUTE) {
        uint8_t mute;
        if (len != 1u) {
            return NYAUSB_ERR_INVALID;
        }
        mute = (data[0] != 0u) ? 1u : 0u;
        if (path == 0u) {
            audio->play_mute = mute;
        } else {
            audio->cap_mute = mute;
        }
        audio_notify_control(audio, path);
        return NYAUSB_OK;
    }
    if (kind == AUDIO_CTL_VOLUME) {
        uint16_t raw;
        int16_t vol;
        if (len != 2u) {
            return NYAUSB_ERR_INVALID;
        }
        raw = (uint16_t)data[0] | (uint16_t)((uint16_t)data[1] << 8);
        vol = (raw >= 0x8000u) ? (int16_t)((int32_t)raw - 65536)
                               : (int16_t)raw;
        if (path == 0u) {
            audio->play_volume = vol;
        } else {
            audio->cap_volume = vol;
        }
        audio_notify_control(audio, path);
        return NYAUSB_OK;
    }
    return NYAUSB_ERR_INVALID;
}

static const nyausb_function_ops_t audio_ops = {
    audio_declare, audio_describe, audio_control, audio_control_data,
    audio_configured, audio_set_interface, audio_ep_complete, audio_ep_halt,
    NULL, NULL, NULL
};

void nyausb_audio_config_defaults(nyausb_audio_config_t *config)
{
    if (config == NULL) {
        return;
    }
    memset(config, 0, sizeof(*config));
    config->playback = 1u;
    config->capture = 1u;
    config->playback_channels = 2u;
    config->capture_channels = 2u;
    config->sample_rate = 48000u;
}

void nyausb_audio_init(nyausb_audio_t *audio, void *user,
                       const nyausb_audio_config_t *config,
                       const nyausb_audio_callbacks_t *callbacks)
{
    uint32_t frames_per_ms;

    if (audio == NULL) {
        return;
    }
    memset(audio, 0, sizeof(*audio));
    audio->function.ops = &audio_ops;
    audio->function.ctx = audio;
    audio->user = user;
    if (config != NULL) {
        audio->config = *config;
    } else {
        nyausb_audio_config_defaults(&audio->config);
    }
    if (callbacks != NULL) {
        audio->callbacks = *callbacks;
    }
    audio->play_enabled = (audio->config.playback != 0u) ? 1u : 0u;
    audio->cap_enabled = (audio->config.capture != 0u) ? 1u : 0u;
    audio->play_channels = audio->config.playback_channels;
    audio->cap_channels = audio->config.capture_channels;
    audio->sample_rate = (audio->config.sample_rate != 0u) ?
                         audio->config.sample_rate : 48000u;
    frames_per_ms = (audio->sample_rate + 999u) / 1000u;
    if (audio->play_channels >= 1u && audio->play_channels <= 2u &&
        frames_per_ms <= 65535u) {
        uint32_t mps = frames_per_ms * (uint32_t)audio->play_channels * 2u;
        audio->play_max_packet = (mps <= 0xFFFFu) ? (uint16_t)mps : 0xFFFFu;
    }
    if (audio->cap_channels >= 1u && audio->cap_channels <= 2u &&
        frames_per_ms <= 65535u) {
        uint32_t mps = frames_per_ms * (uint32_t)audio->cap_channels * 2u;
        audio->cap_max_packet = (mps <= 0xFFFFu) ? (uint16_t)mps : 0xFFFFu;
    }
    audio->play_if = 0xFFu;
    audio->cap_if = 0xFFu;
}

bool nyausb_audio_playback_active(const nyausb_audio_t *audio)
{
    return audio != NULL && audio->play_active != 0u;
}

bool nyausb_audio_capture_active(const nyausb_audio_t *audio)
{
    return audio != NULL && audio->cap_active != 0u;
}
