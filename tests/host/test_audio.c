/* nyausb host tests: USB Audio Class 1.0 (UAC1) function. */
#include <string.h>

#include "nyausb/nyausb.h"
#include "mock_backend.h"
#include "vhost.h"
#include "test_harness.h"

#define RT_STD_DEV_IN ((uint8_t)0x80u)
#define RT_STD_DEV_OUT ((uint8_t)0x00u)
#define RT_STD_IF_OUT ((uint8_t)0x01u)
#define RT_CLASS_EP_OUT ((uint8_t)0x22u)
#define RT_CLASS_EP_IN ((uint8_t)0xA2u)
#define RT_CLASS_IF_OUT ((uint8_t)0x21u)
#define RT_CLASS_IF_IN ((uint8_t)0xA1u)

typedef struct audio_fixture {
    mock_backend_t mock;
    nyausb_device_t dev;
    nyausb_audio_t audio;
    nyausb_function_t *fns[1];
    nyausb_device_config_t cfg;

    uint32_t playback_calls;
    uint8_t last_play[NYAUSB_AUDIO_MAX_PACKET];
    uint16_t last_play_len;

    uint32_t capture_calls;
    uint8_t capture_len;
    uint8_t capture_seed;

    uint32_t control_calls;
    bool last_ctrl_capture;
    uint8_t last_ctrl_mute;
    int16_t last_ctrl_volume;
} audio_fixture_t;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static void cb_playback(nyausb_audio_t *a, void *user,
                        const uint8_t *data, uint16_t len)
{
    audio_fixture_t *f = (audio_fixture_t *)user;
    (void)a;
    f->playback_calls++;
    f->last_play_len = len;
    if (len > (uint16_t)sizeof(f->last_play)) {
        len = (uint16_t)sizeof(f->last_play);
    }
    memcpy(f->last_play, data, len);
}

static uint16_t cb_capture(nyausb_audio_t *a, void *user,
                           uint8_t *data, uint16_t max_len)
{
    audio_fixture_t *f = (audio_fixture_t *)user;
    uint16_t n;
    uint16_t i;
    (void)a;
    f->capture_calls++;
    n = f->capture_len;
    if (n > max_len) {
        n = max_len;
    }
    for (i = 0u; i < n; i++) {
        data[i] = (uint8_t)(f->capture_seed + i);
    }
    f->capture_seed = (uint8_t)(f->capture_seed + n);
    return n;
}

static void cb_control(nyausb_audio_t *a, void *user, bool capture_path,
                       uint8_t mute, int16_t volume)
{
    audio_fixture_t *f = (audio_fixture_t *)user;
    (void)a;
    f->control_calls++;
    f->last_ctrl_capture = capture_path;
    f->last_ctrl_mute = mute;
    f->last_ctrl_volume = volume;
}

static void fixture_init(audio_fixture_t *f)
{
    nyausb_audio_config_t ac;
    nyausb_audio_callbacks_t cb;

    memset(f, 0, sizeof(*f));
    mock_backend_init(&f->mock);
    f->mock.caps |= NYAUSB_BACKEND_CAP_ISO;
    nyausb_audio_config_defaults(&ac);
    ac.interface_string = rom_str("Audio");
    ac.playback_string = rom_str("Speakers");
    ac.capture_string = rom_str("Microphone");
    memset(&cb, 0, sizeof(cb));
    cb.playback = cb_playback;
    cb.capture = cb_capture;
    cb.control_changed = cb_control;
    nyausb_audio_init(&f->audio, f, &ac, &cb);
    f->fns[0] = &f->audio.function;
    memset(&f->cfg, 0, sizeof(f->cfg));
    f->cfg.vid = 0x1209u;
    f->cfg.pid = 0x0007u;
    f->cfg.device_class = 0x00u;
    f->cfg.max_power = 50u;
    f->cfg.manufacturer = rom_str("TestMfg");
    f->cfg.product = rom_str("Audio Test");
    f->cfg.serial = rom_str("AUD42");
    CHECK_EQ(NYAUSB_OK,
             nyausb_init(&f->dev, &f->mock.backend, &f->cfg, f->fns, 1u));
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f->dev, true));
}

