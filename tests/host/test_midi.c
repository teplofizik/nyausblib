/* nyausb host tests: MIDI function. */
#include <string.h>
#include "nyausb/nyausb.h"
#include "mock_backend.h"
#include "vhost.h"
#include "test_harness.h"

#define RT_STD_DEV_IN ((uint8_t)0x80u)
#define RT_STD_DEV_OUT ((uint8_t)0x00u)
#define RT_STD_EP_OUT ((uint8_t)0x02u)

typedef struct midi_fixture {
    mock_backend_t mock;
    nyausb_device_t dev;
    nyausb_midi_t midi;
    nyausb_function_t *fns[1];
    nyausb_device_config_t cfg;
    uint32_t in_calls, out_calls;
    nyausb_status_t last_status;
    uint16_t last_transferred;
    uint8_t last_out[64];
    uint16_t last_out_len;
} midi_fixture_t;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static void cb_in(nyausb_midi_t *m, void *u, nyausb_status_t st, uint16_t n)
{
    midi_fixture_t *f = (midi_fixture_t *)u;
    (void)m;
    f->in_calls++;
    f->last_status = st;
    f->last_transferred = n;
}

static void cb_out(nyausb_midi_t *m, void *u, const uint8_t *d, uint16_t n)
{
    midi_fixture_t *f = (midi_fixture_t *)u;
    (void)m;
    f->out_calls++;
    f->last_out_len = n;
    if (n > sizeof(f->last_out)) {
        n = (uint16_t)sizeof(f->last_out);
    }
    memcpy(f->last_out, d, n);
}

static void fixture_init(midi_fixture_t *f)
{
    nyausb_midi_config_t mc;
    nyausb_midi_callbacks_t cb;

    memset(f, 0, sizeof(*f));
    mock_backend_init(&f->mock);
    memset(&mc, 0, sizeof(mc));
    mc.interface_string = rom_str("MIDI Port");
    memset(&cb, 0, sizeof(cb));
    cb.in_done = cb_in;
    cb.out_ready = cb_out;
    nyausb_midi_init(&f->midi, f, &mc, &cb);
    f->fns[0] = &f->midi.function;
    memset(&f->cfg, 0, sizeof(f->cfg));
    f->cfg.vid = 0x1209u;
    f->cfg.pid = 0x0006u;
    f->cfg.max_power = 50u;
    f->cfg.manufacturer = rom_str("TestMfg");
    f->cfg.product = rom_str("MIDI Test");
    f->cfg.serial = rom_str("MIDI42");
    CHECK_EQ(NYAUSB_OK,
             nyausb_init(&f->dev, &f->mock.backend, &f->cfg, f->fns, 1u));
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f->dev, true));
}

static void enumerate(midi_fixture_t *f)
{
    vhost_result_t r;
    vhost_reset(&f->dev, &f->mock);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR, 0x0100u, 0u, 18u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
        NYAUSB_REQ_SET_ADDRESS, 9u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
        NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u, &r));
    CHECK(nyausb_midi_is_configured(&f->midi));
}

static void test_midi_descriptors(void)
{
    midi_fixture_t f;
    vhost_result_t r;

    fixture_init(&f);
    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL, 0u, &r));
    /* cfg 9 + iface 9 + MS header 9 + jacks 15 + 2*(ep7+cs5) = 66 */
    CHECK_EQ(66u, r.length);
    CHECK_EQ(66u, r.data[2]);
    CHECK_EQ(0x01u, r.data[14]);
    CHECK_EQ(0x03u, r.data[15]);
    CHECK_EQ(4u, r.data[17]);
    CHECK_EQ(0x22u, r.data[23]);
    CHECK_EQ(7u, r.data[42]);
    CHECK_EQ(0x01u, r.data[44]);
    CHECK_EQ(5u, r.data[49]);
    CHECK_EQ(0x25u, r.data[50]);
    CHECK_EQ(1u, r.data[53]);
    CHECK_EQ(7u, r.data[54]);
    CHECK_EQ(0x81u, r.data[56]);
    CHECK_EQ(5u, r.data[61]);
    CHECK_EQ(2u, r.data[65]);
    CHECK_EQ(0x01u, nyausb_ep_address(f.midi.ep_out));
    CHECK_EQ(0x81u, nyausb_ep_address(f.midi.ep_in));
    CHECK_EQ(4u, f.midi.interface_string_index);
    enumerate(&f);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(64u, mock_ep(&f.mock, 0x01u)->len);
    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

static void test_midi_in_out(void)
{
    midi_fixture_t f;
    uint8_t data[8] = {0x09u, 0x90u, 0x3Cu, 0x7Fu,
                       0x08u, 0x80u, 0x3Cu, 0x00u};
    uint8_t out[16];
    uint16_t transferred = 0u;
    vhost_result_t r;

    fixture_init(&f);
    CHECK_EQ(NYAUSB_ERR_STATE, nyausb_midi_write(&f.midi, data, 8u));
    enumerate(&f);

    CHECK_EQ(NYAUSB_ERR_INVALID, nyausb_midi_write(&f.midi, data, 0u));
    CHECK_EQ(NYAUSB_ERR_INVALID, nyausb_midi_write(&f.midi, data, 5u));
    CHECK_EQ(NYAUSB_OK, nyausb_midi_write(&f.midi, data, 8u));
    data[2] = 0xEEu;
    CHECK(nyausb_midi_in_busy(&f.midi));
    CHECK_EQ(NYAUSB_ERR_BUSY, nyausb_midi_write(&f.midi, data, 8u));
    CHECK_EQ(8u, mock_ep(&f.mock, 0x81u)->len);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, out, sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(8u, transferred);
    CHECK_EQ(0x90u, out[1]);
    CHECK_EQ(0x3Cu, out[2]);
    CHECK_EQ(1u, f.in_calls);
    CHECK_EQ(NYAUSB_XFER_OK, f.last_status);
    CHECK_EQ(8u, f.last_transferred);
    CHECK(!nyausb_midi_in_busy(&f.midi));

    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, data, 8u,
                       NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(8u, transferred);
    CHECK_EQ(1u, f.out_calls);
    CHECK_EQ(8u, f.last_out_len);
    CHECK_EQ(0x90u, f.last_out[1]);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, data, 8u,
                       NYAUSB_XFER_STALL, &transferred));
    CHECK_EQ(1u, f.out_calls);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
        NYAUSB_REQ_CLEAR_FEATURE, 0u, 0x01u, 0u, NULL, 0u, &r));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, out, sizeof(out),
                      NYAUSB_XFER_OK, &transferred) == false);
    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

int main(void)
{
    RUN_TEST(test_midi_descriptors);
    RUN_TEST(test_midi_in_out);
    printf("\n%d failure(s)\n", g_failures);
    return (g_failures == 0) ? 0 : 1;
}
