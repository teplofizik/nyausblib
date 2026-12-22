/* nyausb host tests: CDC-NCM function. */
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

typedef struct ncm_fixture {
    mock_backend_t mock;
    nyausb_device_t dev;
    nyausb_ncm_t ncm;
    nyausb_function_t *fns[1];
    nyausb_device_config_t cfg;

    uint32_t rx_calls;
    uint8_t first_frame[NYAUSB_NCM_FRAME_MAX];
    uint16_t first_len;
    uint8_t last_frame[NYAUSB_NCM_FRAME_MAX];
    uint16_t last_len;
} ncm_fixture_t;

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

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void cb_frame_rx(nyausb_ncm_t *ncm, void *user,
                        const uint8_t *frame, uint16_t len)
{
    ncm_fixture_t *f = (ncm_fixture_t *)user;
    (void)ncm;

    if (f->rx_calls == 0u) {
        f->first_len = len;
        if (len <= (uint16_t)sizeof(f->first_frame)) {
            memcpy(f->first_frame, frame, len);
        }
    }
    f->last_len = len;
    if (len <= (uint16_t)sizeof(f->last_frame)) {
        memcpy(f->last_frame, frame, len);
    }
    f->rx_calls++;
}

static void fixture_init(ncm_fixture_t *f)
{
    nyausb_ncm_config_t nc;
    nyausb_ncm_callbacks_t cb;
    static const uint8_t mac[6] = { 0x02u, 0x00u, 0x00u,
                                    0x12u, 0x09u, 0x01u };

    memset(f, 0, sizeof(*f));
    mock_backend_init(&f->mock);
    nyausb_ncm_config_defaults(&nc);
    memcpy(nc.mac, mac, 6u);
    nc.interface_string = rom_str("NCM");
    nc.link_bitrate = TEST_LINK_BITRATE;
    memset(&cb, 0, sizeof(cb));
    cb.frame_rx = cb_frame_rx;
    nyausb_ncm_init(&f->ncm, f, &nc, &cb);
    f->fns[0] = &f->ncm.function;
    memset(&f->cfg, 0, sizeof(f->cfg));
    f->cfg.vid = 0x1209u;
    f->cfg.pid = 0x000Du;
    f->cfg.device_class = 0xEFu;
    f->cfg.device_subclass = 0x02u;
    f->cfg.device_protocol = 0x01u;
    f->cfg.max_power = 50u;
    f->cfg.manufacturer = rom_str("TestMfg");
    f->cfg.product = rom_str("NCM Test");
    f->cfg.serial = rom_str("NCM42");
    CHECK_EQ(NYAUSB_OK,
             nyausb_init(&f->dev, &f->mock.backend, &f->cfg, f->fns, 1u));
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f->dev, true));
}

static void enumerate(ncm_fixture_t *f)
{
    vhost_result_t r;

    vhost_reset(&f->dev, &f->mock);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR, 0x0100u, 0u, 18u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
        NYAUSB_REQ_SET_ADDRESS, 9u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
        NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u, &r));
    CHECK(nyausb_ncm_is_configured(&f->ncm));
}

static void set_data_alt(ncm_fixture_t *f, uint8_t alt)
{
    vhost_result_t r;

    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_IF_OUT,
        NYAUSB_REQ_SET_INTERFACE, alt, f->ncm.data_interface, 0u,
        NULL, 0u, &r));
}

static uint8_t read_notification(ncm_fixture_t *f, uint8_t *out,
                                 uint16_t cap)
{
    uint16_t transferred = 0u;

    CHECK(vhost_ep_in(&f->dev, &f->mock, 0x81u, out, cap,
                      NYAUSB_XFER_OK, &transferred));
    return (uint8_t)transferred;
}

