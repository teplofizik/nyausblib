/* nyausb host tests: RNDIS function. */
#include <string.h>

#include "nyausb/nyausb.h"
#include "mock_backend.h"
#include "vhost.h"
#include "test_harness.h"

#define RT_STD_DEV_IN ((uint8_t)0x80u)
#define RT_STD_DEV_OUT ((uint8_t)0x00u)
#define RT_CLASS_IF_OUT ((uint8_t)0x21u)
#define RT_CLASS_IF_IN ((uint8_t)0xA1u)

typedef struct rndis_fixture {
    mock_backend_t mock;
    nyausb_device_t dev;
    nyausb_rndis_t rndis;
    nyausb_function_t *fns[1];
    nyausb_device_config_t cfg;

    uint32_t rx_calls;
    uint8_t last_frame[NYAUSB_RNDIS_FRAME_MAX];
    uint16_t last_frame_len;
} rndis_fixture_t;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void cb_frame_rx(nyausb_rndis_t *r, void *user,
                        const uint8_t *frame, uint16_t len)
{
    rndis_fixture_t *f = (rndis_fixture_t *)user;
    (void)r;
    f->rx_calls++;
    f->last_frame_len = len;
    if (len > (uint16_t)sizeof(f->last_frame)) {
        len = (uint16_t)sizeof(f->last_frame);
    }
    memcpy(f->last_frame, frame, len);
}

static void fixture_init(rndis_fixture_t *f)
{
    nyausb_rndis_config_t rc;
    nyausb_rndis_callbacks_t cb;
    static const uint8_t mac[6] = { 0x02u, 0x00u, 0x00u,
                                    0x12u, 0x09u, 0x01u };

    memset(f, 0, sizeof(*f));
    mock_backend_init(&f->mock);
    nyausb_rndis_config_defaults(&rc);
    memcpy(rc.mac, mac, 6u);
    rc.interface_string = rom_str("RNDIS");
    memset(&cb, 0, sizeof(cb));
    cb.frame_rx = cb_frame_rx;
    nyausb_rndis_init(&f->rndis, f, &rc, &cb);
    f->fns[0] = &f->rndis.function;
    memset(&f->cfg, 0, sizeof(f->cfg));
    f->cfg.vid = 0x1209u;
    f->cfg.pid = 0x000Au;
    f->cfg.device_class = 0xEFu;
    f->cfg.device_subclass = 0x02u;
    f->cfg.device_protocol = 0x01u;
    f->cfg.max_power = 50u;
    f->cfg.manufacturer = rom_str("TestMfg");
    f->cfg.product = rom_str("RNDIS Test");
    f->cfg.serial = rom_str("RND42");
    CHECK_EQ(NYAUSB_OK,
             nyausb_init(&f->dev, &f->mock.backend, &f->cfg, f->fns, 1u));
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f->dev, true));
}

static void enumerate(rndis_fixture_t *f)
{
    vhost_result_t r;
    vhost_reset(&f->dev, &f->mock);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR, 0x0100u, 0u, 18u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
        NYAUSB_REQ_SET_ADDRESS, 9u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
        NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u, &r));
    CHECK(nyausb_rndis_is_configured(&f->rndis));
}

static void send_encap(rndis_fixture_t *f, const uint8_t *msg, uint16_t len)
{
    vhost_result_t r;
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_CLASS_IF_OUT,
        0x00u, 0u, f->rndis.comm_interface, len, msg, len, &r));
}

static bool read_notify(rndis_fixture_t *f, uint8_t out[8])
{
    uint16_t transferred = 0u;
    if (mock_ep(&f->mock, 0x81u)->busy == 0u) {
        return false;
    }
    CHECK(vhost_ep_in(&f->dev, &f->mock, 0x81u, out, 8u,
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(8u, transferred);
    return true;
}

static uint16_t get_encap(rndis_fixture_t *f, uint8_t *out, uint16_t cap)
{
    vhost_result_t r;
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_CLASS_IF_IN,
        0x01u, 0u, f->rndis.comm_interface, cap, NULL, 0u, &r));
    CHECK(r.length <= cap);
    memcpy(out, r.data, r.length);
    return r.length;
}

