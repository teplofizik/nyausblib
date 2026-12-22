/*
 * nyausb host tests: CDC-ACM function.
 */
#include <string.h>

#include "nyausb/nyausb.h"
#include "mock_backend.h"
#include "vhost.h"
#include "test_function.h"
#include "test_harness.h"

#define RT_STD_DEV_IN ((uint8_t)0x80u)
#define RT_STD_DEV_OUT ((uint8_t)0x00u)
#define RT_STD_IF_IN ((uint8_t)0x81u)
#define RT_STD_EP_OUT ((uint8_t)0x02u)
#define RT_STD_EP_IN ((uint8_t)0x82u)
#define RT_CLASS_IF_IN ((uint8_t)0xA1u)
#define RT_CLASS_IF_OUT ((uint8_t)0x21u)

#define CDC_SET_LINE_CODING 0x20u
#define CDC_GET_LINE_CODING 0x21u
#define CDC_SET_CONTROL_LINE_STATE 0x22u
#define CDC_SEND_BREAK 0x23u

typedef struct cdc_fixture {
    mock_backend_t mock;
    nyausb_device_t dev;
    nyausb_cdc_acm_t cdc;
    nyausb_function_t *fns[1];
    nyausb_device_config_t cfg;

    uint32_t line_state_calls;
    bool last_dtr;
    bool last_rts;
    uint32_t line_coding_calls;
    nyausb_cdc_line_coding_t last_coding;
    uint32_t rx_ready_calls;
    uint32_t tx_done_calls;
    uint32_t notify_done_calls;
    nyausb_status_t last_notify_status;
} cdc_fixture_t;

typedef struct cdc_composite_fixture {
    mock_backend_t mock;
    nyausb_device_t dev;
    nyausb_cdc_acm_t cdc;
    test_function_ctx_t tctx;
    nyausb_function_t tfn;
    nyausb_function_t *fns[2];
    nyausb_device_config_t cfg;
} cdc_composite_fixture_t;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static nyausb_device_config_t make_config(void)
{
    nyausb_device_config_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    cfg.vid = 0x1209u;
    cfg.pid = 0x0001u;
    cfg.bcd_device = 0x0100u;
    cfg.max_power = 50u;
    cfg.manufacturer = rom_str("TestMfg");
    cfg.product = rom_str("CDC Test");
    cfg.serial = rom_str("CDC42");
    cfg.configuration = rom_str("Default");
    return cfg;
}

static void cb_line_state(nyausb_cdc_acm_t *cdc, void *user,
                          bool dtr, bool rts)
{
    cdc_fixture_t *f = (cdc_fixture_t *)user;
    (void)cdc;
    f->line_state_calls++;
    f->last_dtr = dtr;
    f->last_rts = rts;
}

static void cb_line_coding(nyausb_cdc_acm_t *cdc, void *user,
                           const nyausb_cdc_line_coding_t *coding)
{
    cdc_fixture_t *f = (cdc_fixture_t *)user;
    (void)cdc;
    f->line_coding_calls++;
    f->last_coding = *coding;
}

static void cb_rx_ready(nyausb_cdc_acm_t *cdc, void *user)
{
    cdc_fixture_t *f = (cdc_fixture_t *)user;
    (void)cdc;
    f->rx_ready_calls++;
}

static void cb_tx_done(nyausb_cdc_acm_t *cdc, void *user)
{
    cdc_fixture_t *f = (cdc_fixture_t *)user;
    (void)cdc;
    f->tx_done_calls++;
}

static void cb_notify_done(nyausb_cdc_acm_t *cdc, void *user,
                           nyausb_status_t status)
{
    cdc_fixture_t *f = (cdc_fixture_t *)user;
    (void)cdc;
    f->notify_done_calls++;
    f->last_notify_status = status;
}

static void fixture_init_with_string(cdc_fixture_t *f, const char *iface_str)
{
    nyausb_cdc_acm_config_t cc;
    nyausb_cdc_acm_callbacks_t cb;

    memset(f, 0, sizeof(*f));
    mock_backend_init(&f->mock);
    memset(&cc, 0, sizeof(cc));
    memset(&cb, 0, sizeof(cb));
    if (iface_str != NULL) {
        cc.interface_string = rom_str(iface_str);
    }
    cb.line_state = cb_line_state;
    cb.line_coding = cb_line_coding;
    cb.rx_ready = cb_rx_ready;
    cb.tx_done = cb_tx_done;
    cb.notify_done = cb_notify_done;
    nyausb_cdc_acm_init(&f->cdc, f, &cc, &cb);
    f->fns[0] = &f->cdc.function;
    f->cfg = make_config();
    CHECK_EQ(NYAUSB_OK,
             nyausb_init(&f->dev, &f->mock.backend, &f->cfg, f->fns, 1u));
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f->dev, true));
}

static void fixture_init(cdc_fixture_t *f)
{
    fixture_init_with_string(f, NULL);
}

static void fixture_deinit(cdc_fixture_t *f)
{
    nyausb_deinit(&f->dev);
    CHECK_EQ(0u, f->mock.event_overflow);
}

static void enumerate_configured(cdc_fixture_t *f)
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
    CHECK(nyausb_cdc_acm_is_configured(&f->cdc));
}

