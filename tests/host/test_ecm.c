/* nyausb host tests: CDC-ECM function. */
#include <string.h>

#include "nyausb/nyausb.h"
#include "mock_backend.h"
#include "vhost.h"
#include "test_harness.h"

#define RT_STD_DEV_IN ((uint8_t)0x80u)
#define RT_STD_DEV_OUT ((uint8_t)0x00u)
#define RT_STD_IF_OUT ((uint8_t)0x01u)
#define RT_STD_IF_IN ((uint8_t)0x81u)
#define RT_CLASS_IF_OUT ((uint8_t)0x21u)
#define RT_CLASS_IF_IN ((uint8_t)0xA1u)

#define TEST_LINK_BITRATE 10000000u

typedef struct ecm_fixture {
    mock_backend_t mock;
    nyausb_device_t dev;
    nyausb_ecm_t ecm;
    nyausb_function_t *fns[1];
    nyausb_device_config_t cfg;

    uint32_t rx_calls;
    uint8_t last_frame[NYAUSB_ECM_FRAME_MAX];
    uint16_t last_len;
} ecm_fixture_t;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void cb_frame_rx(nyausb_ecm_t *ecm, void *user,
                        const uint8_t *frame, uint16_t len)
{
    ecm_fixture_t *f = (ecm_fixture_t *)user;
    (void)ecm;

    f->last_len = len;
    if (len <= (uint16_t)sizeof(f->last_frame)) {
        memcpy(f->last_frame, frame, len);
    }
    f->rx_calls++;
}

static void fixture_init(ecm_fixture_t *f)
{
    nyausb_ecm_config_t ec;
    nyausb_ecm_callbacks_t cb;
    static const uint8_t mac[6] = { 0x02u, 0x00u, 0x00u,
                                    0x12u, 0x09u, 0x01u };

    memset(f, 0, sizeof(*f));
    mock_backend_init(&f->mock);
    nyausb_ecm_config_defaults(&ec);
    memcpy(ec.mac, mac, 6u);
    ec.interface_string = rom_str("ECM");
    ec.link_bitrate = TEST_LINK_BITRATE;
    memset(&cb, 0, sizeof(cb));
    cb.frame_rx = cb_frame_rx;
    nyausb_ecm_init(&f->ecm, f, &ec, &cb);
    f->fns[0] = &f->ecm.function;
    memset(&f->cfg, 0, sizeof(f->cfg));
    f->cfg.vid = 0x1209u;
    f->cfg.pid = 0x000Eu;
    f->cfg.device_class = 0xEFu;
    f->cfg.device_subclass = 0x02u;
    f->cfg.device_protocol = 0x01u;
    f->cfg.max_power = 50u;
    f->cfg.manufacturer = rom_str("TestMfg");
    f->cfg.product = rom_str("ECM Test");
    f->cfg.serial = rom_str("ECM42");
    CHECK_EQ(NYAUSB_OK,
             nyausb_init(&f->dev, &f->mock.backend, &f->cfg, f->fns, 1u));
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f->dev, true));
}

static void enumerate(ecm_fixture_t *f)
{
    vhost_result_t r;

    vhost_reset(&f->dev, &f->mock);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR, 0x0100u, 0u, 18u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
        NYAUSB_REQ_SET_ADDRESS, 9u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
        NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u, &r));
    CHECK(nyausb_ecm_is_configured(&f->ecm));
}

static void set_data_alt(ecm_fixture_t *f, uint8_t alt)
{
    vhost_result_t r;

    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_IF_OUT,
        NYAUSB_REQ_SET_INTERFACE, alt, f->ecm.data_interface, 0u,
        NULL, 0u, &r));
}

static uint8_t read_notification(ecm_fixture_t *f, uint8_t *out,
                                 uint16_t cap)
{
    uint16_t transferred = 0u;

    CHECK(vhost_ep_in(&f->dev, &f->mock, 0x81u, out, cap,
                      NYAUSB_XFER_OK, &transferred));
    return (uint8_t)transferred;
}

static void drain_notifications(ecm_fixture_t *f)
{
    uint8_t notif[32];
    uint16_t transferred = 0u;

    while (mock_ep(&f->mock, 0x81u)->busy != 0u) {
        CHECK(vhost_ep_in(&f->dev, &f->mock, 0x81u, notif, sizeof(notif),
                          NYAUSB_XFER_OK, &transferred));
    }
}

