/*
 * nyausb host tests: backend conformance device (vendor loopback function).
 */
#include <string.h>

#include "nyausb/nyausb.h"
#include "mock_backend.h"
#include "vhost.h"
#include "test_harness.h"
#include "conformance_device.h"

#define RT_STD_DEV_IN ((uint8_t)0x80u)
#define RT_STD_DEV_OUT ((uint8_t)0x00u)
#define RT_STD_EP_IN ((uint8_t)0x82u)
#define RT_STD_EP_OUT ((uint8_t)0x02u)
#define RT_VENDOR_IF_IN ((uint8_t)0xC1u)
#define RT_VENDOR_IF_OUT ((uint8_t)0x41u)

typedef struct conf_fixture {
    mock_backend_t mock;
    nyausb_device_t dev;
    nyausb_conformance_t conf;
    nyausb_function_t *fns[1];
    nyausb_device_config_t cfg;
} conf_fixture_t;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static nyausb_device_config_t make_config(void)
{
    nyausb_device_config_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    cfg.vid = 0x1209u;
    cfg.pid = 0x0002u;
    cfg.bcd_device = 0x0100u;
    cfg.max_power = 50u;
    cfg.manufacturer = rom_str("TestMfg");
    cfg.product = rom_str("Conformance");
    cfg.serial = rom_str("CONF1");
    return cfg;
}

static void fixture_init(conf_fixture_t *f)
{
    memset(f, 0, sizeof(*f));
    mock_backend_init(&f->mock);
    nyausb_conformance_init(&f->conf);
    f->fns[0] = &f->conf.function;
    f->cfg = make_config();
    CHECK_EQ(NYAUSB_OK,
             nyausb_init(&f->dev, &f->mock.backend, &f->cfg, f->fns, 1u));
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f->dev, true));
}

static void fixture_deinit(conf_fixture_t *f)
{
    nyausb_deinit(&f->dev);
    CHECK_EQ(0u, f->mock.event_overflow);
}

static void enumerate_configured(conf_fixture_t *f)
{
    vhost_result_t r;

    vhost_reset(&f->dev, &f->mock);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f->dev, &f->mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0100u, 0u, 18u, NULL, 0u,
                           &r));
    CHECK_EQ(18u, r.length);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_ADDRESS, 9u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK(nyausb_is_configured(&f->dev));
}

static void get_info(conf_fixture_t *f, uint8_t info[16])
{
    vhost_result_t r;

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f->dev, &f->mock, RT_VENDOR_IF_IN,
                           NYAUSB_CONFORMANCE_REQ_GET_INFO, 0u, 0u, 16u, NULL,
                           0u, &r));
    CHECK_EQ(16u, r.length);
    memcpy(info, r.data, 16u);
}

static uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void test_conformance_descriptors_and_ping(void)
{
    conf_fixture_t f;
    vhost_result_t r;
    uint8_t info[16];

    fixture_init(&f);
    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL, 0u,
                           &r));
    CHECK_EQ(39u, r.length);
    CHECK_EQ(39u, r.data[2]);
    CHECK_EQ(1u, r.data[4]);

    /* Interface: vendor class, 3 endpoints, no IAD. */
    CHECK_EQ(9u, r.data[9]);
    CHECK_EQ(NYAUSB_DESC_INTERFACE, r.data[10]);
    CHECK_EQ(0u, r.data[11]);
    CHECK_EQ(0u, r.data[12]);
    CHECK_EQ(3u, r.data[13]);
    CHECK_EQ(0xFFu, r.data[14]);
    CHECK_EQ(0u, r.data[15]);
    CHECK_EQ(0u, r.data[16]);
    CHECK_EQ(0u, r.data[17]);

    /* bulk OUT 64 */
    CHECK_EQ(7u, r.data[18]);
    CHECK_EQ(NYAUSB_DESC_ENDPOINT, r.data[19]);
    CHECK_EQ(0x01u, r.data[20]);
    CHECK_EQ(NYAUSB_EP_TYPE_BULK, r.data[21]);
    CHECK_EQ(64u, r.data[22]);
    CHECK_EQ(0u, r.data[23]);
    CHECK_EQ(0u, r.data[24]);

    /* bulk IN 64 */
    CHECK_EQ(7u, r.data[25]);
    CHECK_EQ(NYAUSB_DESC_ENDPOINT, r.data[26]);
    CHECK_EQ(0x81u, r.data[27]);
    CHECK_EQ(NYAUSB_EP_TYPE_BULK, r.data[28]);
    CHECK_EQ(64u, r.data[29]);
    CHECK_EQ(0u, r.data[30]);
    CHECK_EQ(0u, r.data[31]);

    /* interrupt IN 8, interval 8 */
    CHECK_EQ(7u, r.data[32]);
    CHECK_EQ(NYAUSB_DESC_ENDPOINT, r.data[33]);
    CHECK_EQ(0x82u, r.data[34]);
    CHECK_EQ(NYAUSB_EP_TYPE_INTERRUPT, r.data[35]);
    CHECK_EQ(8u, r.data[36]);
    CHECK_EQ(0u, r.data[37]);
    CHECK_EQ(8u, r.data[38]);

    CHECK_EQ(0u, f.conf.interface);
    CHECK_EQ(0x01u, nyausb_ep_address(f.conf.ep_out));
    CHECK_EQ(0x81u, nyausb_ep_address(f.conf.ep_in));
    CHECK_EQ(0x82u, nyausb_ep_address(f.conf.ep_int));

    /* PING before configuration. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN,
                           NYAUSB_CONFORMANCE_REQ_PING, 0u, 0u, 16u, NULL, 0u,
                           &r));
    CHECK_EQ(16u, r.length);
    CHECK_MEM(NYAUSB_CONFORMANCE_SIGNATURE, r.data, 16u);

    /* Partial PING reply. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN,
                           NYAUSB_CONFORMANCE_REQ_PING, 0u, 0u, 8u, NULL, 0u,
                           &r));
    CHECK_EQ(8u, r.length);
    CHECK_MEM("NYAUSB-C", r.data, 8u);

    /* Invalid interface/request. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN,
                           NYAUSB_CONFORMANCE_REQ_PING, 0u, 1u, 16u, NULL, 0u,
                           &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN,
                           NYAUSB_CONFORMANCE_REQ_PING, 0u, 0x0100u, 16u, NULL,
                           0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN, 0x55u, 0u, 0u, 16u,
                           NULL, 0u, &r));

    enumerate_configured(&f);
    CHECK_EQ(1u, f.conf.active);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->enabled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);

    get_info(&f, info);
    CHECK_EQ(NYAUSB_CONFORMANCE_VERSION, info[0]);
    CHECK_EQ(0u, rd_le16(&info[2]));  /* mode */
    CHECK_EQ(0u, rd_le16(&info[4]));  /* payload length */
    CHECK_EQ(0u, rd_le16(&info[6]));  /* echo ring */
    CHECK_EQ(0u, rd_le32(&info[8]));  /* accepted payloads */
    CHECK_EQ(0u, rd_le32(&info[12])); /* bulk OUT count */

    fixture_deinit(&f);
}