static void expect_ascii_string(const vhost_result_t *r, const char *s)
{
    size_t n = strlen(s);
    size_t i;

    CHECK_EQ(2u + (2u * n), r->length);
    CHECK_EQ((long)(2u + (2u * n)), r->data[0]);
    CHECK_EQ(NYAUSB_DESC_STRING, r->data[1]);
    for (i = 0u; i < n; i++) {
        CHECK_EQ((unsigned char)s[i], r->data[2u + (2u * i)]);
        CHECK_EQ(0u, r->data[3u + (2u * i)]);
    }
}

static void test_cdc_descriptors_and_enumeration(void)
{
    cdc_fixture_t f;
    vhost_result_t r;
    nyausb_cdc_line_coding_t coding;

    fixture_init(&f);
    CHECK(!nyausb_cdc_acm_is_configured(&f.cdc));
    nyausb_cdc_acm_get_line_coding(&f.cdc, &coding);
    CHECK_EQ(115200u, coding.bit_rate);
    CHECK_EQ(0u, coding.stop_bits);
    CHECK_EQ(0u, coding.parity);
    CHECK_EQ(8u, coding.data_bits);

    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL, 0u,
                           &r));
    /* header 9 + IAD 8 + comm 9 + funcs 19 + notify 7 + data 9 + 2 bulk 14 */
    CHECK_EQ(75u, r.length);
    CHECK_EQ(75u, r.data[2]);
    CHECK_EQ(0u, r.data[3]);
    CHECK_EQ(2u, r.data[4]); /* bNumInterfaces */

    /* IAD: first interface 0, two interfaces, CDC/ACM/AT. */
    CHECK_EQ(8u, r.data[9]);
    CHECK_EQ(0x0Bu, r.data[10]);
    CHECK_EQ(0u, r.data[11]);
    CHECK_EQ(2u, r.data[12]);
    CHECK_EQ(0x02u, r.data[13]);
    CHECK_EQ(0x02u, r.data[14]);
    CHECK_EQ(0x01u, r.data[15]);
    CHECK_EQ(0u, r.data[16]);

    /* Communication interface. */
    CHECK_EQ(9u, r.data[17]);
    CHECK_EQ(NYAUSB_DESC_INTERFACE, r.data[18]);
    CHECK_EQ(0u, r.data[19]);
    CHECK_EQ(0u, r.data[20]);
    CHECK_EQ(1u, r.data[21]); /* notification endpoint */
    CHECK_EQ(0x02u, r.data[22]);
    CHECK_EQ(0x02u, r.data[23]);
    CHECK_EQ(0x01u, r.data[24]);
    CHECK_EQ(0u, r.data[25]);

    /* Functional descriptors. */
    CHECK_EQ(5u, r.data[26]);
    CHECK_EQ(0x24u, r.data[27]);
    CHECK_EQ(0x00u, r.data[28]);
    CHECK_EQ(0x10u, r.data[29]);
    CHECK_EQ(0x01u, r.data[30]);

    CHECK_EQ(5u, r.data[31]);
    CHECK_EQ(0x24u, r.data[32]);
    CHECK_EQ(0x01u, r.data[33]);
    CHECK_EQ(0x00u, r.data[34]);
    CHECK_EQ(1u, r.data[35]); /* data interface */

    CHECK_EQ(4u, r.data[36]);
    CHECK_EQ(0x24u, r.data[37]);
    CHECK_EQ(0x02u, r.data[38]);
    CHECK_EQ(0x02u, r.data[39]);

    CHECK_EQ(5u, r.data[40]);
    CHECK_EQ(0x24u, r.data[41]);
    CHECK_EQ(0x06u, r.data[42]);
    CHECK_EQ(0u, r.data[43]); /* comm interface */
    CHECK_EQ(1u, r.data[44]); /* data interface */

    /* Notification endpoint: interrupt IN, 16 bytes, interval 16. */
    CHECK_EQ(7u, r.data[45]);
    CHECK_EQ(NYAUSB_DESC_ENDPOINT, r.data[46]);
    CHECK_EQ(0x81u, r.data[47]);
    CHECK_EQ(NYAUSB_EP_TYPE_INTERRUPT, r.data[48]);
    CHECK_EQ(16u, r.data[49]);
    CHECK_EQ(0u, r.data[50]);
    CHECK_EQ(16u, r.data[51]);

    /* Data interface and bulk endpoints. */
    CHECK_EQ(9u, r.data[52]);
    CHECK_EQ(NYAUSB_DESC_INTERFACE, r.data[53]);
    CHECK_EQ(1u, r.data[54]);
    CHECK_EQ(0u, r.data[55]);
    CHECK_EQ(2u, r.data[56]);
    CHECK_EQ(0x0Au, r.data[57]);
    CHECK_EQ(0u, r.data[58]);
    CHECK_EQ(0u, r.data[59]);
    CHECK_EQ(0u, r.data[60]);

    CHECK_EQ(7u, r.data[61]);
    CHECK_EQ(NYAUSB_DESC_ENDPOINT, r.data[62]);
    CHECK_EQ(0x82u, r.data[63]);
    CHECK_EQ(NYAUSB_EP_TYPE_BULK, r.data[64]);
    CHECK_EQ(64u, r.data[65]);
    CHECK_EQ(0u, r.data[66]);
    CHECK_EQ(0u, r.data[67]);

    CHECK_EQ(7u, r.data[68]);
    CHECK_EQ(NYAUSB_DESC_ENDPOINT, r.data[69]);
    CHECK_EQ(0x01u, r.data[70]);
    CHECK_EQ(NYAUSB_EP_TYPE_BULK, r.data[71]);
    CHECK_EQ(64u, r.data[72]);
    CHECK_EQ(0u, r.data[73]);
    CHECK_EQ(0u, r.data[74]);

    CHECK_EQ(0u, f.cdc.comm_interface);
    CHECK_EQ(1u, f.cdc.data_interface);
    CHECK_EQ(0x81u, nyausb_ep_address(f.cdc.ep_notify));
    CHECK_EQ(0x82u, nyausb_ep_address(f.cdc.ep_in));
    CHECK_EQ(0x01u, nyausb_ep_address(f.cdc.ep_out));

    enumerate_configured(&f);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->enabled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->enabled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);

    /* GET_INTERFACE for both interfaces -> alt 0. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_IN,
                           NYAUSB_REQ_GET_INTERFACE, 0u, 0u, 1u, NULL, 0u, &r));
    CHECK_EQ(0u, r.data[0]);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_IN,
                           NYAUSB_REQ_GET_INTERFACE, 0u, 1u, 1u, NULL, 0u, &r));
    CHECK_EQ(0u, r.data[0]);

    fixture_deinit(&f);
}

static void test_cdc_interface_string(void)
{
    cdc_fixture_t f;
    vhost_result_t r;

    fixture_init_with_string(&f, "CDC Port");
    CHECK_EQ(5u, f.cdc.interface_string_index);
    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL, 0u,
                           &r));
    CHECK_EQ(75u, r.length);
    CHECK_EQ(5u, r.data[25]); /* comm iInterface */
    CHECK_EQ(5u, r.data[60]); /* data iInterface */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0305u, 0x0409u, 255u,
                           NULL, 0u, &r));
    expect_ascii_string(&r, "CDC Port");
    fixture_deinit(&f);
}