static void test_descriptors(void)
{
    rndis_fixture_t f;
    vhost_result_t r;
    uint8_t frame[20] = { 0x01u, 0x02u, 0x03u, 0x04u };

    fixture_init(&f);
    CHECK_EQ(NYAUSB_ERR_STATE, nyausb_rndis_send(&f.rndis, frame, 20u));
    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL, 0u, &r));
    /* config 9 + IAD 8 + comm 9 + CS 19 + notify ep 7
     * + data 9 + bulk IN 7 + bulk OUT 7 = 75 */
    CHECK_EQ(75u, r.length);
    CHECK_EQ(75u, r.data[2]);
    CHECK_EQ(2u, r.data[4]);
    /* IAD */
    CHECK_EQ(8u, r.data[9]);
    CHECK_EQ(0x0Bu, r.data[10]);
    CHECK_EQ(0u, r.data[11]);    /* bFirstInterface */
    CHECK_EQ(2u, r.data[12]);    /* bInterfaceCount */
    CHECK_EQ(0x02u, r.data[13]); /* bFunctionClass */
    CHECK_EQ(0x02u, r.data[14]); /* bFunctionSubClass */
    CHECK_EQ(0xFFu, r.data[15]); /* bFunctionProtocol */
    CHECK_EQ(0u, r.data[16]);    /* iFunction */
    /* Communication interface */
    CHECK_EQ(0u, r.data[19]);
    CHECK_EQ(0x02u, r.data[22]);
    CHECK_EQ(0x02u, r.data[23]);
    CHECK_EQ(0xFFu, r.data[24]);
    CHECK_EQ(4u, r.data[25]);
    /* Functional descriptors */
    CHECK_EQ(5u, r.data[26]);
    CHECK_EQ(0x24u, r.data[27]);
    CHECK_EQ(0x00u, r.data[28]);
    CHECK_EQ(0x01u, r.data[35]); /* bDataInterface */
    CHECK_EQ(0x24u, r.data[37]);
    CHECK_EQ(0x02u, r.data[38]);
    CHECK_EQ(0x24u, r.data[41]);
    CHECK_EQ(0x06u, r.data[42]);
    CHECK_EQ(0u, r.data[43]);
    CHECK_EQ(1u, r.data[44]);
    /* Interrupt IN notification, 8 bytes, 9 ms */
    CHECK_EQ(7u, r.data[45]);
    CHECK_EQ(0x81u, r.data[47]);
    CHECK_EQ(3u, r.data[48]);
    CHECK_EQ(8u, r.data[49]);
    CHECK_EQ(9u, r.data[51]);
    /* Data interface: class 0x0A, 2 bulk endpoints */
    CHECK_EQ(9u, r.data[52]);
    CHECK_EQ(1u, r.data[54]);
    CHECK_EQ(0x0Au, r.data[57]);
    CHECK_EQ(2u, r.data[56]);
    CHECK_EQ(0x82u, r.data[63]);
    CHECK_EQ(2u, r.data[64]);
    CHECK_EQ(64u, r.data[65]);
    CHECK_EQ(0x01u, r.data[70]);

    CHECK_EQ(0u, f.rndis.comm_interface);
    CHECK_EQ(1u, f.rndis.data_interface);
    CHECK_EQ(0x81u, nyausb_ep_address(f.rndis.ep_notify));
    CHECK_EQ(0x82u, nyausb_ep_address(f.rndis.ep_in));
    CHECK_EQ(0x01u, nyausb_ep_address(f.rndis.ep_out));
    CHECK(!nyausb_rndis_is_configured(&f.rndis));

    enumerate(&f);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(64u, mock_ep(&f.mock, 0x01u)->len);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);
    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