static void test_conformance_control_payload(void)
{
    conf_fixture_t f;
    vhost_result_t r;
    uint8_t info[16];
    uint8_t tx[256];
    uint8_t short_data[5] = {0x10u, 0x11u, 0x12u, 0x13u, 0x14u};
    unsigned int i;

    for (i = 0u; i < (unsigned int)sizeof(tx); i++) {
        tx[i] = (uint8_t)(i * 11u + 1u);
    }
    fixture_init(&f);
    vhost_reset(&f.dev, &f.mock);

    /* 4-byte payload. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT,
                           NYAUSB_CONFORMANCE_REQ_SET_PAYLOAD, 0u, 0u, 4u, tx,
                           4u, &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN,
                           NYAUSB_CONFORMANCE_REQ_GET_PAYLOAD, 0u, 0u, 32u,
                           NULL, 0u, &r));
    CHECK_EQ(4u, r.length);
    CHECK_EQ(1u, r.packet_count);
    CHECK_MEM(tx, r.data, 4u);

    get_info(&f, info);
    CHECK_EQ(4u, rd_le16(&info[4]));
    CHECK_EQ(1u, rd_le32(&info[8]));
    CHECK_EQ(0u, rd_le32(&info[12]));

    /* 200 bytes: multi-packet control OUT and IN. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT,
                           NYAUSB_CONFORMANCE_REQ_SET_PAYLOAD, 0u, 0u, 200u, tx,
                           200u, &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN,
                           NYAUSB_CONFORMANCE_REQ_GET_PAYLOAD, 0u, 0u, 255u,
                           NULL, 0u, &r));
    CHECK_EQ(200u, r.length);
    CHECK_EQ(4u, r.packet_count);
    CHECK_EQ(64u, r.packet_lengths[0]);
    CHECK_EQ(64u, r.packet_lengths[1]);
    CHECK_EQ(64u, r.packet_lengths[2]);
    CHECK_EQ(8u, r.packet_lengths[3]);
    CHECK_MEM(tx, r.data, 200u);

    get_info(&f, info);
    CHECK_EQ(200u, rd_le16(&info[4]));
    CHECK_EQ(2u, rd_le32(&info[8]));

    /* 256 bytes: GET with wLength=300 needs a terminating ZLP. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT,
                           NYAUSB_CONFORMANCE_REQ_SET_PAYLOAD, 0u, 0u, 256u, tx,
                           256u, &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN,
                           NYAUSB_CONFORMANCE_REQ_GET_PAYLOAD, 0u, 0u, 300u,
                           NULL, 0u, &r));
    CHECK_EQ(256u, r.length);
    CHECK_EQ(5u, r.packet_count);
    CHECK_EQ(64u, r.packet_lengths[0]);
    CHECK_EQ(64u, r.packet_lengths[1]);
    CHECK_EQ(64u, r.packet_lengths[2]);
    CHECK_EQ(64u, r.packet_lengths[3]);
    CHECK_EQ(0u, r.packet_lengths[4]);
    CHECK_MEM(tx, r.data, 256u);

    get_info(&f, info);
    CHECK_EQ(256u, rd_le16(&info[4]));
    CHECK_EQ(3u, rd_le32(&info[8]));

    /* wLength=257 exceeds the receive buffer: stall before data. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT,
                           NYAUSB_CONFORMANCE_REQ_SET_PAYLOAD, 0u, 0u, 257u, tx,
                           8u, &r));

    /* REJECT_DATA receives the data stage and stalls in control_data. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT,
                           NYAUSB_CONFORMANCE_REQ_REJECT_DATA, 0u, 0u, 10u, tx,
                           10u, &r));

    /* Previous payload and counters must be unchanged. */
    get_info(&f, info);
    CHECK_EQ(256u, rd_le16(&info[4]));
    CHECK_EQ(3u, rd_le32(&info[8]));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN,
                           NYAUSB_CONFORMANCE_REQ_GET_PAYLOAD, 0u, 0u, 256u,
                           NULL, 0u, &r));
    CHECK_EQ(256u, r.length);
    CHECK_MEM(tx, r.data, 256u);

    /* STALL request. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN,
                           NYAUSB_CONFORMANCE_REQ_STALL, 0u, 0u, 8u, NULL, 0u,
                           &r));

    /* Short OUT data stage: 5 of 20 requested bytes, accepted as 5. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT,
                           NYAUSB_CONFORMANCE_REQ_SET_PAYLOAD, 0u, 0u, 20u,
                           short_data, 5u, &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN,
                           NYAUSB_CONFORMANCE_REQ_GET_PAYLOAD, 0u, 0u, 16u,
                           NULL, 0u, &r));
    CHECK_EQ(5u, r.length);
    CHECK_MEM(short_data, r.data, 5u);

    /* Zero-length OUT data stage (host sends ZLP). */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT,
                           NYAUSB_CONFORMANCE_REQ_SET_PAYLOAD, 0u, 0u, 8u, tx,
                           0u, &r));
    get_info(&f, info);
    CHECK_EQ(0u, rd_le16(&info[4]));
    CHECK_EQ(5u, rd_le32(&info[8]));
    /* GET_PAYLOAD with zero-length data stage: ZLP then status OUT. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN,
                           NYAUSB_CONFORMANCE_REQ_GET_PAYLOAD, 0u, 0u, 16u,
                           NULL, 0u, &r));
    CHECK_EQ(0u, r.length);
    CHECK_EQ(1u, r.packet_count);
    CHECK_EQ(0u, r.packet_lengths[0]);

    /* Wrong interface on OUT. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT,
                           NYAUSB_CONFORMANCE_REQ_SET_PAYLOAD, 0u, 1u, 4u, tx,
                           4u, &r));

    fixture_deinit(&f);
}

static void check_pattern_case(conf_fixture_t *f, uint16_t n,
                               uint16_t w_length, uint16_t expected_len,
                               const uint8_t *expected_packets,
                               uint8_t expected_packet_count)
{
    vhost_result_t r;
    unsigned int i;

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f->dev, &f->mock, RT_VENDOR_IF_IN,
                           NYAUSB_CONFORMANCE_REQ_READ_PATTERN, n, 0u, w_length,
                           NULL, 0u, &r));
    CHECK_EQ(expected_len, r.length);
    CHECK_EQ(expected_packet_count, r.packet_count);
    for (i = 0u; i < expected_packet_count; i++) {
        CHECK_EQ(expected_packets[i], r.packet_lengths[i]);
    }
    for (i = 0u; i < expected_len; i++) {
        CHECK_EQ(nyausb_conformance_pattern((uint16_t)i), r.data[i]);
    }
}

static void test_conformance_read_pattern(void)
{
    conf_fixture_t f;
    const uint8_t p64_zlp[2] = {64u, 0u};
    const uint8_t p64[1] = {64u};
    const uint8_t p63[1] = {63u};
    const uint8_t p128_zlp[3] = {64u, 64u, 0u};
    const uint8_t p300[5] = {64u, 64u, 64u, 64u, 44u};
    const uint8_t p0[1] = {0u};
    const uint8_t p100[2] = {64u, 36u};
    const uint8_t p256[4] = {64u, 64u, 64u, 64u};
    const uint8_t p130[3] = {64u, 64u, 2u};

    fixture_init(&f);
    vhost_reset(&f.dev, &f.mock);

    check_pattern_case(&f, 64u, 255u, 64u, p64_zlp, 2u);
    check_pattern_case(&f, 64u, 64u, 64u, p64, 1u);
    check_pattern_case(&f, 64u, 65u, 64u, p64_zlp, 2u);
    check_pattern_case(&f, 63u, 255u, 63u, p63, 1u);
    check_pattern_case(&f, 128u, 200u, 128u, p128_zlp, 3u);
    check_pattern_case(&f, 300u, 300u, 300u, p300, 5u);
    check_pattern_case(&f, 0u, 10u, 0u, p0, 1u);
    check_pattern_case(&f, 200u, 100u, 100u, p100, 2u);
    check_pattern_case(&f, 256u, 256u, 256u, p256, 4u);
    check_pattern_case(&f, 130u, 255u, 130u, p130, 3u);

    fixture_deinit(&f);
}

static void test_conformance_loopback_and_backpressure(void)
{
    conf_fixture_t f;
    vhost_result_t r;
    uint8_t info[16];
    uint8_t bulk[9u * 64u];
    uint8_t out[64];
    uint8_t int_packet[8];
    uint32_t out_before;
    uint16_t transferred;
    unsigned int i;
    unsigned int k;

    for (i = 0u; i < (unsigned int)sizeof(bulk); i++) {
        bulk[i] = (uint8_t)(i * 7u + 0x21u);
    }
    fixture_init(&f);
    enumerate_configured(&f);
    CHECK_EQ(0u, f.conf.interface);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* 10-byte echo. */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, bulk, 10u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(10u, transferred);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(10u, mock_ep(&f.mock, 0x81u)->len);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->flags);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(10u, transferred);
    CHECK_MEM(bulk, out, 10u);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* 5-byte echo and zero-length OUT (no IN transfer). */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, bulk + 10, 5u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(5u, transferred);
    CHECK_MEM(bulk + 10, out, 5u);

    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, bulk, 0u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(0u, transferred);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* DISCARD_RX mode: OUT transfers succeed, no echo is queued. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT,
                           NYAUSB_CONFORMANCE_REQ_SET_MODE,
                           NYAUSB_CONFORMANCE_MODE_DISCARD_RX, 0u, 0u, NULL, 0u,
                           &r));
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, bulk, 10u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    get_info(&f, info);
    CHECK_EQ(NYAUSB_CONFORMANCE_MODE_DISCARD_RX, rd_le16(&info[2]));
    CHECK_EQ(0u, rd_le16(&info[6]));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT,
                           NYAUSB_CONFORMANCE_REQ_SET_MODE, 0u, 0u, 0u, NULL, 0u,
                           &r));

    /* 64-byte echo: backend must receive NYAUSB_XFER_ZLP. */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, bulk, 64u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(64u, mock_ep(&f.mock, 0x81u)->len);
    CHECK_EQ(NYAUSB_XFER_ZLP, mock_ep(&f.mock, 0x81u)->flags);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(64u, transferred);
    CHECK_MEM(bulk, out, 64u);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* 64 + 36 queued while the first echo packet is pending on IN. */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, bulk, 64u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, bulk + 64, 36u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(64u, mock_ep(&f.mock, 0x81u)->len);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(64u, transferred);
    CHECK_MEM(bulk, out, 64u);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(36u, mock_ep(&f.mock, 0x81u)->len);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->flags);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(36u, transferred);
    CHECK_MEM(bulk + 64, out, 36u);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /*
     * Backpressure: 9 OUT packets are accepted (one is in the pending IN
     * transfer, 8 fill the 512-byte ring); the 10th gets no armed OUT buffer.
     */
    get_info(&f, info);
    out_before = rd_le32(&info[12]);
    for (k = 0u; k < 9u; k++) {
        CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, bulk + (k * 64u), 64u,
                           NYAUSB_XFER_OK, &transferred));
        CHECK_EQ(64u, transferred);
        if (k < 8u) {
            CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
        }
    }
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK(!vhost_ep_out(&f.dev, &f.mock, 0x01u, bulk, 64u, NYAUSB_XFER_OK,
                        &transferred));
    get_info(&f, info);
    CHECK_EQ(NYAUSB_CONFORMANCE_RX_BUFFER_SIZE, rd_le16(&info[6]));
    CHECK_EQ(out_before + 9u, rd_le32(&info[12]));

    /*
     * Drain 9 echo packets. The first packet was alone when its IN transfer
     * started, so it carries the ZLP flag; the last one also empties the ring.
     * Middle packets do not need a ZLP.
     */
    for (k = 0u; k < 9u; k++) {
        CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->busy);
        CHECK_EQ(64u, mock_ep(&f.mock, 0x81u)->len);
        CHECK_EQ((k == 0u || k == 8u) ? NYAUSB_XFER_ZLP : 0u,
                 mock_ep(&f.mock, 0x81u)->flags);
        CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, out, (uint16_t)sizeof(out),
                          NYAUSB_XFER_OK, &transferred));
        CHECK_EQ(64u, transferred);
        CHECK_MEM(bulk + (k * 64u), out, 64u);
    }
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    get_info(&f, info);
    CHECK_EQ(0u, rd_le16(&info[6]));

    /* After draining, OUT works again. */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, bulk + 128, 64u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(64u, transferred);
    CHECK_MEM(bulk + 128, out, 64u);

    /* Periodic interrupt IN on SOF. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT,
                           NYAUSB_CONFORMANCE_REQ_SET_MODE,
                           NYAUSB_CONFORMANCE_MODE_PERIODIC_INT, 0u, 0u, NULL,
                           0u, &r));
    CHECK(vhost_sof(&f.dev, &f.mock, 100u));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(8u, mock_ep(&f.mock, 0x82u)->len);
    memset(int_packet, 0xAA, sizeof(int_packet));
    memcpy(int_packet, mock_ep(&f.mock, 0x82u)->buf, 8u);
    CHECK_EQ(0xC0u, int_packet[0]);
    CHECK_EQ(0u, int_packet[1]);
    CHECK_EQ(0u, int_packet[2]);
    CHECK_EQ(0x0Fu, int_packet[3]);
    CHECK_EQ(0u, int_packet[4]);

    /* SOF while interrupt endpoint is busy does not overwrite the packet. */
    CHECK(vhost_sof(&f.dev, &f.mock, 101u));
    CHECK_EQ(0u, ((const uint8_t *)mock_ep(&f.mock, 0x82u)->buf)[1]);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(8u, transferred);
    CHECK_MEM(int_packet, out, 8u);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);

    CHECK(vhost_sof(&f.dev, &f.mock, 102u));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    memcpy(int_packet, mock_ep(&f.mock, 0x82u)->buf, 8u);
    CHECK_EQ(0xC0u, int_packet[0]);
    CHECK_EQ(1u, int_packet[1]); /* next counter value */
    CHECK_EQ(0u, int_packet[2]);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(8u, transferred);

    /* Disable periodic notifications. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT,
                           NYAUSB_CONFORMANCE_REQ_SET_MODE, 0u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK(vhost_sof(&f.dev, &f.mock, 103u));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);

    /* Halt/clear bulk OUT: armed transfer is cancelled and re-armed. */
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_SET_FEATURE, 0u, 0x01u, 0u, NULL, 0u, &r));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->stalled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK(!vhost_ep_out(&f.dev, &f.mock, 0x01u, bulk, 4u, NYAUSB_XFER_OK,
                        &transferred));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_IN,
                           NYAUSB_REQ_GET_STATUS, 0u, 0x01u, 2u, NULL, 0u, &r));
    CHECK_EQ(1u, r.data[0]);
    CHECK_EQ(0u, r.data[1]);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_CLEAR_FEATURE, 0u, 0x01u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->stalled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, bulk, 8u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(8u, transferred);
    CHECK_MEM(bulk, out, 8u);

    /* Halt IN while data is queued: echo waits in the ring, clears on halt. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_SET_FEATURE, 0u, 0x81u, 0u, NULL, 0u, &r));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->stalled);
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, bulk + 16, 7u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_CLEAR_FEATURE, 0u, 0x81u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->stalled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(7u, mock_ep(&f.mock, 0x81u)->len);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(7u, transferred);
    CHECK_MEM(bulk + 16, out, 7u);

    /* Halt IN with a transfer in flight cancels it; the chunk is lost. */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, bulk, 64u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(64u, mock_ep(&f.mock, 0x81u)->len);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_SET_FEATURE, 0u, 0x81u, 0u, NULL, 0u, &r));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->stalled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK(!vhost_ep_in(&f.dev, &f.mock, 0x81u, out, (uint16_t)sizeof(out),
                       NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_CLEAR_FEATURE, 0u, 0x81u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, bulk + 32, 16u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(16u, transferred);
    CHECK_MEM(bulk + 32, out, 16u);

    /* Reset clears function state; re-enumeration restores echo. */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, bulk, 32u, NYAUSB_XFER_OK,
                       &transferred));
    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(0u, f.conf.active);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->enabled);

    enumerate_configured(&f);
    CHECK_EQ(1u, f.conf.active);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    get_info(&f, info);
    CHECK_EQ(0u, rd_le16(&info[2]));
    CHECK_EQ(0u, rd_le16(&info[6]));
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, bulk + 48, 4u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(4u, transferred);
    CHECK_MEM(bulk + 48, out, 4u);

    fixture_deinit(&f);
}

int main(void)
{
    RUN_TEST(test_conformance_descriptors_and_ping);
    RUN_TEST(test_conformance_control_payload);
    RUN_TEST(test_conformance_read_pattern);
    RUN_TEST(test_conformance_loopback_and_backpressure);

    printf("\n%d failure(s)\n", g_failures);
    return (g_failures == 0) ? 0 : 1;
}