static void test_cdc_line_coding_and_line_state(void)
{
    cdc_fixture_t f;
    vhost_result_t r;
    const uint8_t default_coding[7] = {0x00u, 0xC2u, 0x01u, 0x00u,
                                       0u, 0u, 8u};
    const uint8_t coding_9600_7e1[7] = {0x80u, 0x25u, 0x00u, 0x00u,
                                        0u, 2u, 7u};
    const uint8_t coding_57600_8n2[7] = {0x00u, 0xE1u, 0x00u, 0x00u,
                                         2u, 0u, 8u};
    const uint8_t bad_stop[7] = {0x00u, 0xC2u, 0x01u, 0x00u, 3u, 0u, 8u};
    const uint8_t bad_parity[7] = {0x00u, 0xC2u, 0x01u, 0x00u, 0u, 5u, 8u};
    const uint8_t bad_bits[7] = {0x00u, 0xC2u, 0x01u, 0x00u, 0u, 0u, 9u};
    uint8_t short_coding[6] = {1u, 2u, 3u, 4u, 0u, 0u};

    fixture_init(&f);
    enumerate_configured(&f);

    /* Default 115200 8N1. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, CDC_GET_LINE_CODING,
                           0u, 0u, 7u, NULL, 0u, &r));
    CHECK_EQ(7u, r.length);
    CHECK_MEM(default_coding, r.data, 7u);

    /* Partial GET_LINE_CODING returns the requested prefix. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, CDC_GET_LINE_CODING,
                           0u, 0u, 4u, NULL, 0u, &r));
    CHECK_EQ(4u, r.length);
    CHECK_MEM(default_coding, r.data, 4u);

    /* SET_LINE_CODING: 9600, 1 stop bit, even parity, 7 data bits. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
                           CDC_SET_LINE_CODING, 0u, 0u, 7u, coding_9600_7e1, 7u,
                           &r));
    CHECK_EQ(1u, f.line_coding_calls);
    CHECK_EQ(9600u, f.last_coding.bit_rate);
    CHECK_EQ(0u, f.last_coding.stop_bits);
    CHECK_EQ(2u, f.last_coding.parity);
    CHECK_EQ(7u, f.last_coding.data_bits);

    nyausb_cdc_acm_get_line_coding(&f.cdc, &f.last_coding);
    CHECK_EQ(9600u, f.last_coding.bit_rate);
    CHECK_EQ(2u, f.last_coding.parity);
    CHECK_EQ(7u, f.last_coding.data_bits);

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, CDC_GET_LINE_CODING,
                           0u, 0u, 7u, NULL, 0u, &r));
    CHECK_MEM(coding_9600_7e1, r.data, 7u);

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
                           CDC_SET_LINE_CODING, 0u, 0u, 7u, coding_57600_8n2,
                           7u, &r));
    CHECK_EQ(2u, f.line_coding_calls);
    CHECK_EQ(57600u, f.last_coding.bit_rate);
    CHECK_EQ(2u, f.last_coding.stop_bits);
    CHECK_EQ(0u, f.last_coding.parity);
    CHECK_EQ(8u, f.last_coding.data_bits);

    /* Short data stage: less than 7 bytes -> stall, coding unchanged. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
                           CDC_SET_LINE_CODING, 0u, 0u, 7u, short_coding, 6u,
                           &r));
    /* wLength > 7: function buffer cannot hold it -> stall before data. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
                           CDC_SET_LINE_CODING, 0u, 0u, 8u, coding_9600_7e1, 7u,
                           &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
                           CDC_SET_LINE_CODING, 0u, 0u, 7u, bad_stop, 7u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
                           CDC_SET_LINE_CODING, 0u, 0u, 7u, bad_parity, 7u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
                           CDC_SET_LINE_CODING, 0u, 0u, 7u, bad_bits, 7u, &r));
    CHECK_EQ(2u, f.line_coding_calls);
    CHECK_EQ(57600u, f.last_coding.bit_rate);

    /* Class requests to the data interface are not supported. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, CDC_GET_LINE_CODING,
                           0u, 1u, 7u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
                           CDC_SET_LINE_CODING, 0u, 1u, 7u, coding_9600_7e1, 7u,
                           &r));
    /* High byte of wIndex must be zero. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, CDC_GET_LINE_CODING,
                           0u, 0x0100u, 7u, NULL, 0u, &r));

    /* SET_CONTROL_LINE_STATE: DTR/RTS. */
    CHECK_EQ(0u, nyausb_cdc_acm_line_state(&f.cdc));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
                           CDC_SET_CONTROL_LINE_STATE, 0x0003u, 0u, 0u, NULL,
                           0u, &r));
    CHECK_EQ(3u, nyausb_cdc_acm_line_state(&f.cdc));
    CHECK_EQ(1u, f.line_state_calls);
    CHECK(f.last_dtr);
    CHECK(f.last_rts);

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
                           CDC_SET_CONTROL_LINE_STATE, 0x0001u, 0u, 0u, NULL,
                           0u, &r));
    CHECK_EQ(1u, nyausb_cdc_acm_line_state(&f.cdc));
    CHECK_EQ(2u, f.line_state_calls);
    CHECK(f.last_dtr);
    CHECK(!f.last_rts);

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
                           CDC_SET_CONTROL_LINE_STATE, 0x0000u, 0u, 0u, NULL,
                           0u, &r));
    CHECK_EQ(0u, nyausb_cdc_acm_line_state(&f.cdc));
    CHECK_EQ(3u, f.line_state_calls);
    CHECK(!f.last_dtr);
    CHECK(!f.last_rts);

    /* SET_CONTROL_LINE_STATE with a data stage is malformed. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
                           CDC_SET_CONTROL_LINE_STATE, 0x0003u, 0u, 1u,
                           short_coding, 1u, &r));
    CHECK_EQ(0u, nyausb_cdc_acm_line_state(&f.cdc));
    CHECK_EQ(3u, f.line_state_calls);

    /* Unsupported requests: Send_Break, comm features, unknown. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT, CDC_SEND_BREAK,
                           100u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT, 0x00u, 0u, 0u, 0u,
                           NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, 0x7Fu, 0u, 0u, 7u,
                           NULL, 0u, &r));

    fixture_deinit(&f);
}

static void test_cdc_bulk_out_and_rx_backpressure(void)
{
    cdc_fixture_t f;
    uint8_t host_data[192];
    uint8_t buf[128];
    uint16_t transferred;
    uint16_t n;
    unsigned int i;

    fixture_init(&f);
    for (i = 0u; i < (unsigned int)sizeof(host_data); i++) {
        host_data[i] = (uint8_t)(i * 7u + 3u);
    }
    enumerate_configured(&f);
    CHECK_EQ(0x01u, nyausb_ep_address(f.cdc.ep_out));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* First 64 bytes: buffered, endpoint re-armed (free = 64). */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, host_data, 64u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(64u, transferred);
    CHECK_EQ(64u, nyausb_cdc_acm_rx_available(&f.cdc));
    CHECK_EQ(1u, f.rx_ready_calls);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* Second 64 bytes: ring is full, endpoint must not be re-armed. */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, host_data + 64, 64u,
                       NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(128u, nyausb_cdc_acm_rx_available(&f.cdc));
    CHECK_EQ(2u, f.rx_ready_calls);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->busy);

    /* Host is NAKed while the application has not freed a full packet. */
    CHECK(!vhost_ep_out(&f.dev, &f.mock, 0x01u, host_data + 128, 64u,
                        NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(128u, nyausb_cdc_acm_rx_available(&f.cdc));

    /* Read 30 bytes: free space is still < 64, endpoint stays idle. */
    n = nyausb_cdc_acm_read(&f.cdc, buf, 30u);
    CHECK_EQ(30u, n);
    CHECK_MEM(host_data, buf, 30u);
    CHECK_EQ(98u, nyausb_cdc_acm_rx_available(&f.cdc));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->busy);

    /* Read 34 more: 64 bytes freed, endpoint re-arms. */
    n = nyausb_cdc_acm_read(&f.cdc, buf, 34u);
    CHECK_EQ(34u, n);
    CHECK_MEM(host_data + 30, buf, 34u);
    CHECK_EQ(64u, nyausb_cdc_acm_rx_available(&f.cdc));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* Third chunk arrives. */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, host_data + 128, 64u,
                       NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(128u, nyausb_cdc_acm_rx_available(&f.cdc));
    CHECK_EQ(3u, f.rx_ready_calls);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->busy);

    /* Read everything; data must be intact across ring wrap. */
    memset(buf, 0, sizeof(buf));
    n = nyausb_cdc_acm_read(&f.cdc, buf, (uint16_t)sizeof(buf));
    CHECK_EQ(128u, n);
    CHECK_MEM(host_data + 64, buf, 128u);
    CHECK_EQ(0u, nyausb_cdc_acm_rx_available(&f.cdc));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(0u, nyausb_cdc_acm_read(&f.cdc, buf, sizeof(buf)));

    /* Short packet and zero-length packet. */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, host_data, 5u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(5u, transferred);
    CHECK_EQ(5u, nyausb_cdc_acm_rx_available(&f.cdc));
    CHECK_EQ(4u, f.rx_ready_calls);
    CHECK_EQ(5u, nyausb_cdc_acm_read(&f.cdc, buf, (uint16_t)sizeof(buf)));
    CHECK_MEM(host_data, buf, 5u);

    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, host_data, 0u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(0u, transferred);
    CHECK_EQ(0u, nyausb_cdc_acm_rx_available(&f.cdc));
    CHECK_EQ(4u, f.rx_ready_calls);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* Error completion: no data, endpoint is re-armed after the error. */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, host_data, 10u,
                       NYAUSB_XFER_ERROR, &transferred));
    CHECK_EQ(0u, transferred);
    CHECK_EQ(0u, nyausb_cdc_acm_rx_available(&f.cdc));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* Invalid arguments. */
    CHECK_EQ(0u, nyausb_cdc_acm_read(&f.cdc, NULL, 10u));
    CHECK_EQ(0u, nyausb_cdc_acm_read(&f.cdc, buf, 0u));
    CHECK_EQ(0u, nyausb_cdc_acm_read(NULL, buf, 10u));

    fixture_deinit(&f);
}