static void test_rndis_control(void)
{
    rndis_fixture_t f;
    uint8_t msg[64];
    uint8_t out[600];
    uint8_t notif[8];
    uint16_t n;

    fixture_init(&f);
    enumerate(&f);

    /* INITIALIZE -> notification -> GET_ENCAPSULATED_RESPONSE. */
    memset(msg, 0, sizeof(msg));
    wr32(&msg[0], 0x00000002u);
    wr32(&msg[4], 24u);
    wr32(&msg[8], 0x11223344u);
    wr32(&msg[12], 1u);
    wr32(&msg[16], 0u);
    wr32(&msg[20], 0x4000u);
    send_encap(&f, msg, 24u);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(8u, mock_ep(&f.mock, 0x81u)->len);
    CHECK(read_notify(&f, notif));
    CHECK_EQ(1u, rd32(&notif[0]));
    CHECK_EQ(0u, rd32(&notif[4]));
    n = get_encap(&f, out, 52u);
    CHECK_EQ(52u, n);
    CHECK_EQ(0x80000002u, rd32(&out[0]));
    CHECK_EQ(52u, rd32(&out[4]));
    CHECK_EQ(0x11223344u, rd32(&out[8]));
    CHECK_EQ(0u, rd32(&out[12]));
    CHECK_EQ(1u, rd32(&out[16]));
    CHECK_EQ(0u, rd32(&out[20]));
    CHECK_EQ(1u, rd32(&out[24]));
    CHECK_EQ(0u, rd32(&out[28]));
    CHECK_EQ(1u, rd32(&out[32]));
    CHECK_EQ((uint32_t)NYAUSB_RNDIS_BUFFER_SIZE, rd32(&out[36]));
    {
        vhost_result_t r;
        CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock,
            RT_CLASS_IF_IN, 0x01u, 0u, f.rndis.comm_interface, 52u,
            NULL, 0u, &r));
    }

    /* QUERY OID_802_3_CURRENT_ADDRESS. */
    memset(msg, 0, 28u);
    wr32(&msg[0], 0x00000004u);
    wr32(&msg[4], 28u);
    wr32(&msg[8], 0x101u);
    wr32(&msg[12], 0x01010102u);
    send_encap(&f, msg, 28u);
    CHECK(read_notify(&f, notif));
    n = get_encap(&f, out, 64u);
    CHECK_EQ(30u, n);
    CHECK_EQ(0x80000004u, rd32(&out[0]));
    CHECK_EQ(30u, rd32(&out[4]));
    CHECK_EQ(0x101u, rd32(&out[8]));
    CHECK_EQ(0u, rd32(&out[12]));
    CHECK_EQ(6u, rd32(&out[16]));
    CHECK_EQ(16u, rd32(&out[20]));
    CHECK(memcmp(&out[24], f.rndis.config.mac, 6u) == 0);

    /* QUERY media connect status follows link_up. */
    f.rndis.link_up = 0u;
    wr32(&msg[8], 0x102u);
    wr32(&msg[12], 0x00010114u);
    send_encap(&f, msg, 28u);
    CHECK(read_notify(&f, notif));
    n = get_encap(&f, out, 64u);
    CHECK_EQ(28u, n);
    CHECK_EQ(1u, rd32(&out[24]));
    f.rndis.link_up = 1u;
    wr32(&msg[8], 0x103u);
    send_encap(&f, msg, 28u);
    CHECK(read_notify(&f, notif));
    n = get_encap(&f, out, 64u);
    CHECK_EQ(28u, n);
    CHECK_EQ(0u, rd32(&out[24]));

    /* SET packet filter, then QUERY it back. */
    memset(msg, 0, 32u);
    wr32(&msg[0], 0x00000005u);
    wr32(&msg[4], 32u);
    wr32(&msg[8], 0x201u);
    wr32(&msg[12], 0x0001010Eu);
    wr32(&msg[16], 4u);
    wr32(&msg[20], 20u); /* relative to byte 8 */
    wr32(&msg[24], 0u);
    wr32(&msg[28], 0x0000000Fu);
    send_encap(&f, msg, 32u);
    CHECK(read_notify(&f, notif));
    n = get_encap(&f, out, 64u);
    CHECK_EQ(16u, n);
    CHECK_EQ(0x80000005u, rd32(&out[0]));
    CHECK_EQ(16u, rd32(&out[4]));
    CHECK_EQ(0x201u, rd32(&out[8]));
    CHECK_EQ(0u, rd32(&out[12]));
    CHECK_EQ(0x0000000Fu, f.rndis.packet_filter);

    memset(msg, 0, 28u);
    wr32(&msg[0], 0x00000004u);
    wr32(&msg[4], 28u);
    wr32(&msg[8], 0x202u);
    wr32(&msg[12], 0x0001010Eu);
    send_encap(&f, msg, 28u);
    CHECK(read_notify(&f, notif));
    n = get_encap(&f, out, 64u);
    CHECK_EQ(28u, n);
    CHECK_EQ(0x0000000Fu, rd32(&out[24]));

    /* Unsupported OID and vendor description. */
    wr32(&msg[8], 0x203u);
    wr32(&msg[12], 0x12345678u);
    send_encap(&f, msg, 28u);
    CHECK(read_notify(&f, notif));
    n = get_encap(&f, out, 64u);
    CHECK_EQ(24u, n);
    CHECK_EQ(0xC00000BBu, rd32(&out[12]));
    CHECK_EQ(0u, rd32(&out[16]));

    wr32(&msg[8], 0x204u);
    wr32(&msg[12], 0x0001010Du);
    send_encap(&f, msg, 28u);
    CHECK(read_notify(&f, notif));
    n = get_encap(&f, out, 64u);
    CHECK_EQ(37u, n);
    CHECK(memcmp(&out[24], "nyausb RNDIS", 13u) == 0);

    /* KEEPALIVE. */
    memset(msg, 0, 12u);
    wr32(&msg[0], 0x00000008u);
    wr32(&msg[4], 12u);
    wr32(&msg[8], 0x301u);
    send_encap(&f, msg, 12u);
    CHECK(read_notify(&f, notif));
    n = get_encap(&f, out, 64u);
    CHECK_EQ(16u, n);
    CHECK_EQ(0x80000008u, rd32(&out[0]));
    CHECK_EQ(0x301u, rd32(&out[8]));
    CHECK_EQ(0u, rd32(&out[12]));

    /* RESET. */
    memset(msg, 0, 8u);
    wr32(&msg[0], 0x00000006u);
    wr32(&msg[4], 8u);
    send_encap(&f, msg, 8u);
    CHECK(read_notify(&f, notif));
    n = get_encap(&f, out, 64u);
    CHECK_EQ(16u, n);
    CHECK_EQ(0x80000006u, rd32(&out[0]));
    CHECK_EQ(0u, rd32(&out[8]));
    CHECK_EQ(1u, rd32(&out[12]));
    CHECK_EQ(0u, f.rndis.packet_filter);

    /* HALT: no response, no notification. */
    wr32(&msg[0], 0x00000003u);
    wr32(&msg[4], 8u);
    send_encap(&f, msg, 8u);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    {
        vhost_result_t r;
        CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock,
            RT_CLASS_IF_IN, 0x01u, 0u, f.rndis.comm_interface, 52u,
            NULL, 0u, &r));
    }

    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