static void expect_data_active(ncm_fixture_t *f)
{
    uint8_t notif[32];
    uint8_t n;

    set_data_alt(f, 1u);
    CHECK_EQ(1u, f->ncm.data_active);
    CHECK_EQ(1u, mock_ep(&f->mock, 0x01u)->enabled);
    CHECK_EQ(1u, mock_ep(&f->mock, 0x82u)->enabled);
    /* Bulk OUT armed for the maximum NTB. */
    CHECK_EQ(1u, mock_ep(&f->mock, 0x01u)->busy);
    CHECK_EQ((long)NYAUSB_NCM_OUT_NTB_MAX, (long)mock_ep(&f->mock, 0x01u)->len);

    /* First notification: CONNECTION_SPEED_CHANGE (16 bytes). */
    n = read_notification(f, notif, sizeof(notif));
    CHECK_EQ(16u, n);
    CHECK_EQ(0xA1u, notif[0]);
    CHECK_EQ(0x2Au, notif[1]);
    CHECK_EQ(0u, rd16(&notif[2]));
    CHECK_EQ(f->ncm.comm_interface, notif[4]);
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
    CHECK_EQ(f->ncm.comm_interface, notif[4]);
    CHECK_EQ(0u, notif[5]);
    CHECK_EQ(0u, rd16(&notif[6]));
    CHECK_EQ(0u, mock_ep(&f->mock, 0x81u)->busy);
}