static void expect_data_active(ecm_fixture_t *f)
{
    uint8_t notif[32];
    uint8_t n;

    set_data_alt(f, 1u);
    CHECK_EQ(1u, f->ecm.data_active);
    CHECK_EQ(1u, mock_ep(&f->mock, 0x01u)->enabled);
    CHECK_EQ(1u, mock_ep(&f->mock, 0x82u)->enabled);
    CHECK_EQ(1u, mock_ep(&f->mock, 0x01u)->busy);
    CHECK_EQ((long)NYAUSB_ECM_FRAME_MAX, (long)mock_ep(&f->mock, 0x01u)->len);

    /* First notification: CONNECTION_SPEED_CHANGE (16 bytes). */
    n = read_notification(f, notif, sizeof(notif));
    CHECK_EQ(16u, n);
    CHECK_EQ(0xA1u, notif[0]);
    CHECK_EQ(0x2Au, notif[1]);
    CHECK_EQ(0u, rd16(&notif[2]));
    CHECK_EQ(f->ecm.comm_interface, notif[4]);
    CHECK_EQ(0u, notif[5]);
    CHECK_EQ(8u, rd16(&notif[6]));
    CHECK_EQ(TEST_LINK_BITRATE, rd32(&notif[8]));
    CHECK_EQ(TEST_LINK_BITRATE, rd32(&notif[12]));

    /* Second notification: NETWORK_CONNECTION, link up (8 bytes). */
    CHECK_EQ(1u, mock_ep(&f->mock, 0x81u)->busy);
    n = read_notification(f, notif, sizeof(notif));
    CHECK_EQ(8u, n);
    CHECK_EQ(0xA1u, notif[0]);
    CHECK_EQ(0x00u, notif[1]);
    CHECK_EQ(1u, rd16(&notif[2]));
    CHECK_EQ(f->ecm.comm_interface, notif[4]);
    CHECK_EQ(0u, notif[5]);
    CHECK_EQ(0u, rd16(&notif[6]));
    CHECK_EQ(0u, mock_ep(&f->mock, 0x81u)->busy);
}