static void read_in_packet(rndis_fixture_t *f, uint8_t *out, uint16_t *len)
{
    uint16_t transferred = 0u;
    CHECK(vhost_ep_in(&f->dev, &f->mock, 0x82u, out, 64u,
                      NYAUSB_XFER_OK, &transferred));
    *len = transferred;
}

static void send_out_packet(rndis_fixture_t *f, const uint8_t *data,
                            uint16_t len)
{
    uint16_t transferred = 0u;
    CHECK_EQ(1u, mock_ep(&f->mock, 0x01u)->busy);
    CHECK(vhost_ep_out(&f->dev, &f->mock, 0x01u, data, len,
                       NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(len, transferred);
}

static void test_rndis_bulk(void)
{
    rndis_fixture_t f;
    uint8_t frame[60];
    uint8_t pkt[64];
    uint8_t out[160];
    uint8_t inmsg[160];
    uint16_t n = 0u;
    uint16_t i;

    fixture_init(&f);
    enumerate(&f);

    for (i = 0u; i < (uint16_t)sizeof(frame); i++) {
        frame[i] = (uint8_t)(0x30u + i);
    }

    /* Device -> host: 44 + 60 = 104 bytes -> 64 + 40. */
    CHECK(!nyausb_rndis_tx_busy(&f.rndis));
    CHECK_EQ(NYAUSB_OK, nyausb_rndis_send(&f.rndis, frame, 60u));
    CHECK(nyausb_rndis_tx_busy(&f.rndis));
    CHECK_EQ(NYAUSB_ERR_BUSY, nyausb_rndis_send(&f.rndis, frame, 60u));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(64u, mock_ep(&f.mock, 0x82u)->len);
    read_in_packet(&f, pkt, &n);
    CHECK_EQ(64u, n);
    CHECK_EQ(0x00000001u, rd32(&pkt[0]));
    CHECK_EQ(104u, rd32(&pkt[4]));
    CHECK_EQ(36u, rd32(&pkt[8]));
    CHECK_EQ(60u, rd32(&pkt[12]));
    CHECK(memcmp(&pkt[44], frame, 20u) == 0);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(40u, mock_ep(&f.mock, 0x82u)->len);
    read_in_packet(&f, &out[64], &n);
    CHECK_EQ(40u, n);
    memcpy(out, pkt, 64u);
    CHECK(memcmp(&out[44], frame, 60u) == 0);
    CHECK(!nyausb_rndis_tx_busy(&f.rndis));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);

    /* Device -> host: 44 + 20 = 64 bytes -> 64 + ZLP. */
    CHECK_EQ(NYAUSB_OK, nyausb_rndis_send(&f.rndis, frame, 20u));
    read_in_packet(&f, pkt, &n);
    CHECK_EQ(64u, n);
    CHECK_EQ(64u, rd32(&pkt[4]));
    CHECK_EQ(20u, rd32(&pkt[12]));
    CHECK(memcmp(&pkt[44], frame, 20u) == 0);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->len);
    read_in_packet(&f, pkt, &n);
    CHECK_EQ(0u, n);
    CHECK(!nyausb_rndis_tx_busy(&f.rndis));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);

    /* Host -> device: 44 + 60 bytes -> 64 + 40. */
    memset(inmsg, 0, sizeof(inmsg));
    wr32(&inmsg[0], 0x00000001u);
    wr32(&inmsg[4], 104u);
    wr32(&inmsg[8], 36u);
    wr32(&inmsg[12], 60u);
    memcpy(&inmsg[44], frame, 60u);
    send_out_packet(&f, inmsg, 64u);
    CHECK_EQ(0u, f.rx_calls);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    send_out_packet(&f, inmsg + 64, 40u);
    CHECK_EQ(1u, f.rx_calls);
    CHECK_EQ(60u, f.last_frame_len);
    CHECK(memcmp(f.last_frame, frame, 60u) == 0);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(64u, mock_ep(&f.mock, 0x01u)->len);

    /* Host -> device: 44 + 20 = 64 bytes + ZLP. */
    memset(inmsg, 0, sizeof(inmsg));
    wr32(&inmsg[0], 0x00000001u);
    wr32(&inmsg[4], 64u);
    wr32(&inmsg[8], 36u);
    wr32(&inmsg[12], 20u);
    memcpy(&inmsg[44], frame, 20u);
    send_out_packet(&f, inmsg, 64u);
    CHECK_EQ(2u, f.rx_calls);
    CHECK_EQ(20u, f.last_frame_len);
    CHECK(memcmp(f.last_frame, frame, 20u) == 0);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    send_out_packet(&f, NULL, 0u);
    CHECK_EQ(2u, f.rx_calls);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