static void test_descriptors(void)
{
    ncm_fixture_t f;
    vhost_result_t r;
    uint8_t frame[20] = { 0x01u, 0x02u, 0x03u, 0x04u };
    uint8_t notif[32];
    uint8_t n;
    uint16_t transferred = 0u;

    fixture_init(&f);
    CHECK_EQ(NYAUSB_ERR_INVALID, nyausb_ncm_send(&f.ncm, frame, 13u));
    CHECK_EQ(NYAUSB_ERR_INVALID, nyausb_ncm_send(&f.ncm, NULL, 20u));
    CHECK_EQ(NYAUSB_ERR_STATE, nyausb_ncm_send(&f.ncm, frame, 20u));
    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL, 0u, &r));
    /* config 9 + IAD 8 + comm 9 + CS 5+5+13+6 + notify ep 7
     * + data alt0 9 + alt1 9 + bulk in 7 + bulk out 7 = 94 */
    CHECK_EQ(94u, r.length);
    CHECK_EQ(94u, r.data[2]);
    CHECK_EQ(2u, r.data[4]);
    /* IAD: class 0x02, subclass 0x0D (NCM), protocol 0x00. */
    CHECK_EQ(8u, r.data[9]);
    CHECK_EQ(0x0Bu, r.data[10]);
    CHECK_EQ(0u, r.data[11]);
    CHECK_EQ(2u, r.data[12]);
    CHECK_EQ(0x02u, r.data[13]);
    CHECK_EQ(0x0Du, r.data[14]);
    CHECK_EQ(0x00u, r.data[15]);
    CHECK_EQ(0u, r.data[16]);
    /* Communication interface: class 0x02, subclass 0x0D, protocol 0. */
    CHECK_EQ(9u, r.data[17]);
    CHECK_EQ(4u, r.data[18]);
    CHECK_EQ(0u, r.data[19]);
    CHECK_EQ(0u, r.data[20]);
    CHECK_EQ(1u, r.data[21]);
    CHECK_EQ(0x02u, r.data[22]);
    CHECK_EQ(0x0Du, r.data[23]);
    CHECK_EQ(0x00u, r.data[24]);
    CHECK_EQ(f.ncm.interface_string_index, r.data[25]);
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
    CHECK_EQ(f.ncm.mac_string_index, r.data[39]);
    CHECK_EQ(0u, rd32(&r.data[40]));
    CHECK_EQ(1514u, rd16(&r.data[44]));
    CHECK_EQ(0u, rd16(&r.data[46]));
    CHECK_EQ(0u, r.data[48]);
    /* NCM functional descriptor: version 1.00, caps 0x21. */
    CHECK_EQ(6u, r.data[49]);
    CHECK_EQ(0x24u, r.data[50]);
    CHECK_EQ(0x1Au, r.data[51]);
    CHECK_EQ(0x0100u, rd16(&r.data[52]));
    CHECK_EQ(0x21u, r.data[54]);
    /* Interrupt IN notification endpoint: 16 bytes, 32 ms. */
    CHECK_EQ(7u, r.data[55]);
    CHECK_EQ(5u, r.data[56]);
    CHECK_EQ(0x81u, r.data[57]);
    CHECK_EQ(3u, r.data[58]);
    CHECK_EQ(16u, rd16(&r.data[59]));
    CHECK_EQ(32u, r.data[61]);
    /* Data interface alt 0: no endpoints. */
    CHECK_EQ(9u, r.data[62]);
    CHECK_EQ(4u, r.data[63]);
    CHECK_EQ(1u, r.data[64]);
    CHECK_EQ(0u, r.data[65]);
    CHECK_EQ(0u, r.data[66]);
    CHECK_EQ(0x0Au, r.data[67]);
    CHECK_EQ(0x00u, r.data[68]);
    CHECK_EQ(0x01u, r.data[69]);
    /* Data interface alt 1: class 0x0A, subclass 0, protocol 1. */
    CHECK_EQ(9u, r.data[71]);
    CHECK_EQ(4u, r.data[72]);
    CHECK_EQ(1u, r.data[73]);
    CHECK_EQ(1u, r.data[74]);
    CHECK_EQ(2u, r.data[75]);
    CHECK_EQ(0x0Au, r.data[76]);
    CHECK_EQ(0x00u, r.data[77]);
    CHECK_EQ(0x01u, r.data[78]);
    /* Bulk IN, bulk OUT, 64 bytes. */
    CHECK_EQ(7u, r.data[80]);
    CHECK_EQ(5u, r.data[81]);
    CHECK_EQ(0x82u, r.data[82]);
    CHECK_EQ(2u, r.data[83]);
    CHECK_EQ(64u, rd16(&r.data[84]));
    CHECK_EQ(7u, r.data[87]);
    CHECK_EQ(5u, r.data[88]);
    CHECK_EQ(0x01u, r.data[89]);
    CHECK_EQ(2u, r.data[90]);
    CHECK_EQ(64u, rd16(&r.data[91]));

    /* MAC address string descriptor "020000120901" (UTF-16). */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR,
        (uint16_t)((NYAUSB_DESC_STRING << 8) | f.ncm.mac_string_index),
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

    /* Enumerate: notify endpoint active, bulk endpoints still disabled. */
    enumerate(&f);
    CHECK_EQ(0u, f.ncm.comm_interface);
    CHECK_EQ(1u, f.ncm.data_interface);
    CHECK_EQ(0x81u, nyausb_ep_address(f.ncm.ep_notify));
    CHECK_EQ(0x82u, nyausb_ep_address(f.ncm.ep_in));
    CHECK_EQ(0x01u, nyausb_ep_address(f.ncm.ep_out));
    CHECK_EQ(1u, f.ncm.active);
    CHECK_EQ(0u, f.ncm.data_active);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->reserved);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->reserved);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->enabled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->reserved);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->enabled);
    CHECK_EQ(NYAUSB_ERR_STATE, nyausb_ncm_send(&f.ncm, frame, 20u));

    /* Data interface alt 1 enables endpoints and queues notifications. */
    expect_data_active(&f);

    /* GET_INTERFACE reports alt 1. */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_IF_IN,
        NYAUSB_REQ_GET_INTERFACE, 0u, f.ncm.data_interface, 1u,
        NULL, 0u, &r));
    CHECK_EQ(1u, r.length);
    CHECK_EQ(1u, r.data[0]);

    /* SET_INTERFACE with alt 2 must stall. */
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_STD_IF_OUT,
        NYAUSB_REQ_SET_INTERFACE, 2u, f.ncm.data_interface, 0u,
        NULL, 0u, &r));

    /* Link state change sends NETWORK_CONNECTION. */
    nyausb_ncm_set_link(&f.ncm, false);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->busy);
    n = read_notification(&f, notif, sizeof(notif));
    CHECK_EQ(8u, n);
    CHECK_EQ(0x00u, notif[1]);
    CHECK_EQ(0u, rd16(&notif[2]));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    nyausb_ncm_set_link(&f.ncm, true);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->busy);
    n = read_notification(&f, notif, sizeof(notif));
    CHECK_EQ(8u, n);
    CHECK_EQ(1u, rd16(&notif[2]));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);

    /* Back to alt 0: bulk endpoints are disabled, TX returns STATE. */
    set_data_alt(&f, 0u);
    CHECK_EQ(0u, f.ncm.data_active);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->enabled);
    CHECK_EQ(NYAUSB_ERR_STATE, nyausb_ncm_send(&f.ncm, frame, 20u));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->enabled);

    /* Notification completion after alt 0 must not restart transfers. */
    set_data_alt(&f, 1u);
    {
        uint8_t tmp[32];
        uint16_t t = 0u;
        CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, tmp, sizeof(tmp),
                          NYAUSB_XFER_ERROR, &t));
    }
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    /* Drain remaining notification(s). */
    while (mock_ep(&f.mock, 0x81u)->busy != 0u) {
        CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, notif, sizeof(notif),
                          NYAUSB_XFER_OK, &transferred));
    }

    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