static void test_cdc_bulk_in_and_tx_flow(void)
{
    cdc_fixture_t f;
    uint8_t tx[128];
    uint8_t out[128];
    uint16_t transferred;
    unsigned int i;

    fixture_init(&f);
    for (i = 0u; i < (unsigned int)sizeof(tx); i++) {
        tx[i] = (uint8_t)(0x80u + i);
    }
    enumerate_configured(&f);
    CHECK_EQ(128u, nyausb_cdc_acm_tx_available(&f.cdc));
    CHECK_EQ(NYAUSB_OK, nyausb_cdc_acm_flush(&f.cdc)); /* nothing to send */

    /* 10 bytes: one short packet, no ZLP. */
    CHECK_EQ(10u, nyausb_cdc_acm_write(&f.cdc, tx, 10u));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(10u, mock_ep(&f.mock, 0x82u)->len);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->flags);
    /* Data was moved to the staging buffer; the ring is free again. */
    CHECK_EQ(128u, nyausb_cdc_acm_tx_available(&f.cdc));
    CHECK_EQ(0u, nyausb_cdc_acm_write(&f.cdc, tx, 0u));

    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(10u, transferred);
    CHECK_MEM(tx, out, 10u);
    CHECK_EQ(1u, f.tx_done_calls);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(128u, nyausb_cdc_acm_tx_available(&f.cdc));

    /* Exactly 64 bytes: after completion a standalone ZLP is queued. */
    CHECK_EQ(64u, nyausb_cdc_acm_write(&f.cdc, tx, 64u));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(64u, mock_ep(&f.mock, 0x82u)->len);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->flags);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(64u, transferred);
    CHECK_MEM(tx, out, 64u);
    CHECK_EQ(2u, f.tx_done_calls);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->len); /* standalone ZLP */
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->flags);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(0u, transferred);
    CHECK_EQ(2u, f.tx_done_calls); /* ZLP completion is not a data callback */
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(128u, nyausb_cdc_acm_tx_available(&f.cdc));

    /* 100 bytes: 64 (no ZLP, 36 queued) + 36 (short, no ZLP). */
    CHECK_EQ(100u, nyausb_cdc_acm_write(&f.cdc, tx, 100u));
    CHECK_EQ(64u, mock_ep(&f.mock, 0x82u)->len);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->flags);
    CHECK_EQ(92u, nyausb_cdc_acm_tx_available(&f.cdc)); /* 36 queued */
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(64u, transferred);
    CHECK_MEM(tx, out, 64u);
    CHECK_EQ(3u, f.tx_done_calls);
    /* Next chunk is started automatically from the completion callback. */
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(36u, mock_ep(&f.mock, 0x82u)->len);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->flags);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(36u, transferred);
    CHECK_MEM(tx + 64, out, 36u);
    CHECK_EQ(4u, f.tx_done_calls);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(128u, nyausb_cdc_acm_tx_available(&f.cdc));

    /* Fill the ring while the first packet is in flight. */
    CHECK_EQ(64u, nyausb_cdc_acm_write(&f.cdc, tx, 64u));
    CHECK_EQ(128u, nyausb_cdc_acm_write(&f.cdc, tx, 128u)); /* fills ring */
    CHECK_EQ(0u, nyausb_cdc_acm_write(&f.cdc, tx, 10u));    /* ring is full */
    CHECK_EQ(0u, nyausb_cdc_acm_tx_available(&f.cdc));
    CHECK_EQ(64u, mock_ep(&f.mock, 0x82u)->len);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->flags);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(64u, transferred);
    CHECK_MEM(tx, out, 64u);
    CHECK_EQ(5u, f.tx_done_calls);
    CHECK_EQ(64u, mock_ep(&f.mock, 0x82u)->len);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->flags); /* 64 still queued */
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(64u, transferred);
    CHECK_MEM(tx, out, 64u);
    CHECK_EQ(6u, f.tx_done_calls);
    CHECK_EQ(64u, mock_ep(&f.mock, 0x82u)->len);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->flags); /* last data chunk */
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(64u, transferred);
    CHECK_MEM(tx + 64, out, 64u); /* second queued chunk */
    CHECK_EQ(7u, f.tx_done_calls);
    /* Queue is empty now: a standalone ZLP is in flight. */
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->len);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(0u, transferred);
    CHECK_EQ(7u, f.tx_done_calls);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(128u, nyausb_cdc_acm_tx_available(&f.cdc));

    /* Ring wrap: write 100 bytes after the previous tail position. */
    CHECK_EQ(100u, nyausb_cdc_acm_write(&f.cdc, tx, 100u));
    CHECK_EQ(64u, mock_ep(&f.mock, 0x82u)->len);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(64u, transferred);
    CHECK_MEM(tx, out, 64u);
    CHECK_EQ(36u, mock_ep(&f.mock, 0x82u)->len);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(36u, transferred);
    CHECK_MEM(tx + 64, out, 36u);
    CHECK_EQ(9u, f.tx_done_calls);

    /* Error with data still queued: flush() resumes with the remainder. */
    CHECK_EQ(100u, nyausb_cdc_acm_write(&f.cdc, tx, 100u));
    CHECK_EQ(64u, mock_ep(&f.mock, 0x82u)->len);
    {
        uint32_t done_before = f.tx_done_calls;
        CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                          NYAUSB_XFER_ERROR, &transferred));
        CHECK_EQ(0u, transferred);
        CHECK_EQ(done_before, f.tx_done_calls);
        CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);
        CHECK_EQ(92u, nyausb_cdc_acm_tx_available(&f.cdc)); /* 36 queued */
        CHECK_EQ(NYAUSB_OK, nyausb_cdc_acm_flush(&f.cdc));
        CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
        CHECK_EQ(36u, mock_ep(&f.mock, 0x82u)->len);
        CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                          NYAUSB_XFER_OK, &transferred));
        CHECK_EQ(36u, transferred);
        CHECK_MEM(tx + 64, out, 36u);
        CHECK_EQ(done_before + 1u, f.tx_done_calls);
    }

    /* Data queued while the standalone ZLP is in flight is sent after it. */
    CHECK_EQ(64u, nyausb_cdc_acm_write(&f.cdc, tx, 64u));
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(64u, transferred);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->len); /* ZLP in flight */
    CHECK_EQ(32u, nyausb_cdc_acm_write(&f.cdc, tx, 32u));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->len); /* still the ZLP */
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(0u, transferred);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(32u, mock_ep(&f.mock, 0x82u)->len); /* queued data starts now */
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(32u, transferred);
    CHECK_MEM(tx, out, 32u);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);

    fixture_deinit(&f);
}