static void test_os_descriptors(void)
{
    rndis_fixture_t f;
    vhost_result_t r;

    fixture_init(&f);
    enumerate(&f);

    /* Microsoft OS string descriptor at index 0xEE. */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR, (uint16_t)((NYAUSB_DESC_STRING << 8) | 0xEEu),
        0u, 18u, NULL, 0u, &r));
    CHECK_EQ(18u, r.length);
    CHECK_EQ(18u, r.data[0]);
    CHECK_EQ(0x03u, r.data[1]);
    CHECK_EQ('M', r.data[2]);
    CHECK_EQ(0u, r.data[3]);
    CHECK_EQ('S', r.data[4]);
    CHECK_EQ(0u, r.data[5]);
    CHECK_EQ('F', r.data[6]);
    CHECK_EQ(0u, r.data[7]);
    CHECK_EQ('T', r.data[8]);
    CHECK_EQ(0u, r.data[9]);
    CHECK_EQ('1', r.data[10]);
    CHECK_EQ(0u, r.data[11]);
    CHECK_EQ('0', r.data[12]);
    CHECK_EQ(0u, r.data[13]);
    CHECK_EQ('0', r.data[14]);
    CHECK_EQ(0u, r.data[15]);
    CHECK_EQ(0x01u, r.data[16]);
    CHECK_EQ(0x00u, r.data[17]);

    /* Extended Compatible ID descriptor (device recipient, wIndex=4). */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, 0xC0u,
        0x01u, 0x0000u, 0x0004u, 40u, NULL, 0u, &r));
    CHECK_EQ(40u, r.length);
    CHECK_EQ(40u, rd32(&r.data[0]));
    CHECK_EQ(0x00u, r.data[4]);
    CHECK_EQ(0x01u, r.data[5]);
    CHECK_EQ(0x04u, r.data[6]);
    CHECK_EQ(0x00u, r.data[7]);
    CHECK_EQ(1u, r.data[8]);
    CHECK_EQ(0u, r.data[16]);
    CHECK_EQ(1u, r.data[17]);
    CHECK(memcmp(&r.data[18], "RNDIS", 5u) == 0);
    CHECK_EQ(0u, r.data[23]);
    CHECK_EQ(0u, r.data[25]);
    CHECK(memcmp(&r.data[26], "5162001", 7u) == 0);
    CHECK_EQ(0u, r.data[33]);
    CHECK_EQ(0u, r.data[39]);

    /* Extended Properties descriptor (interface recipient, wIndex=5). */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, 0xC1u,
        0x01u, 0x0000u, 0x0005u, 10u, NULL, 0u, &r));
    CHECK_EQ(10u, r.length);
    CHECK_EQ(10u, rd32(&r.data[0]));
    CHECK_EQ(0x00u, r.data[4]);
    CHECK_EQ(0x01u, r.data[5]);
    CHECK_EQ(0x05u, r.data[6]);
    CHECK_EQ(0x00u, r.data[7]);
    CHECK_EQ(0x0000u, (uint16_t)(r.data[8] | ((uint16_t)r.data[9] << 8)));

    /* Unknown vendor code / wrong interface must stall. */
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, 0xC0u,
        0x02u, 0x0000u, 0x0004u, 40u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock, 0xC1u,
        0x01u, 0x0001u, 0x0005u, 10u, NULL, 0u, &r));

    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

int main(void)
{
    RUN_TEST(test_descriptors);
    RUN_TEST(test_rndis_control);
    RUN_TEST(test_rndis_bulk);
    RUN_TEST(test_os_descriptors);
    printf("\n%d failure(s)\n", g_failures);
    return (g_failures == 0) ? 0 : 1;
}