static void enumerate(audio_fixture_t *f)
{
    vhost_result_t r;
    vhost_reset(&f->dev, &f->mock);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR, 0x0100u, 0u, 18u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
        NYAUSB_REQ_SET_ADDRESS, 9u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
        NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u, &r));
}

static nyausb_status_t set_alt(audio_fixture_t *f, uint8_t iface, uint8_t alt)
{
    vhost_result_t r;
    return vhost_control(&f->dev, &f->mock, RT_STD_IF_OUT,
        NYAUSB_REQ_SET_INTERFACE, alt, iface, 0u, NULL, 0u, &r);
}

static void test_descriptors(void)
{
    audio_fixture_t f;
    vhost_result_t r;

    fixture_init(&f);
    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL, 0u, &r));
    /* config 9 + AC 9 + AC CS 72 + 2 * AS (alt0 9 + alt1 41) = 190 */
    CHECK_EQ(190u, r.length);
    CHECK_EQ(190u, r.data[2]);
    CHECK_EQ(3u, r.data[4]); /* three interfaces */

    /* AudioControl interface. */
    CHECK_EQ(9u, r.data[9]);
    CHECK_EQ(0u, r.data[11]);
    CHECK_EQ(0u, r.data[13]);
    CHECK_EQ(0x01u, r.data[14]);
    CHECK_EQ(0x01u, r.data[15]);
    CHECK_EQ(4u, r.data[17]);
    CHECK_EQ(10u, r.data[18]); /* AC header length */
    CHECK_EQ(0x24u, r.data[19]);
    CHECK_EQ(0x01u, r.data[20]);
    CHECK_EQ(72u, r.data[23]); /* wTotalLength low */
    CHECK_EQ(0u, r.data[24]);
    CHECK_EQ(2u, r.data[25]); /* bInCollection */
    CHECK_EQ(1u, r.data[26]);
    CHECK_EQ(2u, r.data[27]);

    /* Playback topology: IT 1 -> FU 2 -> OT 3 (speaker). */
    CHECK_EQ(12u, r.data[28]);
    CHECK_EQ(0x01u, r.data[31]);
    CHECK_EQ(0x01u, r.data[32]);
    CHECK_EQ(0x01u, r.data[33]);
    CHECK_EQ(2u, r.data[35]);
    CHECK_EQ(0x03u, r.data[36]);
    CHECK_EQ(10u, r.data[40]);
    CHECK_EQ(0x06u, r.data[42]);
    CHECK_EQ(2u, r.data[43]);
    CHECK_EQ(0x03u, r.data[46]);
    CHECK_EQ(9u, r.data[50]);
    CHECK_EQ(3u, r.data[53]);
    CHECK_EQ(0x01u, r.data[54]);
    CHECK_EQ(0x03u, r.data[55]);
    CHECK_EQ(2u, r.data[57]);

    /* Capture topology: IT 4 (mic) -> FU 5 -> OT 6 (USB). */
    CHECK_EQ(12u, r.data[59]);
    CHECK_EQ(4u, r.data[62]);
    CHECK_EQ(0x01u, r.data[63]);
    CHECK_EQ(0x02u, r.data[64]);
    CHECK_EQ(10u, r.data[71]);
    CHECK_EQ(5u, r.data[74]);
    CHECK_EQ(4u, r.data[75]);
    CHECK_EQ(9u, r.data[81]);
    CHECK_EQ(6u, r.data[84]);
    CHECK_EQ(0x01u, r.data[85]);
    CHECK_EQ(0x01u, r.data[86]);
    CHECK_EQ(5u, r.data[88]);

    /* Playback AS alt 0/1, PCM 48 kHz stereo, ISO OUT 192 bytes. */
    CHECK_EQ(9u, r.data[90]);
    CHECK_EQ(1u, r.data[92]);
    CHECK_EQ(0u, r.data[93]);
    CHECK_EQ(0u, r.data[94]);
    CHECK_EQ(0x01u, r.data[95]);
    CHECK_EQ(0x02u, r.data[96]);
    CHECK_EQ(5u, r.data[98]);
    CHECK_EQ(9u, r.data[99]);
    CHECK_EQ(1u, r.data[101]);
    CHECK_EQ(1u, r.data[102]);
    CHECK_EQ(1u, r.data[103]);
    CHECK_EQ(7u, r.data[108]);
    CHECK_EQ(0x24u, r.data[109]);
    CHECK_EQ(1u, r.data[111]); /* bTerminalLink = IT 1 */
    CHECK_EQ(11u, r.data[115]);
    CHECK_EQ(0x24u, r.data[116]);
    CHECK_EQ(0x02u, r.data[117]);
    CHECK_EQ(2u, r.data[119]);
    CHECK_EQ(2u, r.data[120]);
    CHECK_EQ(16u, r.data[121]);
    CHECK_EQ(1u, r.data[122]);
    CHECK_EQ(0x80u, r.data[123]); /* 48000 = 0x00BB80 */
    CHECK_EQ(0xBBu, r.data[124]);
    CHECK_EQ(0x00u, r.data[125]);
    CHECK_EQ(7u, r.data[126]);
    CHECK_EQ(0x01u, r.data[128]);
    CHECK_EQ(0x0Du, r.data[129]); /* ISO, synchronous, data */
    CHECK_EQ(192u, r.data[130]);
    CHECK_EQ(0u, r.data[131]);
    CHECK_EQ(1u, r.data[132]); /* bInterval */
    CHECK_EQ(7u, r.data[133]);
    CHECK_EQ(0x25u, r.data[134]);
    CHECK_EQ(0x01u, r.data[135]);
    CHECK_EQ(0x01u, r.data[136]);

    /* Capture AS alt 0/1, ISO IN 192 bytes. */
    CHECK_EQ(9u, r.data[140]);
    CHECK_EQ(2u, r.data[142]);
    CHECK_EQ(0x02u, r.data[146]);
    CHECK_EQ(6u, r.data[148]);
    CHECK_EQ(9u, r.data[149]);
    CHECK_EQ(2u, r.data[151]);
    CHECK_EQ(1u, r.data[152]);
    CHECK_EQ(6u, r.data[161]); /* bTerminalLink = OT 6 */
    CHECK_EQ(11u, r.data[165]);
    CHECK_EQ(0x80u, r.data[173]);
    CHECK_EQ(0xBBu, r.data[174]);
    CHECK_EQ(7u, r.data[176]);
    CHECK_EQ(0x81u, r.data[178]);
    CHECK_EQ(0x0Du, r.data[179]); /* ISO, synchronous, data */
    CHECK_EQ(192u, r.data[180]);
    CHECK_EQ(7u, r.data[183]);
    CHECK_EQ(0x25u, r.data[184]);

    CHECK_EQ(0u, f.audio.ac_if);
    CHECK_EQ(1u, f.audio.play_if);
    CHECK_EQ(2u, f.audio.cap_if);
    CHECK_EQ(0x01u, nyausb_ep_address(f.audio.play_ep));
    CHECK_EQ(0x81u, nyausb_ep_address(f.audio.cap_ep));
    CHECK_EQ(NYAUSB_EP_TYPE_ISO, f.audio.play_ep->spec.type);
    CHECK_EQ(NYAUSB_EP_TYPE_ISO, f.audio.cap_ep->spec.type);
    CHECK_EQ(1u, f.audio.play_ep->alt);
    CHECK_EQ(1u, f.audio.cap_ep->alt);
    CHECK(!nyausb_audio_playback_active(&f.audio));
    CHECK(!nyausb_audio_capture_active(&f.audio));
    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