static void test_descriptors(void)
{
    ecm_fixture_t f;
    vhost_result_t r;
    uint8_t frame[20] = { 0x01u, 0x02u, 0x03u, 0x04u };
    uint8_t notif[32];
    uint8_t n;

    fixture_init(&f);
    CHECK_EQ(NYAUSB_ERR_INVALID, nyausb_ecm_send(&f.ecm, frame, 13u));
    CHECK_EQ(NYAUSB_ERR_INVALID, nyausb_ecm_send(&f.ecm, NULL, 20u));
    CHECK_EQ(NYAUSB_ERR_STATE, nyausb_ecm_send(&f.ecm, frame, 20u));
    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL, 0u, &r));
    /* config 9 + IAD 8 + comm 9 + CS 5+5+13 + notify ep 7
     * + data alt0 9 + alt1 9 + bulk in 7 + bulk out 7 = 88 */
    CHECK_EQ(88u, r.length);
    CHECK_EQ(88u, r.data[2]);
    CHECK_EQ(2u, r.data[4]);
    /* IAD: class 0x02, subclass 0x06 (ECM), protocol 0x00. */
    CHECK_EQ(8u, r.data[9]);
    CHECK_EQ(0x0Bu, r.data[10]);
    CHECK_EQ(0u, r.data[11]);
    CHECK_EQ(2u, r.data[12]);
    CHECK_EQ(0x02u, r.data[13]);
    CHECK_EQ(0x06u, r.data[14]);
    CHECK_EQ(0x00u, r.data[15]);
    CHECK_EQ(0u, r.data[16]);
    /* Communication interface. */
    CHECK_EQ(9u, r.data[17]);
    CHECK_EQ(4u, r.data[18]);
    CHECK_EQ(0u, r.data[19]);
    CHECK_EQ(0u, r.data[20]);
    CHECK_EQ(1u, r.data[21]);
    CHECK_EQ(0x02u, r.data[22]);
    CHECK_EQ(0x06u, r.data[23]);
    CHECK_EQ(0x00u, r.data[24]);
    CHECK_EQ(f.ecm.interface_string_index, r.data[25]);
    /* Header functional descriptor (bcdCDC 1.10). */
    CHECK_EQ(5u, r.data[26]);
    CHECK_EQ(0x24u, r.data[27]);
    CHECK_EQ(0x00u, r.data[28]);
    CHECK_EQ(0x10u, r.data[29]);
    CHECK_EQ(0x01u, r.data[30]);
    /* Union functional descriptor. */
    CHECK_EQ(5u, r.data[31]);
    CHECK_EQ(0x24u, r.data[32]);
    CHECK_EQ(0x06u, r.data[33]);
    CHECK_EQ(0u, r.data[34]);
    CHECK_EQ(1u, r.data[35]);
    /* Ethernet networking functional descriptor, wMaxSegmentSize 1514. */
    CHECK_EQ(13u, r.data[36]);
    CHECK_EQ(0x24u, r.data[37]);
    CHECK_EQ(0x0Fu, r.data[38]);
    CHECK_EQ(f.ecm.mac_string_index, r.data[39]);
    CHECK_EQ(0u, rd32(&r.data[40]));
    CHECK_EQ(1514u, rd16(&r.data[44]));
    CHECK_EQ(0u, rd16(&r.data[46]));
    CHECK_EQ(0u, r.data[48]);
    /* Interrupt IN notification endpoint: 16 bytes, 32 ms. */
    CHECK_EQ(7u, r.data[49]);
    CHECK_EQ(5u, r.data[50]);
    CHECK_EQ(0x81u, r.data[51]);
    CHECK_EQ(3u, r.data[52]);
    CHECK_EQ(16u, rd16(&r.data[53]));
    CHECK_EQ(32u, r.data[55]);
    /* Data interface alt 0: class 0x0A, no endpoints. */
    CHECK_EQ(9u, r.data[56]);
    CHECK_EQ(4u, r.data[57]);
    CHECK_EQ(1u, r.data[58]);
    CHECK_EQ(0u, r.data[59]);
    CHECK_EQ(0u, r.data[60]);
    CHECK_EQ(0x0Au, r.data[61]);
    CHECK_EQ(0x00u, r.data[62]);
    CHECK_EQ(0x00u, r.data[63]);
    /* Data interface alt 1: class 0x0A, 2 endpoints. */
    CHECK_EQ(9u, r.data[65]);
    CHECK_EQ(4u, r.data[66]);
    CHECK_EQ(1u, r.data[67]);
    CHECK_EQ(1u, r.data[68]);
    CHECK_EQ(2u, r.data[69]);
    CHECK_EQ(0x0Au, r.data[70]);
    CHECK_EQ(0x00u, r.data[71]);
    CHECK_EQ(0x00u, r.data[72]);
    /* Bulk IN, bulk OUT, 64 bytes. */
    CHECK_EQ(7u, r.data[74]);
    CHECK_EQ(5u, r.data[75]);
    CHECK_EQ(0x82u, r.data[76]);
    CHECK_EQ(2u, r.data[77]);
    CHECK_EQ(64u, rd16(&r.data[78]));
    CHECK_EQ(7u, r.data[81]);
    CHECK_EQ(5u, r.data[82]);
    CHECK_EQ(0x01u, r.data[83]);
    CHECK_EQ(2u, r.data[84]);
    CHECK_EQ(64u, rd16(&r.data[85]));

    /* MAC address string descriptor "020000120901". */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR,
        (uint16_t)((NYAUSB_DESC_STRING << 8) | f.ecm.mac_string_index),
        0x0409u, 64u, NULL, 0u, &r));
    CHECK_EQ(26u, r.length);
    CHECK_EQ(0x03u, r.data[1]);
    {
        static const char mac_hex[] = "020000120901";
        uint8_t i;
        for (i = 0u; i < 12u; i++) {
            CHECK_EQ((uint8_t)mac_hex[i], r.data[2u + 2u * i]);
            CHECK_EQ(0u, r.data[3u + 2u * i]);
        }
    }

    enumerate(&f);
    CHECK_EQ(0u, f.ecm.comm_interface);
    CHECK_EQ(1u, f.ecm.data_interface);
    CHECK_EQ(0x81u, nyausb_ep_address(f.ecm.ep_notify));
    CHECK_EQ(0x82u, nyausb_ep_address(f.ecm.ep_in));
    CHECK_EQ(0x01u, nyausb_ep_address(f.ecm.ep_out));
    CHECK_EQ(1u, f.ecm.active);
    CHECK_EQ(0u, f.ecm.data_active);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->enabled);
    CHECK_EQ(NYAUSB_ERR_STATE, nyausb_ecm_send(&f.ecm, frame, 20u));

    expect_data_active(&f);

    /* GET_INTERFACE reports alt 1. */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_IF_IN,
        NYAUSB_REQ_GET_INTERFACE, 0u, f.ecm.data_interface, 1u,
        NULL, 0u, &r));
    CHECK_EQ(1u, r.length);
    CHECK_EQ(1u, r.data[0]);

    /* SET_INTERFACE with alt 2 stalls. */
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_STD_IF_OUT,
        NYAUSB_REQ_SET_INTERFACE, 2u, f.ecm.data_interface, 0u,
        NULL, 0u, &r));

    /* Link changes send NETWORK_CONNECTION. */
    nyausb_ecm_set_link(&f.ecm, false);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->busy);
    n = read_notification(&f, notif, sizeof(notif));
    CHECK_EQ(8u, n);
    CHECK_EQ(0x00u, notif[1]);
    CHECK_EQ(0u, rd16(&notif[2]));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    nyausb_ecm_set_link(&f.ecm, true);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->busy);
    n = read_notification(&f, notif, sizeof(notif));
    CHECK_EQ(8u, n);
    CHECK_EQ(1u, rd16(&notif[2]));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);

    /* Back to alt 0: bulk endpoints are disabled, TX returns STATE. */
    set_data_alt(&f, 0u);
    CHECK_EQ(0u, f.ecm.data_active);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->enabled);
    CHECK_EQ(NYAUSB_ERR_STATE, nyausb_ecm_send(&f.ecm, frame, 20u));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->enabled);

    set_data_alt(&f, 1u);
    drain_notifications(&f);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