static void test_control(void)
{
    ncm_fixture_t f;
    vhost_result_t r;
    uint8_t msg[16];
    uint8_t out[64];

    fixture_init(&f);
    enumerate(&f);
    expect_data_active(&f);

    /* GET_NTB_PARAMETERS (28 bytes). */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        0x80u, 0u, f.ncm.comm_interface, 28u, NULL, 0u, &r));
    CHECK_EQ(28u, r.length);
    CHECK_EQ(28u, rd16(&r.data[0]));
    CHECK_EQ(0x0001u, rd16(&r.data[2]));
    CHECK_EQ((uint32_t)NYAUSB_NCM_IN_NTB_MAX, rd32(&r.data[4]));
    CHECK_EQ(4u, rd16(&r.data[8]));
    CHECK_EQ(2u, rd16(&r.data[10]));
    CHECK_EQ(4u, rd16(&r.data[12]));
    CHECK_EQ(0u, rd16(&r.data[14]));
    CHECK_EQ((uint32_t)NYAUSB_NCM_OUT_NTB_MAX, rd32(&r.data[16]));
    CHECK_EQ(4u, rd16(&r.data[20]));
    CHECK_EQ(0u, rd16(&r.data[22]));
    CHECK_EQ(4u, rd16(&r.data[24]));
    CHECK_EQ(6u, rd16(&r.data[26]));

    /* GET_NTB_INPUT_SIZE: 8-byte and 4-byte replies. */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        0x85u, 0u, f.ncm.comm_interface, 8u, NULL, 0u, &r));
    CHECK_EQ(8u, r.length);
    CHECK_EQ((uint32_t)NYAUSB_NCM_IN_NTB_MAX, rd32(&r.data[0]));
    CHECK_EQ(6u, rd16(&r.data[4]));
    CHECK_EQ(0u, rd16(&r.data[6]));
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        0x85u, 0u, f.ncm.comm_interface, 4u, NULL, 0u, &r));
    CHECK_EQ(4u, r.length);
    CHECK_EQ((uint32_t)NYAUSB_NCM_IN_NTB_MAX, rd32(&r.data[0]));
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        0x85u, 0u, f.ncm.comm_interface, 3u, NULL, 0u, &r));

    /* SET_NTB_INPUT_SIZE: below 2048 stalls. */
    wr32(&msg[0], 1024u);
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        0x86u, 0u, f.ncm.comm_interface, 4u, msg, 4u, &r));
    CHECK_EQ(0u, f.ncm.ctrl_pending);

    /* Requested 4096 clamps to compile-time max, datagrams 3 accepted. */
    wr32(&msg[0], 4096u);
    wr16(&msg[4], 3u);
    wr16(&msg[6], 0u);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        0x86u, 0u, f.ncm.comm_interface, 8u, msg, 8u, &r));
    CHECK_EQ((long)NYAUSB_NCM_IN_NTB_MAX, (long)f.ncm.xmit_max_ntb_size);
    CHECK_EQ(3u, f.ncm.xmit_max_datagrams);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        0x85u, 0u, f.ncm.comm_interface, 8u, NULL, 0u, &r));
    CHECK_EQ((uint32_t)NYAUSB_NCM_IN_NTB_MAX, rd32(&r.data[0]));
    CHECK_EQ(3u, rd16(&r.data[4]));

    /* 4-byte SET resets datagram limit to the default. */
    wr32(&msg[0], 2048u);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        0x86u, 0u, f.ncm.comm_interface, 4u, msg, 4u, &r));
    CHECK_EQ(2048, (int)f.ncm.xmit_max_ntb_size);
    CHECK_EQ(6u, f.ncm.xmit_max_datagrams);

    /* Datagram count 0 or above max falls back to the default. */
    wr32(&msg[0], 4096u);
    wr16(&msg[4], 100u);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        0x86u, 0u, f.ncm.comm_interface, 8u, msg, 8u, &r));
    CHECK_EQ(6u, f.ncm.xmit_max_datagrams);
    wr16(&msg[4], 0u);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        0x86u, 0u, f.ncm.comm_interface, 8u, msg, 8u, &r));
    CHECK_EQ(6u, f.ncm.xmit_max_datagrams);

    /* Above 65535 or wrong wLength stalls. */
    wr32(&msg[0], 70000u);
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        0x86u, 0u, f.ncm.comm_interface, 4u, msg, 4u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        0x86u, 0u, f.ncm.comm_interface, 5u, msg, 5u, &r));

    /* SET_ETHERNET_PACKET_FILTER. */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        0x43u, 0x000Eu, f.ncm.comm_interface, 0u, NULL, 0u, &r));
    CHECK_EQ(0x000Eu, f.ncm.packet_filter);
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        0x43u, 0x000Eu, f.ncm.comm_interface, 0u, NULL, 0u, &r));

    /* Direction / interface / unknown request errors. */
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        0x80u, 0u, f.ncm.comm_interface, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        0x80u, 0u, f.ncm.data_interface, 28u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        0x80u, 0u, (uint16_t)(0x0100u | f.ncm.comm_interface), 28u,
        NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        0x40u, 0u, f.ncm.comm_interface, 8u, NULL, 0u, &r));
    memset(out, 0, 8u);
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
        0x00u, 0u, f.ncm.comm_interface, 8u, out, 8u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
        0x86u, 0u, f.ncm.comm_interface, 8u, NULL, 0u, &r));

    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

