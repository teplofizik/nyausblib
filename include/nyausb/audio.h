/*
 * nyausb - portable USB Audio Class 1.0 (UAC1) function.
 *
 * One AudioControl interface plus optional AudioStreaming interfaces:
 *   playback: host -> device (ISO OUT, speaker)
 *   capture:  device -> host (ISO IN, microphone)
 *
 * PCM format is fixed to 16-bit signed little-endian, 1 or 2 channels, at
 * one host-configurable sample rate (44100 or 48000 Hz).
 */
#ifndef NYAUSB_AUDIO_H
#define NYAUSB_AUDIO_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/config.h"
#include "nyausb/device.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NYAUSB_AUDIO_CLASS 0x01u
#define NYAUSB_AUDIO_SUBCLASS_CONTROL 0x01u
#define NYAUSB_AUDIO_SUBCLASS_STREAMING 0x02u
#define NYAUSB_AUDIO_MAX_CHANNELS 2u

/* UAC1 class-specific request codes. */
#define NYAUSB_AUDIO_REQ_SET_CUR 0x01u
#define NYAUSB_AUDIO_REQ_GET_CUR 0x81u
#define NYAUSB_AUDIO_REQ_GET_MIN 0x82u
#define NYAUSB_AUDIO_REQ_GET_MAX 0x83u
#define NYAUSB_AUDIO_REQ_GET_RES 0x84u

/* UAC1 control selectors. */
#define NYAUSB_AUDIO_CS_SAM_FREQ 0x01u
#define NYAUSB_AUDIO_CS_MUTE 0x01u
#define NYAUSB_AUDIO_CS_VOLUME 0x02u

typedef struct nyausb_audio_config {
    nyausb_rom_t interface_string; /* AudioControl interface string */
    nyausb_rom_t playback_string;  /* playback AS interface string */
    nyausb_rom_t capture_string;   /* capture AS interface string */
    uint8_t playback;              /* non-zero: enable ISO OUT playback path */
    uint8_t capture;               /* non-zero: enable ISO IN capture path */
    uint8_t playback_channels;     /* 1 or 2 */
    uint8_t capture_channels;      /* 1 or 2 */
    uint32_t sample_rate;          /* 44100 or 48000; 0 -> 48000 */
} nyausb_audio_config_t;

typedef struct nyausb_audio nyausb_audio_t;

typedef struct nyausb_audio_callbacks {
    /*
     * One playback packet received from the host: 16-bit signed LE PCM.
     * Data is valid only during the callback.
     */
    void (*playback)(nyausb_audio_t *audio, void *user,
                     const uint8_t *data, uint16_t len);

    /*
     * Fill the next capture packet (16-bit signed LE PCM). Return the number
     * of bytes written (<= max_len); the rest is zero-filled by the function.
     */
    uint16_t (*capture)(nyausb_audio_t *audio, void *user,
                        uint8_t *data, uint16_t max_len);

    /* Optional: mute or volume changed for playback or capture path. */
    void (*control_changed)(nyausb_audio_t *audio, void *user,
                            bool capture_path, uint8_t mute, int16_t volume);
} nyausb_audio_callbacks_t;

struct nyausb_audio {
    nyausb_function_t function;
    void *user;
    nyausb_audio_config_t config;
    nyausb_audio_callbacks_t callbacks;

    uint8_t interface_string_index;
    uint8_t playback_string_index;
    uint8_t capture_string_index;

    uint8_t ac_if;
    uint8_t play_if;
    uint8_t cap_if;

    uint8_t play_enabled;
    uint8_t cap_enabled;
    uint8_t play_channels;
    uint8_t cap_channels;

    uint8_t play_active;
    uint8_t cap_active;
    uint8_t play_armed;
    uint8_t cap_armed;

    uint32_t sample_rate;
    uint16_t play_max_packet;
    uint16_t cap_max_packet;

    uint8_t play_mute;
    uint8_t cap_mute;
    int16_t play_volume;
    int16_t cap_volume;

    uint8_t ctl_pending;
    uint8_t ctl_path;
    uint8_t ctl_buf[4];

    nyausb_ep_t *play_ep;
    nyausb_ep_t *cap_ep;
    uint8_t play_buf[NYAUSB_AUDIO_MAX_PACKET];
    uint8_t cap_buf[NYAUSB_AUDIO_MAX_PACKET];
};

/* Defaults: playback + capture, stereo, 48000 Hz. */
void nyausb_audio_config_defaults(nyausb_audio_config_t *config);

void nyausb_audio_init(nyausb_audio_t *audio, void *user,
                       const nyausb_audio_config_t *config,
                       const nyausb_audio_callbacks_t *callbacks);

bool nyausb_audio_playback_active(const nyausb_audio_t *audio);
bool nyausb_audio_capture_active(const nyausb_audio_t *audio);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_AUDIO_H */