static void test_control(void)
{
    ecm_fixture_t f;
    vhost_result_t r;
    uint8_t out[8];

    fixture_init(&f);
    enumerate(&f);

    /* Filter before alt 1: accepted, no notification while inactive. */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        0x43u, 0x000Eu, f.ecm.comm_interface, 0u, NULL, 0u, &r));
    CHECK_EQ(0x000Eu, f.ecm.packet_filter);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);

    expect_data_active(&f);

    /* Filter while active queues NETWORK_CONNECTION (link up). */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        0x43u, 0x000Fu, f.ecm.comm_interface, 0u, NULL, 0u, &r));
    CHECK_EQ(0x000Fu, f.ecm.packet_filter);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->busy);
    {
        uint8_t notif[16];
        uint8_t n = read_notification(&f, notif, sizeof(notif));
        CHECK_EQ(8u, n);
        CHECK_EQ(0xA1u, notif[0]);
        CHECK_EQ(0x00u, notif[1]);
        CHECK_EQ(1u, rd16(&notif[2]));
        CHECK_EQ(0u, rd16(&notif[6]));
    }
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);

    /* Link down: filter accepted without notification. */
    nyausb_ecm_set_link(&f.ecm, false);
    drain_notifications(&f);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        0x43u, 0x0001u, f.ecm.comm_interface, 0u, NULL, 0u, &r));
    CHECK_EQ(1u, f.ecm.packet_filter);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    nyausb_ecm_set_link(&f.ecm, true);
    drain_notifications(&f);

    /* Invalid / unsupported class requests stall. */
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        0x43u, 0x000Eu, f.ecm.comm_interface, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        0x43u, 0x000Eu, f.ecm.comm_interface, 1u, out, 1u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        0x43u, 0x000Eu, f.ecm.data_interface, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        0x43u, 0x000Eu,
        (uint16_t)(0x0100u | f.ecm.comm_interface), 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        0x40u, 0u, f.ecm.comm_interface, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        0x44u, 0u, f.ecm.comm_interface, 4u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        0x01u, 0u, f.ecm.comm_interface, 8u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        0x00u, 0u, f.ecm.comm_interface, 8u, NULL, 0u, &r));

    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