static void test_streaming(void)
{
    audio_fixture_t f;
    uint8_t ep_out;
    uint8_t ep_in;
    uint8_t data[NYAUSB_AUDIO_MAX_PACKET];
    uint8_t small[8] = { 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u };
    uint8_t pkt[NYAUSB_AUDIO_MAX_PACKET];
    uint16_t transferred = 0u;
    uint16_t i;
    vhost_result_t r;

    fixture_init(&f);
    enumerate(&f);
    ep_out = nyausb_ep_address(f.audio.play_ep);
    ep_in = nyausb_ep_address(f.audio.cap_ep);

    for (i = 0u; i < (uint16_t)sizeof(data); i++) {
        data[i] = (uint8_t)(i ^ 0x5Au);
    }

    /* Playback alt 1 arms ISO OUT; packets are delivered to the callback. */
    CHECK_EQ(NYAUSB_OK, set_alt(&f, f.audio.play_if, 1u));
    CHECK(nyausb_audio_playback_active(&f.audio));
    CHECK(!nyausb_audio_capture_active(&f.audio));
    CHECK_EQ(1u, mock_ep(&f.mock, ep_out)->busy);
    CHECK_EQ(192u, mock_ep(&f.mock, ep_out)->len);
    CHECK_EQ(NYAUSB_EP_TYPE_ISO, mock_ep(&f.mock, ep_out)->spec.type);
    CHECK(vhost_ep_out(&f.dev, &f.mock, ep_out, data, 192u,
                       NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(192u, transferred);
    CHECK_EQ(1u, f.playback_calls);
    CHECK_EQ(192u, f.last_play_len);
    CHECK(memcmp(f.last_play, data, 192u) == 0);
    CHECK_EQ(1u, mock_ep(&f.mock, ep_out)->busy);
    CHECK_EQ(192u, mock_ep(&f.mock, ep_out)->len);

    CHECK(vhost_ep_out(&f.dev, &f.mock, ep_out, small, 8u,
                       NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(2u, f.playback_calls);
    CHECK_EQ(8u, f.last_play_len);
    CHECK(memcmp(f.last_play, small, 8u) == 0);

    /* Alt 0 stops playback and disables the endpoint. */
    CHECK_EQ(NYAUSB_OK, set_alt(&f, f.audio.play_if, 0u));
    CHECK(!nyausb_audio_playback_active(&f.audio));
    CHECK_EQ(0u, mock_ep(&f.mock, ep_out)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, ep_out)->busy);

    /* Re-enable playback; also start capture. */
    CHECK_EQ(NYAUSB_OK, set_alt(&f, f.audio.play_if, 1u));
    CHECK(nyausb_audio_playback_active(&f.audio));
    f.capture_len = 6u;
    f.capture_seed = 0x40u;
    CHECK_EQ(NYAUSB_OK, set_alt(&f, f.audio.cap_if, 1u));
    CHECK(nyausb_audio_capture_active(&f.audio));
    CHECK_EQ(1u, f.capture_calls);
    CHECK_EQ(1u, mock_ep(&f.mock, ep_in)->busy);
    CHECK_EQ(192u, mock_ep(&f.mock, ep_in)->len);
    CHECK_EQ(NYAUSB_EP_TYPE_ISO, mock_ep(&f.mock, ep_in)->spec.type);

    /* First capture packet: 6 generated bytes, rest zero. */
    f.capture_len = 0u;
    CHECK(vhost_ep_in(&f.dev, &f.mock, ep_in, pkt, 192u,
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(192u, transferred);
    for (i = 0u; i < 6u; i++) {
        CHECK_EQ((uint8_t)(0x40u + i), pkt[i]);
    }
    for (i = 6u; i < 192u; i++) {
        CHECK_EQ(0u, pkt[i]);
    }
    CHECK_EQ(2u, f.capture_calls);
    CHECK_EQ(1u, mock_ep(&f.mock, ep_in)->busy);
    CHECK_EQ(192u, mock_ep(&f.mock, ep_in)->len);

    /* Second capture packet: callback returns 0 -> all silence. */
    CHECK(vhost_ep_in(&f.dev, &f.mock, ep_in, pkt, 192u,
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(192u, transferred);
    for (i = 0u; i < 192u; i++) {
        CHECK_EQ(0u, pkt[i]);
    }
    CHECK_EQ(3u, f.capture_calls);

    CHECK_EQ(NYAUSB_OK, set_alt(&f, f.audio.cap_if, 0u));
    CHECK(!nyausb_audio_capture_active(&f.audio));
    CHECK_EQ(0u, mock_ep(&f.mock, ep_in)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, ep_in)->busy);
    CHECK(nyausb_audio_playback_active(&f.audio));

    /* Deconfigure resets stream state. */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
        NYAUSB_REQ_SET_CONFIGURATION, 0u, 0u, 0u, NULL, 0u, &r));
    CHECK(!nyausb_audio_playback_active(&f.audio));
    CHECK(!nyausb_audio_capture_active(&f.audio));
    CHECK_EQ(0u, mock_ep(&f.mock, ep_out)->busy);
    CHECK_EQ(0u, mock_ep(&f.mock, ep_in)->busy);

    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

static void test_controls(void)
{
    audio_fixture_t f;
    uint8_t ep_out;
    uint8_t ep_in;
    vhost_result_t r;
    uint8_t rate_ok[3] = { 0x80u, 0xBBu, 0x00u }; /* 48000 */
    uint8_t rate_bad[3] = { 0x44u, 0xACu, 0x00u }; /* 44100 */
    uint8_t b1;
    uint16_t unit_play = (uint16_t)((2u << 8) | 0u);
    uint16_t unit_cap = (uint16_t)((5u << 8) | 0u);

    fixture_init(&f);
    enumerate(&f);
    ep_out = nyausb_ep_address(f.audio.play_ep);
    ep_in = nyausb_ep_address(f.audio.cap_ep);

    /* Sampling frequency: GET_CUR/MIN/MAX/RES on both ISO endpoints. */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_EP_IN,
        NYAUSB_AUDIO_REQ_GET_CUR, 0x0100u, ep_out, 3u, NULL, 0u, &r));
    CHECK_EQ(3u, r.length);
    CHECK(memcmp(r.data, rate_ok, 3u) == 0);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_EP_IN,
        NYAUSB_AUDIO_REQ_GET_MIN, 0x0100u, ep_out, 3u, NULL, 0u, &r));
    CHECK(memcmp(r.data, rate_ok, 3u) == 0);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_EP_IN,
        NYAUSB_AUDIO_REQ_GET_MAX, 0x0100u, ep_out, 3u, NULL, 0u, &r));
    CHECK(memcmp(r.data, rate_ok, 3u) == 0);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_EP_IN,
        NYAUSB_AUDIO_REQ_GET_RES, 0x0100u, ep_out, 3u, NULL, 0u, &r));
    CHECK(memcmp(r.data, rate_ok, 3u) == 0);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_EP_IN,
        NYAUSB_AUDIO_REQ_GET_CUR, 0x0100u, ep_in, 3u, NULL, 0u, &r));
    CHECK(memcmp(r.data, rate_ok, 3u) == 0);

    /* SET_CUR sampling frequency: matching rate OK, other rate stalls. */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_EP_OUT,
        NYAUSB_AUDIO_REQ_SET_CUR, 0x0100u, ep_out, 3u,
        rate_ok, 3u, &r));
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_EP_OUT,
        NYAUSB_AUDIO_REQ_SET_CUR, 0x0100u, ep_in, 3u,
        rate_ok, 3u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_EP_OUT,
        NYAUSB_AUDIO_REQ_SET_CUR, 0x0100u, ep_out, 3u,
        rate_bad, 3u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_EP_IN,
        NYAUSB_AUDIO_REQ_GET_CUR, 0x0100u, 0x05u, 3u, NULL, 0u, &r));

    /* Playback mute (unit 2), master channel 0. */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        NYAUSB_AUDIO_REQ_GET_CUR, 0x0100u, unit_play, 1u, NULL, 0u, &r));
    CHECK_EQ(1u, r.length);
    CHECK_EQ(0u, r.data[0]);
    b1 = 1u;
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        NYAUSB_AUDIO_REQ_SET_CUR, 0x0100u, unit_play, 1u, &b1, 1u, &r));
    CHECK_EQ(1u, f.audio.play_mute);
    CHECK_EQ(1u, f.control_calls);
    CHECK(!f.last_ctrl_capture);
    CHECK_EQ(1u, f.last_ctrl_mute);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        NYAUSB_AUDIO_REQ_GET_CUR, 0x0100u, unit_play, 1u, NULL, 0u, &r));
    CHECK_EQ(1u, r.data[0]);

    /* Capture mute (unit 5), master channel 0. */
    b1 = 1u;
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        NYAUSB_AUDIO_REQ_SET_CUR, 0x0100u, unit_cap, 1u, &b1, 1u, &r));
    CHECK_EQ(1u, f.audio.cap_mute);
    CHECK_EQ(2u, f.control_calls);
    CHECK(f.last_ctrl_capture);
    CHECK_EQ(1u, f.last_ctrl_mute);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        NYAUSB_AUDIO_REQ_GET_CUR, 0x0100u, unit_cap, 1u, NULL, 0u, &r));
    CHECK_EQ(1u, r.data[0]);

    /* Non-master channel and unknown feature unit stall. */
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        NYAUSB_AUDIO_REQ_GET_CUR, 0x0101u, unit_play, 1u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        NYAUSB_AUDIO_REQ_GET_CUR, 0x0100u, (uint16_t)(3u << 8), 1u,
        NULL, 0u, &r));

    /* Playback volume: range queries and SET/GET. */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        NYAUSB_AUDIO_REQ_GET_CUR, 0x0200u, unit_play, 2u, NULL, 0u, &r));
    CHECK_EQ(2u, r.length);
    CHECK_EQ(0x00u, r.data[0]);
    CHECK_EQ(0x00u, r.data[1]);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        NYAUSB_AUDIO_REQ_GET_MIN, 0x0200u, unit_play, 2u, NULL, 0u, &r));
    CHECK_EQ(0x00u, r.data[0]);
    CHECK_EQ(0x81u, r.data[1]);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        NYAUSB_AUDIO_REQ_GET_MAX, 0x0200u, unit_play, 2u, NULL, 0u, &r));
    CHECK_EQ(0x00u, r.data[0]);
    CHECK_EQ(0x7Fu, r.data[1]);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        NYAUSB_AUDIO_REQ_GET_RES, 0x0200u, unit_play, 2u, NULL, 0u, &r));
    CHECK_EQ(0x00u, r.data[0]);
    CHECK_EQ(0x01u, r.data[1]);
    {
        uint8_t vol[2] = { 0x00u, 0xF0u }; /* 0xF000 = -4096 = -16 dB */
        CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
            NYAUSB_AUDIO_REQ_SET_CUR, 0x0200u, unit_play, 2u, vol, 2u, &r));
    }
    CHECK_EQ(-4096, f.audio.play_volume);
    CHECK_EQ(3u, f.control_calls);
    CHECK(!f.last_ctrl_capture);
    CHECK_EQ(-4096, f.last_ctrl_volume);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        NYAUSB_AUDIO_REQ_GET_CUR, 0x0200u, unit_play, 2u, NULL, 0u, &r));
    CHECK_EQ(0x00u, r.data[0]);
    CHECK_EQ(0xF0u, r.data[1]);

    /* Capture volume. */
    {
        uint8_t vol[2] = { 0x00u, 0x04u }; /* +4 dB */
        CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
            NYAUSB_AUDIO_REQ_SET_CUR, 0x0200u, unit_cap, 2u, vol, 2u, &r));
    }
    CHECK_EQ(1024, f.audio.cap_volume);
    CHECK_EQ(4u, f.control_calls);
    CHECK(f.last_ctrl_capture);
    CHECK_EQ(1024, f.last_ctrl_volume);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        NYAUSB_AUDIO_REQ_GET_CUR, 0x0200u, unit_cap, 2u, NULL, 0u, &r));
    CHECK_EQ(0x00u, r.data[0]);
    CHECK_EQ(0x04u, r.data[1]);

    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

int main(void)
{
    RUN_TEST(test_descriptors);
    RUN_TEST(test_streaming);
    RUN_TEST(test_controls);
    printf("\n%d failure(s)\n", g_failures);
    return (g_failures == 0) ? 0 : 1;
}