static void send_out(ncm_fixture_t *f, const uint8_t *data, uint16_t len)
{
    uint16_t transferred = 0u;

    CHECK_EQ(1u, mock_ep(&f->mock, 0x01u)->busy);
    CHECK(vhost_ep_out(&f->dev, &f->mock, 0x01u, data, len,
                       NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(len, transferred);
}

static void build_ntb(uint8_t *ntb, uint16_t block_len)
{
    memset(ntb, 0, 256u);
    wr32(&ntb[0], 0x484D434Eu);      /* NTH16 "NCMH" */
    wr16(&ntb[4], 12u);
    wr16(&ntb[6], 7u);               /* sequence */
    wr16(&ntb[8], block_len);
    wr16(&ntb[10], 12u);             /* wNdpIndex */
    wr32(&ntb[12], 0x304D434Eu);     /* NDP16 "NCM0" */
    wr16(&ntb[16], 20u);             /* 8 + 2 entries + terminator */
    wr16(&ntb[18], 0u);
}

static void test_bulk(void)
{
    ncm_fixture_t f;
    uint8_t frame[61];
    uint8_t frame2[36];
    uint8_t ntb[256];
    uint8_t out[160];
    uint16_t transferred = 0u;
    uint16_t i;

    fixture_init(&f);
    enumerate(&f);
    expect_data_active(&f);

    for (i = 0u; i < (uint16_t)sizeof(frame); i++) {
        frame[i] = (uint8_t)(0x30u + i);
    }
    for (i = 0u; i < (uint16_t)sizeof(frame2); i++) {
        frame2[i] = (uint8_t)(0x80u + i);
    }

    /* Device -> host: 60-byte frame, NTB = 28 + 60 = 88 bytes. */
    CHECK(!nyausb_ncm_tx_busy(&f.ncm));
    CHECK_EQ(NYAUSB_OK, nyausb_ncm_send(&f.ncm, frame, 60u));
    CHECK(nyausb_ncm_tx_busy(&f.ncm));
    CHECK_EQ(NYAUSB_ERR_BUSY, nyausb_ncm_send(&f.ncm, frame, 60u));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(88u, transferred);
    CHECK_EQ(0x484D434Eu, rd32(&out[0]));
    CHECK_EQ(12u, rd16(&out[4]));
    CHECK_EQ(0u, rd16(&out[6]));
    CHECK_EQ(88u, rd16(&out[8]));
    CHECK_EQ(12u, rd16(&out[10]));
    CHECK_EQ(0x304D434Eu, rd32(&out[12]));
    CHECK_EQ(16u, rd16(&out[16]));
    CHECK_EQ(0u, rd16(&out[18]));
    CHECK_EQ(28u, rd16(&out[20]));
    CHECK_EQ(60u, rd16(&out[22]));
    CHECK_EQ(0u, rd16(&out[24]));
    CHECK_EQ(0u, rd16(&out[26]));
    CHECK_MEM(frame, &out[28], 60u);
    CHECK(!nyausb_ncm_tx_busy(&f.ncm));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(1u, f.ncm.tx_frames);

    /* Device -> host: 36 bytes -> NTB exactly 64 bytes -> trailing ZLP. */
    CHECK_EQ(NYAUSB_OK, nyausb_ncm_send(&f.ncm, frame2, 36u));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(64u, mock_ep(&f.mock, 0x82u)->len);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(64u, transferred);
    CHECK_EQ(0x484D434Eu, rd32(&out[0]));
    CHECK_EQ(1u, rd16(&out[6]));     /* sequence incremented */
    CHECK_EQ(64u, rd16(&out[8]));
    CHECK_EQ(28u, rd16(&out[20]));
    CHECK_EQ(36u, rd16(&out[22]));
    CHECK_MEM(frame2, &out[28], 36u);
    /* ZLP is pending now. */
    CHECK(nyausb_ncm_tx_busy(&f.ncm));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->len);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(0u, transferred);
    CHECK(!nyausb_ncm_tx_busy(&f.ncm));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(2u, f.ncm.tx_frames);

    /* Device -> host: 61 bytes -> 3 bytes of padding to 4-byte alignment. */
    CHECK_EQ(NYAUSB_OK, nyausb_ncm_send(&f.ncm, frame, 61u));
    CHECK_EQ(92u, mock_ep(&f.mock, 0x82u)->len);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(92u, transferred);
    CHECK_EQ(92u, rd16(&out[8]));
    CHECK_EQ(61u, rd16(&out[22]));
    CHECK_MEM(frame, &out[28], 60u);
    CHECK_EQ(0x30u + 60u, out[88]);
    CHECK_EQ(0u, out[89]);
    CHECK_EQ(0u, out[90]);
    CHECK_EQ(0u, out[91]);
    CHECK(!nyausb_ncm_tx_busy(&f.ncm));

    /* Host -> device: two datagrams in one NTB16. */
    build_ntb(ntb, 112u);
    wr16(&ntb[20], 32u);
    wr16(&ntb[22], 60u);
    wr16(&ntb[24], 92u);
    wr16(&ntb[26], 20u);
    memcpy(&ntb[32], frame, 60u);
    memcpy(&ntb[92], frame2, 20u);
    send_out(&f, ntb, 112u);
    CHECK_EQ(2u, f.rx_calls);
    CHECK_EQ(60u, f.first_len);
    CHECK_MEM(frame, f.first_frame, 60u);
    CHECK_EQ(20u, f.last_len);
    CHECK_MEM(frame2, f.last_frame, 20u);
    CHECK_EQ(2u, f.ncm.rx_frames);
    CHECK_EQ(0u, f.ncm.rx_ntb_errors);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ((long)NYAUSB_NCM_OUT_NTB_MAX, (long)mock_ep(&f.mock, 0x01u)->len);

    /* Invalid NTB: bad NDP signature. */
    wr32(&ntb[12], 0xDEADBEEFu);
    send_out(&f, ntb, 112u);
    CHECK_EQ(2u, f.rx_calls);
    CHECK_EQ(1u, f.ncm.rx_ntb_errors);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* Invalid NTB: block length larger than the transfer. */
    wr32(&ntb[12], 0x304D434Eu);
    wr16(&ntb[8], 200u);
    send_out(&f, ntb, 112u);
    CHECK_EQ(2u, f.rx_calls);
    CHECK_EQ(2u, f.ncm.rx_ntb_errors);

    /* Invalid NTB: missing terminator (last pointer entry non-zero). */
    wr16(&ntb[8], 112u);
    wr16(&ntb[16], 16u); /* NDP: one entry plus the last (terminator) slot */
    wr16(&ntb[24], 32u);
    wr16(&ntb[26], 20u);
    send_out(&f, ntb, 112u);
    CHECK_EQ(2u, f.rx_calls);
    CHECK_EQ(3u, f.ncm.rx_ntb_errors);

    /* Invalid NTB: datagram overlaps the NDP table. */
    wr16(&ntb[16], 20u);
    wr16(&ntb[28], 0u);
    wr16(&ntb[30], 0u);
    wr16(&ntb[24], 92u);
    wr16(&ntb[26], 20u);
    wr16(&ntb[20], 16u);
    wr16(&ntb[22], 20u);
    send_out(&f, ntb, 112u);
    CHECK_EQ(2u, f.rx_calls);
    CHECK_EQ(4u, f.ncm.rx_ntb_errors);

    /* Invalid NTB: runt datagram (< 14 bytes). */
    wr16(&ntb[20], 32u);
    wr16(&ntb[22], 10u);
    send_out(&f, ntb, 112u);
    CHECK_EQ(2u, f.rx_calls);
    CHECK_EQ(5u, f.ncm.rx_ntb_errors);

    /* ZLP on bulk OUT is ignored and reception is re-armed. */
    send_out(&f, NULL, 0u);
    CHECK_EQ(2u, f.rx_calls);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* Valid NTB again after errors: wBlockLength = 0 uses transfer length. */
    wr16(&ntb[20], 32u);
    wr16(&ntb[22], 60u);
    wr16(&ntb[24], 92u);
    wr16(&ntb[26], 20u);
    wr16(&ntb[8], 0u);
    send_out(&f, ntb, 112u);
    CHECK_EQ(4u, f.rx_calls);
    CHECK_EQ(5u, f.ncm.rx_ntb_errors);
    CHECK_EQ(4u, f.ncm.rx_frames);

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

    /* Short small-packet NTB (single 20-byte frame, 48 bytes total). */
    memset(ntb, 0, 48u);
    wr32(&ntb[0], 0x484D434Eu);
    wr16(&ntb[4], 12u);
    wr16(&ntb[6], 1u);
    wr16(&ntb[8], 48u);
    wr16(&ntb[10], 12u);
    wr32(&ntb[12], 0x314D434Eu); /* NCM1 also accepted */
    wr16(&ntb[16], 16u);
    wr16(&ntb[18], 0u);
    wr16(&ntb[20], 28u);
    wr16(&ntb[22], 20u);
    memcpy(&ntb[28], frame2, 20u);
    send_out(&f, ntb, 48u);
    CHECK_EQ(5u, f.rx_calls);
    CHECK_EQ(20u, f.last_len);
    CHECK_MEM(frame2, f.last_frame, 20u);

    /* Deconfigure / reset state. */
    set_data_alt(&f, 0u);
    CHECK_EQ(0u, f.ncm.data_active);
    CHECK_EQ(NYAUSB_ERR_STATE, nyausb_ncm_send(&f.ncm, frame, 60u));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->enabled);

    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

static void test_os_descriptors(void)
{
    ncm_fixture_t f;
    vhost_result_t r;

    fixture_init(&f);
    enumerate(&f);

    /* Microsoft OS string descriptor at index 0xEE. */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR,
        (uint16_t)((NYAUSB_DESC_STRING << 8) | 0xEEu), 0u, 18u,
        NULL, 0u, &r));
    CHECK_EQ(18u, r.length);
    CHECK_EQ(0x03u, r.data[1]);
    {
        static const uint8_t msft[] = {
            'M', 0u, 'S', 0u, 'F', 0u, 'T', 0u, '1', 0u, '0', 0u, '0', 0u
        };
        CHECK_MEM(msft, &r.data[2], sizeof(msft));
    }
    CHECK_EQ(0x01u, r.data[16]);
    CHECK_EQ(0x00u, r.data[17]);

    /* Extended Compatible ID: "WINNCM" for usbncm.inf. */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, 0xC0u, 0x01u,
        0x0000u, 0x0004u, 40u, NULL, 0u, &r));
    CHECK_EQ(40u, r.length);
    CHECK_EQ(40u, rd32(&r.data[0]));
    CHECK_EQ(0x00u, r.data[4]);
    CHECK_EQ(0x01u, r.data[5]);
    CHECK_EQ(0x04u, r.data[6]);
    CHECK_EQ(1u, r.data[8]);
    CHECK_EQ(f.ncm.comm_interface, r.data[16]);
    CHECK_EQ(0x01u, r.data[17]);
    CHECK_MEM("WINNCM", &r.data[18], 6u);
    CHECK_EQ(0u, r.data[24]);
    CHECK_EQ(0u, r.data[25]);
    CHECK_EQ(0u, r.data[26]);
    CHECK_EQ(0u, r.data[39]);

    /* Extended Properties: empty list. */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, 0xC1u, 0x01u,
        0x0000u, 0x0005u, 10u, NULL, 0u, &r));
    CHECK_EQ(10u, r.length);
    CHECK_EQ(10u, rd32(&r.data[0]));
    CHECK_EQ(0u, rd16(&r.data[8]));

    /* Wrong vendor code / index stalls. */
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, 0xC0u, 0x02u,
        0x0000u, 0x0004u, 40u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, 0xC1u, 0x01u,
        0x0000u, 0x0001u, 10u, NULL, 0u, &r));

    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

int main(void)
{
    RUN_TEST(test_descriptors);
    RUN_TEST(test_control);
    RUN_TEST(test_bulk);
    RUN_TEST(test_os_descriptors);
    printf("\n%d failure(s)\n", g_failures);
    return (g_failures == 0) ? 0 : 1;
}