static void send_out(ecm_fixture_t *f, const uint8_t *data, uint16_t len)
{
    uint16_t transferred = 0u;

    CHECK_EQ(1u, mock_ep(&f->mock, 0x01u)->busy);
    CHECK(vhost_ep_out(&f->dev, &f->mock, 0x01u, data, len,
                       NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(len, transferred);
}

static void test_bulk(void)
{
    ecm_fixture_t f;
    uint8_t frame[60];
    uint8_t frame64[64];
    uint8_t big[NYAUSB_ECM_FRAME_MAX];
    uint8_t out[64];
    uint16_t transferred = 0u;
    uint16_t i;

    fixture_init(&f);
    enumerate(&f);
    expect_data_active(&f);

    for (i = 0u; i < (uint16_t)sizeof(frame); i++) {
        frame[i] = (uint8_t)(0x30u + i);
    }
    for (i = 0u; i < (uint16_t)sizeof(frame64); i++) {
        frame64[i] = (uint8_t)(0x80u + i);
    }
    for (i = 0u; i < (uint16_t)sizeof(big); i++) {
        big[i] = (uint8_t)(i & 0xFFu);
    }

    /* Device -> host: 60-byte frame in one 60-byte transfer. */
    CHECK(!nyausb_ecm_tx_busy(&f.ecm));
    CHECK_EQ(NYAUSB_OK, nyausb_ecm_send(&f.ecm, frame, 60u));
    CHECK(nyausb_ecm_tx_busy(&f.ecm));
    CHECK_EQ(NYAUSB_ERR_BUSY, nyausb_ecm_send(&f.ecm, frame, 60u));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(60u, mock_ep(&f.mock, 0x82u)->len);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(60u, transferred);
    CHECK_MEM(frame, out, 60u);
    CHECK(!nyausb_ecm_tx_busy(&f.ecm));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(1u, f.ecm.tx_frames);

    /* 64-byte frame: full packet followed by a ZLP. */
    CHECK_EQ(NYAUSB_OK, nyausb_ecm_send(&f.ecm, frame64, 64u));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(64u, mock_ep(&f.mock, 0x82u)->len);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(64u, transferred);
    CHECK_MEM(frame64, out, 64u);
    CHECK(nyausb_ecm_tx_busy(&f.ecm));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->len);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(0u, transferred);
    CHECK(!nyausb_ecm_tx_busy(&f.ecm));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(2u, f.ecm.tx_frames);

    /* Invalid lengths. */
    CHECK_EQ(NYAUSB_ERR_INVALID, nyausb_ecm_send(&f.ecm, frame, 13u));
    CHECK_EQ(NYAUSB_ERR_INVALID,
             nyausb_ecm_send(&f.ecm, big, (uint16_t)(NYAUSB_ECM_FRAME_MAX + 1u)));

    /* Host -> device: one frame per OUT transfer. */
    send_out(&f, frame, 60u);
    CHECK_EQ(1u, f.rx_calls);
    CHECK_EQ(60u, f.last_len);
    CHECK_MEM(frame, f.last_frame, 60u);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ((long)NYAUSB_ECM_FRAME_MAX, (long)mock_ep(&f.mock, 0x01u)->len);

    /* ZLP and runt transfers are ignored and reception is re-armed. */
    send_out(&f, NULL, 0u);
    CHECK_EQ(1u, f.rx_calls);
    send_out(&f, frame, 13u);
    CHECK_EQ(1u, f.rx_calls);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* Maximum-size frame. */
    send_out(&f, big, (uint16_t)NYAUSB_ECM_FRAME_MAX);
    CHECK_EQ(2u, f.rx_calls);
    CHECK_EQ((uint32_t)NYAUSB_ECM_FRAME_MAX, (uint32_t)f.last_len);
    CHECK_MEM(big, f.last_frame, NYAUSB_ECM_FRAME_MAX);
    CHECK_EQ(2u, f.ecm.rx_frames);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* Endpoint halt stops and resumes reception. */
    {
        vhost_result_t r;
        CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, 0x02u,
            NYAUSB_REQ_SET_FEATURE, NYAUSB_FEATURE_ENDPOINT_HALT,
            0x01u, 0u, NULL, 0u, &r));
        CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->busy);
        CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, 0x02u,
            NYAUSB_REQ_CLEAR_FEATURE, NYAUSB_FEATURE_ENDPOINT_HALT,
            0x01u, 0u, NULL, 0u, &r));
        CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    }

    set_data_alt(&f, 0u);
    CHECK_EQ(0u, f.ecm.data_active);
    CHECK_EQ(NYAUSB_ERR_STATE, nyausb_ecm_send(&f.ecm, frame, 60u));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->enabled);

    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

int main(void)
{
    RUN_TEST(test_descriptors);
    RUN_TEST(test_control);
    RUN_TEST(test_bulk);
    printf("\n%d failure(s)\n", g_failures);
    return (g_failures == 0) ? 0 : 1;
}