static void test_cdc_notification(void)
{
    cdc_fixture_t f;
    vhost_result_t r;
    uint8_t out[32];
    uint16_t transferred;
    const uint8_t expected[10] = {0xA1u, 0x20u, 0x00u, 0x00u, 0x00u,
                                  0x00u, 0x02u, 0x00u, 0x03u, 0x00u};

    fixture_init(&f);

    /* Before configuration the function is inactive. */
    CHECK_EQ(NYAUSB_ERR_STATE, nyausb_cdc_acm_notify_serial_state(&f.cdc, 1u));
    CHECK_EQ(0u, nyausb_cdc_acm_write(&f.cdc, "x", 1u));
    CHECK_EQ(NYAUSB_ERR_STATE, nyausb_cdc_acm_flush(&f.cdc));

    enumerate_configured(&f);
    CHECK_EQ(NYAUSB_ERR_INVALID,
             nyausb_cdc_acm_notify_serial_state(NULL, 1u));

    CHECK_EQ(NYAUSB_OK,
             nyausb_cdc_acm_notify_serial_state(
                 &f.cdc, NYAUSB_CDC_SERIAL_STATE_DCD |
                         NYAUSB_CDC_SERIAL_STATE_DSR));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(10u, mock_ep(&f.mock, 0x81u)->len);
    /* Second notification while the first is in flight is rejected. */
    CHECK_EQ(NYAUSB_ERR_BUSY,
             nyausb_cdc_acm_notify_serial_state(&f.cdc,
                                                NYAUSB_CDC_SERIAL_STATE_BREAK));

    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(10u, transferred);
    CHECK_MEM(expected, out, 10u);
    CHECK_EQ(1u, f.notify_done_calls);
    CHECK_EQ(NYAUSB_XFER_OK, f.last_notify_status);

    /* Failed notification still frees the endpoint. */
    CHECK_EQ(NYAUSB_OK,
             nyausb_cdc_acm_notify_serial_state(&f.cdc,
                                                NYAUSB_CDC_SERIAL_STATE_DCD));
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_ERROR, &transferred));
    CHECK_EQ(0u, transferred);
    CHECK_EQ(2u, f.notify_done_calls);
    CHECK_EQ(NYAUSB_XFER_ERROR, f.last_notify_status);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(NYAUSB_OK,
             nyausb_cdc_acm_notify_serial_state(&f.cdc,
                                                NYAUSB_CDC_SERIAL_STATE_RING));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->busy);

    /* Deconfiguration clears state and endpoint data. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 0u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK(!nyausb_cdc_acm_is_configured(&f.cdc));
    CHECK_EQ(0u, nyausb_cdc_acm_rx_available(&f.cdc));
    CHECK_EQ(NYAUSB_ERR_STATE,
             nyausb_cdc_acm_notify_serial_state(&f.cdc, 1u));
    CHECK_EQ(0u, nyausb_cdc_acm_write(&f.cdc, "x", 1u));

    fixture_deinit(&f);
}

static void test_cdc_composite_and_reset(void)
{
    cdc_composite_fixture_t f;
    vhost_result_t r;
    uint8_t data[8] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
    uint8_t buf[16];
    uint16_t transferred;

    memset(&f, 0, sizeof(f));
    mock_backend_init(&f.mock);
    test_function_setup(&f.tctx, &f.tfn);
    nyausb_cdc_acm_init(&f.cdc, NULL, NULL, NULL);
    f.fns[0] = &f.tfn;
    f.fns[1] = &f.cdc.function;
    f.cfg = make_config();
    CHECK_EQ(NYAUSB_OK,
             nyausb_init(&f.dev, &f.mock.backend, &f.cfg, f.fns, 2u));
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f.dev, true));

    /* Test function owns interface 0; CDC owns interfaces 1 and 2. */
    CHECK_EQ(0u, nyausb_function_interface(&f.tfn, 0u));
    CHECK_EQ(1u, f.cdc.comm_interface);
    CHECK_EQ(2u, f.cdc.data_interface);
    CHECK_EQ(0x81u, nyausb_ep_address(f.tctx.ep_in));
    CHECK_EQ(0x01u, nyausb_ep_address(f.tctx.ep_out));
    CHECK_EQ(0x82u, nyausb_ep_address(f.cdc.ep_notify));
    CHECK_EQ(0x83u, nyausb_ep_address(f.cdc.ep_in));
    CHECK_EQ(0x02u, nyausb_ep_address(f.cdc.ep_out));

    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL, 0u,
                           &r));
    /* header 9 + CDC IAD 8 + test function 29 + CDC interfaces 58 = 104 */
    CHECK_EQ(104u, r.length);
    CHECK_EQ(104u, r.data[2]);
    CHECK_EQ(3u, r.data[4]); /* bNumInterfaces */
    /* IAD is emitted before any interface and points at interface 1. */
    CHECK_EQ(8u, r.data[9]);
    CHECK_EQ(0x0Bu, r.data[10]);
    CHECK_EQ(1u, r.data[11]);
    CHECK_EQ(2u, r.data[12]);
    CHECK_EQ(0x02u, r.data[13]);
    CHECK_EQ(0x02u, r.data[14]);
    CHECK_EQ(0x01u, r.data[15]);
    /* Test function interface 0 at offset 17. */
    CHECK_EQ(9u, r.data[17]);
    CHECK_EQ(NYAUSB_DESC_INTERFACE, r.data[18]);
    CHECK_EQ(0u, r.data[19]);
    /* CDC communication interface 1 at offset 46. */
    CHECK_EQ(9u, r.data[46]);
    CHECK_EQ(NYAUSB_DESC_INTERFACE, r.data[47]);
    CHECK_EQ(1u, r.data[48]);
    CHECK_EQ(1u, r.data[50]); /* one notification endpoint */
    CHECK_EQ(0x02u, r.data[51]);
    /* CDC functional descriptors follow. */
    CHECK_EQ(0x24u, r.data[56]);
    /* CDC data interface 2 at offset 81. */
    CHECK_EQ(9u, r.data[81]);
    CHECK_EQ(NYAUSB_DESC_INTERFACE, r.data[82]);
    CHECK_EQ(2u, r.data[83]);
    CHECK_EQ(2u, r.data[85]);

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_ADDRESS, 4u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK(nyausb_cdc_acm_is_configured(&f.cdc));
    CHECK_EQ(1u, f.tctx.configured);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x02u)->busy);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* CDC class request uses its own interface number (1), not 0. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, CDC_GET_LINE_CODING,
                           0u, 1u, 7u, NULL, 0u, &r));
    CHECK_EQ(7u, r.length);
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, CDC_GET_LINE_CODING,
                           0u, 0u, 7u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
                           CDC_SET_CONTROL_LINE_STATE, 0x0003u, 1u, 0u, NULL,
                           0u, &r));
    CHECK_EQ(3u, nyausb_cdc_acm_line_state(&f.cdc));

    /* Notification header uses the communication interface number. */
    CHECK_EQ(NYAUSB_OK,
             nyausb_cdc_acm_notify_serial_state(&f.cdc,
                                                NYAUSB_CDC_SERIAL_STATE_DSR));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(1u, ((const uint8_t *)mock_ep(&f.mock, 0x82u)->buf)[4]);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, buf, (uint16_t)sizeof(buf),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(10u, transferred);

    /* Independent bulk endpoints of both functions work. */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x02u, data, 8u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(8u, transferred);
    CHECK_EQ(8u, nyausb_cdc_acm_rx_available(&f.cdc));
    CHECK_EQ(8u, nyausb_cdc_acm_read(&f.cdc, buf, (uint16_t)sizeof(buf)));
    CHECK_MEM(data, buf, 8u);

    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, data, 8u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(8u, transferred);
    CHECK_EQ(8u, f.tctx.ep_out_len);
    CHECK_MEM(data, f.tctx.ep_out_buf, 8u);

    CHECK_EQ(NYAUSB_OK, test_function_send_in(&f.tctx, data, 8u, 0u));
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, buf, (uint16_t)sizeof(buf),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(8u, transferred);

    /* Reset clears CDC state and both functions are deconfigured. */
    CHECK_EQ(8u, nyausb_cdc_acm_write(&f.cdc, data, 8u)); /* in flight */
    CHECK_EQ(8u, nyausb_cdc_acm_write(&f.cdc, data, 8u)); /* queued */
    vhost_reset(&f.dev, &f.mock);
    CHECK(!nyausb_cdc_acm_is_configured(&f.cdc));
    CHECK_EQ(0u, f.tctx.configured);
    CHECK_EQ(0u, nyausb_cdc_acm_rx_available(&f.cdc));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->enabled);

    /* Re-enumeration restores normal operation. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0100u, 0u, 18u, NULL, 0u,
                           &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_ADDRESS, 4u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK(nyausb_cdc_acm_is_configured(&f.cdc));
    CHECK_EQ(128u, nyausb_cdc_acm_tx_available(&f.cdc));
    CHECK_EQ(0u, nyausb_cdc_acm_line_state(&f.cdc));
    CHECK_EQ(8u, nyausb_cdc_acm_write(&f.cdc, data, 8u));
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x83u, buf, (uint16_t)sizeof(buf),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(8u, transferred);
    CHECK_MEM(data, buf, 8u);

    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

static void test_cdc_halt_clear(void)
{
    cdc_fixture_t f;
    vhost_result_t r;
    uint8_t data[84];
    uint8_t out[64];
    uint16_t transferred;
    unsigned int i;

    for (i = 0u; i < (unsigned int)sizeof(data); i++) {
        data[i] = (uint8_t)(i + 1u);
    }
    fixture_init(&f);
    enumerate_configured(&f);
    CHECK_EQ(0x01u, nyausb_ep_address(f.cdc.ep_out));
    CHECK_EQ(0x82u, nyausb_ep_address(f.cdc.ep_in));

    /* Halt a pending OUT read: it is cancelled and re-armed after clear. */
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_SET_FEATURE, 0u, 0x01u, 0u, NULL, 0u, &r));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->stalled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK(!vhost_ep_out(&f.dev, &f.mock, 0x01u, data, 4u, NYAUSB_XFER_OK,
                        &transferred));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_IN,
                           NYAUSB_REQ_GET_STATUS, 0u, 0x01u, 2u, NULL, 0u, &r));
    CHECK_EQ(1u, r.data[0]);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_CLEAR_FEATURE, 0u, 0x01u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->stalled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, data, 4u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(4u, nyausb_cdc_acm_rx_available(&f.cdc));
    CHECK_EQ(4u, nyausb_cdc_acm_read(&f.cdc, out, (uint16_t)sizeof(out)));
    CHECK_MEM(data, out, 4u);

    /*
     * Halt IN with 64 bytes in flight and 20 bytes queued: the in-flight
     * packet is cancelled, the queued bytes are sent after clear halt.
     */
    CHECK_EQ(64u, nyausb_cdc_acm_write(&f.cdc, data, 64u));
    CHECK_EQ(20u, nyausb_cdc_acm_write(&f.cdc, data + 64, 20u));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(64u, mock_ep(&f.mock, 0x82u)->len);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_SET_FEATURE, 0u, 0x82u, 0u, NULL, 0u, &r));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->stalled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK(!vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                       NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_CLEAR_FEATURE, 0u, 0x82u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->stalled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->busy);
    CHECK_EQ(20u, mock_ep(&f.mock, 0x82u)->len);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x82u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(20u, transferred);
    CHECK_MEM(data + 64, out, 20u);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->busy);

    /* After recovery the CDC OUT endpoint keeps working. */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, data, 8u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(8u, nyausb_cdc_acm_read(&f.cdc, out, (uint16_t)sizeof(out)));
    CHECK_MEM(data, out, 8u);

    fixture_deinit(&f);
}

int main(void)
{
    RUN_TEST(test_cdc_descriptors_and_enumeration);
    RUN_TEST(test_cdc_interface_string);
    RUN_TEST(test_cdc_line_coding_and_line_state);
    RUN_TEST(test_cdc_bulk_out_and_rx_backpressure);
    RUN_TEST(test_cdc_bulk_in_and_tx_flow);
    RUN_TEST(test_cdc_notification);
    RUN_TEST(test_cdc_composite_and_reset);
    RUN_TEST(test_cdc_halt_clear);

    printf("\n%d failure(s)\n", g_failures);
    return (g_failures == 0) ? 0 : 1;
}
