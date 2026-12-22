/*
 * nyausb host tests: CMSIS-DAP HID v1 function.
 */
#include <string.h>

#include "nyausb/nyausb.h"
#include "nyausb/cmsis_dap.h"
#include "mock_backend.h"
#include "vhost.h"
#include "test_harness.h"

#define RT_STD_DEV_IN ((uint8_t)0x80u)
#define RT_STD_DEV_OUT ((uint8_t)0x00u)
#define RT_STD_IF_IN ((uint8_t)0x81u)
#define RT_CLASS_IF_IN ((uint8_t)0xA1u)
#define RT_CLASS_IF_OUT ((uint8_t)0x21u)

#define DAP_PKT 64u

typedef struct dap_fixture {
    mock_backend_t mock;
    nyausb_device_t dev;
    nyausb_cmsis_dap_t dap;
    nyausb_function_t *fns[1];
    nyausb_device_config_t cfg;

    uint8_t connect_calls;
    uint8_t last_port;
    uint8_t set_pins_calls;
    uint8_t last_pins_value;
    uint8_t last_pins_select;
    uint8_t pins_state;
    uint32_t set_clock_calls;
    uint32_t last_clock;
    uint32_t swj_seq_calls;
    uint32_t last_seq_count;
    uint8_t last_seq_data[32];
    uint32_t swd_calls;
    uint32_t swd_requests[32];
    uint32_t swd_writes[32];
    uint32_t swd_write_count;
    uint32_t swd_read_value;
    uint32_t swd_wait_left;
    uint32_t jtag_ir_calls;
    uint32_t last_jtag_ir;
    uint32_t jtag_idcode_calls;
    uint32_t jtag_idcode_value;
    uint32_t jtag_transfer_calls;
    uint32_t jtag_abort_calls;
    uint32_t jtag_seq_calls;
    uint32_t delay_calls;
    uint32_t delay_total;
    uint32_t led_calls;
    uint8_t last_led;
    uint8_t last_led_on;
    uint32_t reset_calls;
} dap_fixture_t;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static nyausb_device_config_t make_dev_config(void)
{
    nyausb_device_config_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    cfg.vid = 0x1209u;
    cfg.pid = 0x000Fu;
    cfg.bcd_device = 0x0100u;
    cfg.max_power = 50u;
    cfg.manufacturer = rom_str("TestMfg");
    cfg.product = rom_str("CMSIS-DAP Test");
    cfg.serial = rom_str("DAP42");
    return cfg;
}

static uint8_t cb_connect(nyausb_cmsis_dap_t *dap, void *user, uint8_t port)
{
    dap_fixture_t *f = (dap_fixture_t *)user;

    (void)dap;
    f->connect_calls++;
    f->last_port = port;
    return port;
}

static uint8_t cb_set_pins(nyausb_cmsis_dap_t *dap, void *user,
                           uint8_t value, uint8_t select)
{
    dap_fixture_t *f = (dap_fixture_t *)user;

    (void)dap;
    f->set_pins_calls++;
    f->last_pins_value = value;
    f->last_pins_select = select;
    f->pins_state = (uint8_t)((f->pins_state & ~select) | (value & select));
    return f->pins_state;
}

static nyausb_status_t cb_set_clock(nyausb_cmsis_dap_t *dap, void *user,
                                    uint32_t hz)
{
    dap_fixture_t *f = (dap_fixture_t *)user;

    (void)dap;
    f->set_clock_calls++;
    f->last_clock = hz;
    return NYAUSB_OK;
}

static void cb_swj_sequence(nyausb_cmsis_dap_t *dap, void *user,
                            uint32_t count, const uint8_t *data)
{
    dap_fixture_t *f = (dap_fixture_t *)user;
    uint32_t bytes = (count + 7u) / 8u;

    (void)dap;
    f->swj_seq_calls++;
    f->last_seq_count = count;
    if (bytes > sizeof(f->last_seq_data)) {
        bytes = (uint32_t)sizeof(f->last_seq_data);
    }
    memcpy(f->last_seq_data, data, bytes);
}

static uint8_t cb_swd_transfer(nyausb_cmsis_dap_t *dap, void *user,
                               uint32_t request, uint32_t *data)
{
    dap_fixture_t *f = (dap_fixture_t *)user;

    (void)dap;
    if (f->swd_calls < (uint32_t)(sizeof(f->swd_requests) /
                                  sizeof(f->swd_requests[0]))) {
        f->swd_requests[f->swd_calls] = request;
    }
    f->swd_calls++;
    if (f->swd_wait_left > 0u) {
        f->swd_wait_left--;
        return NYAUSB_CMSIS_DAP_ACK_WAIT;
    }
    if ((request & NYAUSB_CMSIS_DAP_XFER_RNW) != 0u) {
        if (data != NULL) {
            *data = f->swd_read_value;
        }
    } else if (data != NULL) {
        if (f->swd_write_count < (uint32_t)(sizeof(f->swd_writes) /
                                            sizeof(f->swd_writes[0]))) {
            f->swd_writes[f->swd_write_count] = *data;
        }
        f->swd_write_count++;
    }
    return NYAUSB_CMSIS_DAP_ACK_OK;
}

static void cb_jtag_sequence(nyausb_cmsis_dap_t *dap, void *user,
                             uint8_t info, const uint8_t *tdi, uint8_t *tdo)
{
    dap_fixture_t *f = (dap_fixture_t *)user;
    uint8_t bits = (uint8_t)(info & 0x3Fu);
    uint32_t bytes;

    (void)dap;
    (void)tdi;
    f->jtag_seq_calls++;
    if (bits == 0u) {
        bits = 64u;
    }
    bytes = (bits + 7u) / 8u;
    if (tdo != NULL) {
        uint32_t i;
        for (i = 0u; i < bytes; i++) {
            tdo[i] = (uint8_t)(0xA5u + i);
        }
    }
}

static void cb_jtag_ir(nyausb_cmsis_dap_t *dap, void *user, uint32_t ir)
{
    dap_fixture_t *f = (dap_fixture_t *)user;

    (void)dap;
    f->jtag_ir_calls++;
    f->last_jtag_ir = ir;
}

static uint32_t cb_jtag_idcode(nyausb_cmsis_dap_t *dap, void *user)
{
    dap_fixture_t *f = (dap_fixture_t *)user;

    (void)dap;
    f->jtag_idcode_calls++;
    return f->jtag_idcode_value;
}

static void cb_jtag_write_abort(nyausb_cmsis_dap_t *dap, void *user,
                                uint32_t data)
{
    dap_fixture_t *f = (dap_fixture_t *)user;

    (void)dap;
    (void)data;
    f->jtag_abort_calls++;
}

static uint8_t cb_jtag_transfer(nyausb_cmsis_dap_t *dap, void *user,
                                uint32_t request, uint32_t *data)
{
    dap_fixture_t *f = (dap_fixture_t *)user;

    (void)dap;
    (void)request;
    f->jtag_transfer_calls++;
    if (data != NULL && (request & NYAUSB_CMSIS_DAP_XFER_RNW) != 0u) {
        *data = 0x12345678u;
    }
    return NYAUSB_CMSIS_DAP_ACK_OK;
}

static void cb_delay_us(nyausb_cmsis_dap_t *dap, void *user, uint32_t us)
{
    dap_fixture_t *f = (dap_fixture_t *)user;

    (void)dap;
    f->delay_calls++;
    f->delay_total += us;
}

static void cb_led(nyausb_cmsis_dap_t *dap, void *user, uint8_t led, bool on)
{
    dap_fixture_t *f = (dap_fixture_t *)user;

    (void)dap;
    f->led_calls++;
    f->last_led = led;
    f->last_led_on = on ? 1u : 0u;
}

static uint8_t cb_reset_target(nyausb_cmsis_dap_t *dap, void *user)
{
    dap_fixture_t *f = (dap_fixture_t *)user;

    (void)dap;
    f->reset_calls++;
    return 1u;
}

static void fixture_init(dap_fixture_t *f, bool with_jtag)
{
    nyausb_cmsis_dap_config_t cfg;
    nyausb_cmsis_dap_callbacks_t cb;

    memset(f, 0, sizeof(*f));
    mock_backend_init(&f->mock);
    memset(&cfg, 0, sizeof(cfg));
    cfg.vendor = rom_str("nyausb-vendor");
    cfg.product = rom_str("nyausb-dap");
    cfg.serial = rom_str("DAP-TEST-1");
    cfg.fw_version = rom_str("0.2");
    cfg.jtag_dev_count = 2u;
    memset(&cb, 0, sizeof(cb));
    cb.connect = cb_connect;
    cb.set_pins = cb_set_pins;
    cb.set_clock = cb_set_clock;
    cb.swj_sequence = cb_swj_sequence;
    cb.swd_transfer = cb_swd_transfer;
    cb.delay_us = cb_delay_us;
    cb.led = cb_led;
    cb.reset_target = cb_reset_target;
    if (with_jtag) {
        cb.jtag_sequence = cb_jtag_sequence;
        cb.jtag_ir = cb_jtag_ir;
        cb.jtag_idcode = cb_jtag_idcode;
        cb.jtag_write_abort = cb_jtag_write_abort;
        cb.jtag_transfer = cb_jtag_transfer;
    }
    nyausb_cmsis_dap_init(&f->dap, f, &cfg, &cb);
    f->fns[0] = &f->dap.function;
    f->cfg = make_dev_config();
    CHECK_EQ(NYAUSB_OK,
             nyausb_init(&f->dev, &f->mock.backend, &f->cfg, f->fns, 1u));
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f->dev, true));
}

static void fixture_deinit(dap_fixture_t *f)
{
    nyausb_deinit(&f->dev);
    CHECK_EQ(0u, f->mock.event_overflow);
}

static void enumerate_configured(dap_fixture_t *f)
{
    vhost_result_t r;

    vhost_reset(&f->dev, &f->mock);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f->dev, &f->mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0100u, 0u, 18u, NULL,
                           0u, &r));
    CHECK_EQ(18u, r.length);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_ADDRESS, 9u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL,
                           0u, &r));
    CHECK(nyausb_is_configured(&f->dev));
    CHECK(nyausb_cmsis_dap_is_configured(&f->dap));
}

static void send_dap(dap_fixture_t *f, const uint8_t *req, uint8_t *resp)
{
    uint8_t pkt[DAP_PKT];
    uint16_t transferred = 0u;

    memset(pkt, 0, sizeof(pkt));
    memcpy(pkt, req, DAP_PKT);
    CHECK(vhost_ep_out(&f->dev, &f->mock, 0x01u, pkt, DAP_PKT,
                       NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(DAP_PKT, transferred);
    CHECK_EQ(1u, mock_ep(&f->mock, 0x81u)->busy);
    CHECK_EQ(DAP_PKT, mock_ep(&f->mock, 0x81u)->len);
    CHECK(vhost_ep_in(&f->dev, &f->mock, 0x81u, resp, DAP_PKT,
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(DAP_PKT, transferred);
    CHECK_EQ(1u, mock_ep(&f->mock, 0x01u)->busy);
}

static void test_dap_descriptors_and_enumeration(void)
{
    dap_fixture_t f;
    vhost_result_t r;

    fixture_init(&f, true);
    CHECK(!nyausb_cmsis_dap_is_configured(&f.dap));
    CHECK_EQ(NYAUSB_CMSIS_DAP_PORT_DISABLED, nyausb_cmsis_dap_port(&f.dap));

    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL,
                           0u, &r));
    /* cfg 9 + interface 9 + HID 9 + interrupt IN 7 + interrupt OUT 7. */
    CHECK_EQ(41u, r.length);
    CHECK_EQ(41u, r.data[2]);
    CHECK_EQ(1u, r.data[4]);
    CHECK_EQ(NYAUSB_DESC_INTERFACE, r.data[10]);
    CHECK_EQ(3u, r.data[14]); /* HID class */
    CHECK_EQ(2u, r.data[13]); /* two endpoints */
    CHECK_EQ(0x21u, r.data[19]);
    CHECK_EQ(0x22u, r.data[24]);
    CHECK_EQ(33u, r.data[25]); /* report descriptor length */
    CHECK_EQ(0x81u, r.data[29]);
    CHECK_EQ(64u, r.data[31]);
    CHECK_EQ(1u, r.data[33]); /* default interval 1 ms */
    CHECK_EQ(0x01u, r.data[36]);
    CHECK_EQ(64u, r.data[38]);
    CHECK_EQ(1u, r.data[40]);

    /* HID and report descriptors via standard interface GET_DESCRIPTOR. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x2100u, 0u, 9u, NULL, 0u,
                           &r));
    CHECK_EQ(9u, r.length);
    CHECK_MEM(f.dap.hid_desc, r.data, 9u);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x2200u, 0u, 64u, NULL,
                           0u, &r));
    CHECK_EQ(33u, r.length);
    CHECK_EQ(0x06u, r.data[0]);
    CHECK_EQ(0xFFu, r.data[2]);

    enumerate_configured(&f);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->enabled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(DAP_PKT, mock_ep(&f.mock, 0x01u)->len);
    fixture_deinit(&f);
}

static void test_dap_control_feature_and_idle(void)
{
    dap_fixture_t f;
    vhost_result_t r;
    uint8_t out_data = 0x3Cu;

    fixture_init(&f, true);
    enumerate_configured(&f);

    /* Default feature report = 0. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, 0x01u,
                           0x0300u, 0u, 1u, NULL, 0u, &r));
    CHECK_EQ(1u, r.length);
    CHECK_EQ(0u, r.data[0]);

    /* SET_REPORT feature, then read it back. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT, 0x09u,
                           0x0300u, 0u, 1u, &out_data, 1u, &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, 0x01u,
                           0x0300u, 0u, 1u, NULL, 0u, &r));
    CHECK_EQ(1u, r.length);
    CHECK_EQ(0x3Cu, r.data[0]);

    /* SET_IDLE / GET_IDLE. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT, 0x0Au,
                           0x0500u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, 0x02u,
                           0u, 0u, 1u, NULL, 0u, &r));
    CHECK_EQ(1u, r.length);
    CHECK_EQ(5u, r.data[0]);

    fixture_deinit(&f);
}

static void test_dap_info_and_connect(void)
{
    dap_fixture_t f;
    uint8_t req[DAP_PKT];
    uint8_t resp[DAP_PKT];

    fixture_init(&f, true);
    enumerate_configured(&f);

    /* DAP_Info vendor. */
    memset(req, 0, sizeof(req));
    req[0] = 0x00u;
    req[1] = 1u;
    send_dap(&f, req, resp);
    CHECK_EQ(0x00u, resp[0]);
    CHECK_EQ(14u, resp[1]);
    CHECK_MEM("nyausb-vendor", resp + 2, 13u);
    CHECK_EQ(0u, resp[15]);

    /* DAP_Info product / serial / fw. */
    req[1] = 2u;
    send_dap(&f, req, resp);
    CHECK_EQ(11u, resp[1]);
    CHECK_MEM("nyausb-dap", resp + 2, 10u);
    req[1] = 3u;
    send_dap(&f, req, resp);
    CHECK_EQ(11u, resp[1]);
    CHECK_MEM("DAP-TEST-1", resp + 2, 10u);
    req[1] = 4u;
    send_dap(&f, req, resp);
    CHECK_EQ(4u, resp[1]);
    CHECK_MEM("0.2", resp + 2, 3u);

    /* Capabilities SWD|JTAG, packet count, packet size. */
    req[1] = 0xF0u;
    send_dap(&f, req, resp);
    CHECK_EQ(1u, resp[1]);
    CHECK_EQ(0x03u, resp[2]);
    req[1] = 0xFEu;
    send_dap(&f, req, resp);
    CHECK_EQ(1u, resp[1]);
    CHECK_EQ(1u, resp[2]);
    req[1] = 0xFFu;
    send_dap(&f, req, resp);
    CHECK_EQ(2u, resp[1]);
    CHECK_EQ(64u, resp[2]);
    CHECK_EQ(0u, resp[3]);

    /* DAP_HostStatus LED. */
    memset(req, 0, sizeof(req));
    req[0] = 0x01u;
    req[1] = 0u;
    req[2] = 1u;
    send_dap(&f, req, resp);
    CHECK_EQ(0x01u, resp[0]);
    CHECK_EQ(0u, resp[1]);
    CHECK_EQ(1u, f.led_calls);
    CHECK_EQ(0u, f.last_led);
    CHECK_EQ(1u, f.last_led_on);

    /* DAP_Connect autodetect -> SWD. */
    memset(req, 0, sizeof(req));
    req[0] = 0x02u;
    req[1] = 0u;
    send_dap(&f, req, resp);
    CHECK_EQ(0x02u, resp[0]);
    CHECK_EQ(1u, resp[1]);
    CHECK_EQ(1u, f.connect_calls);
    CHECK_EQ(1u, f.last_port);
    CHECK_EQ(1u, nyausb_cmsis_dap_port(&f.dap));

    /* DAP_Disconnect. */
    memset(req, 0, sizeof(req));
    req[0] = 0x03u;
    send_dap(&f, req, resp);
    CHECK_EQ(0x03u, resp[0]);
    CHECK_EQ(0u, resp[1]);
    CHECK_EQ(2u, f.connect_calls);
    CHECK_EQ(0u, f.last_port);
    CHECK_EQ(0u, nyausb_cmsis_dap_port(&f.dap));

    /* Unsupported port -> 0. */
    memset(req, 0, sizeof(req));
    req[0] = 0x02u;
    req[1] = 3u;
    send_dap(&f, req, resp);
    CHECK_EQ(0u, resp[1]);

    fixture_deinit(&f);
}

static void test_dap_swj_and_swd_commands(void)
{
    dap_fixture_t f;
    uint8_t req[DAP_PKT];
    uint8_t resp[DAP_PKT];

    fixture_init(&f, true);
    enumerate_configured(&f);

    /* Connect SWD. */
    memset(req, 0, sizeof(req));
    req[0] = 0x02u;
    req[1] = 1u;
    send_dap(&f, req, resp);
    CHECK_EQ(1u, resp[1]);

    /* DAP_TransferConfigure: idle=2, retry=3, match_retry=4. */
    memset(req, 0, sizeof(req));
    req[0] = 0x04u;
    req[1] = 2u;
    req[2] = 3u;
    req[3] = 0u;
    req[4] = 4u;
    req[5] = 0u;
    send_dap(&f, req, resp);
    CHECK_EQ(0x04u, resp[0]);
    CHECK_EQ(0u, resp[1]);
    CHECK_EQ(2u, f.dap.transfer_idle_cycles);
    CHECK_EQ(3u, f.dap.retry_count);
    CHECK_EQ(4u, f.dap.match_retry);

    /* DAP_SWJ_Clock. */
    memset(req, 0, sizeof(req));
    req[0] = 0x11u;
    req[1] = 0x40u;
    req[2] = 0x42u;
    req[3] = 0x0Fu;
    req[4] = 0u;
    send_dap(&f, req, resp);
    CHECK_EQ(0x11u, resp[0]);
    CHECK_EQ(0u, resp[1]);
    CHECK_EQ(1000000u, f.last_clock);
    req[1] = req[2] = req[3] = req[4] = 0u;
    send_dap(&f, req, resp);
    CHECK_EQ(0xFFu, resp[1]);

    /* DAP_SWJ_Sequence 12 bits. */
    memset(req, 0, sizeof(req));
    req[0] = 0x12u;
    req[1] = 12u;
    req[2] = 0xA5u;
    req[3] = 0x0Fu;
    send_dap(&f, req, resp);
    CHECK_EQ(0x12u, resp[0]);
    CHECK_EQ(0u, resp[1]);
    CHECK_EQ(12u, f.last_seq_count);
    CHECK_EQ(0xA5u, f.last_seq_data[0]);
    CHECK_EQ(0x0Fu, f.last_seq_data[1]);

    /* DAP_SWJ_Pins. */
    memset(req, 0, sizeof(req));
    req[0] = 0x10u;
    req[1] = 0x80u;
    req[2] = 0x80u;
    send_dap(&f, req, resp);
    CHECK_EQ(0x10u, resp[0]);
    CHECK_EQ(0x80u, resp[1]);
    CHECK_EQ(0x80u, f.last_pins_value);
    CHECK_EQ(0x80u, f.last_pins_select);

    /* DAP_SWD_Configure: turnaround=2, data_phase=1 -> 0x05. */
    memset(req, 0, sizeof(req));
    req[0] = 0x13u;
    req[1] = 0x05u;
    send_dap(&f, req, resp);
    CHECK_EQ(0u, resp[1]);
    CHECK_EQ(2u, f.dap.swd_turnaround);
    CHECK_EQ(1u, f.dap.swd_data_phase);

    /* DAP_Delay. */
    memset(req, 0, sizeof(req));
    req[0] = 0x09u;
    req[1] = 0x10u;
    req[2] = 0x00u;
    send_dap(&f, req, resp);
    CHECK_EQ(0u, resp[1]);
    CHECK_EQ(16u, f.delay_total);

    /* DAP_ResetTarget. */
    memset(req, 0, sizeof(req));
    req[0] = 0x0Au;
    send_dap(&f, req, resp);
    CHECK_EQ(0x0Au, resp[0]);
    CHECK_EQ(0u, resp[1]);
    CHECK_EQ(1u, resp[2]);
    CHECK_EQ(1u, f.reset_calls);

    /* DAP_Transfer: write DP_SELECT, then check write reads RDBUFF. */
    memset(req, 0, sizeof(req));
    req[0] = 0x05u; /* DAP_Transfer */
    req[1] = 0u;    /* DAP index */
    req[2] = 1u;    /* one transfer */
    req[3] = 0x08u; /* write DP_SELECT (A3=1) */
    req[4] = 0x78u;
    req[5] = 0x56u;
    req[6] = 0x34u;
    req[7] = 0x12u;
    f.swd_calls = 0u;
    f.swd_write_count = 0u;
    send_dap(&f, req, resp);
    CHECK_EQ(0x05u, resp[0]);
    CHECK_EQ(1u, resp[1]);
    CHECK_EQ(NYAUSB_CMSIS_DAP_ACK_OK, resp[2]);
    CHECK_EQ(2u, f.swd_calls);
    CHECK_EQ(0x08u, f.swd_requests[0]);
    CHECK_EQ(0x0Eu, f.swd_requests[1]); /* DP_RDBUFF | RnW */
    CHECK_EQ(1u, f.swd_write_count);
    CHECK_EQ(0x12345678u, f.swd_writes[0]);

    /* DAP_Transfer: AP read posting; data returned from RDBUFF. */
    memset(req, 0, sizeof(req));
    req[0] = 0x05u;
    req[1] = 0u;
    req[2] = 1u;
    req[3] = 0x07u; /* read AP register: APnDP|RnW|A2 */
    f.swd_calls = 0u;
    f.swd_read_value = 0xCAFEBABEu;
    send_dap(&f, req, resp);
    CHECK_EQ(1u, resp[1]);
    CHECK_EQ(NYAUSB_CMSIS_DAP_ACK_OK, resp[2]);
    CHECK_EQ(2u, f.swd_calls);
    CHECK_EQ(0x07u, f.swd_requests[0]);
    CHECK_EQ(0x0Eu, f.swd_requests[1]);
    CHECK_EQ(0xBEu, resp[3]);
    CHECK_EQ(0xBAu, resp[4]);
    CHECK_EQ(0xFEu, resp[5]);
    CHECK_EQ(0xCAu, resp[6]);

    /* WAIT retry: retry_count=3, two WAITs then OK. */
    f.swd_calls = 0u;
    f.swd_wait_left = 2u;
    memset(req, 0, sizeof(req));
    req[0] = 0x05u;
    req[1] = 0u;
    req[2] = 1u;
    req[3] = 0x08u; /* write DP_SELECT */
    req[4] = 0x01u;
    send_dap(&f, req, resp);
    CHECK_EQ(NYAUSB_CMSIS_DAP_ACK_OK, resp[2]);
    /* 2 WAIT + 1 write + 1 RDBUFF check = 4 calls. */
    CHECK_EQ(4u, f.swd_calls);

    /* TransferBlock read AP: 2 words -> post AP, read AP, read RDBUFF. */
    memset(req, 0, sizeof(req));
    req[0] = 0x06u; /* DAP_TransferBlock */
    req[1] = 0u;
    req[2] = 2u;
    req[3] = 0u;
    req[4] = 0x07u; /* AP read */
    f.swd_calls = 0u;
    f.swd_read_value = 0x11112222u;
    send_dap(&f, req, resp);
    CHECK_EQ(0x06u, resp[0]);
    CHECK_EQ(2u, resp[1]);
    CHECK_EQ(0u, resp[2]);
    CHECK_EQ(NYAUSB_CMSIS_DAP_ACK_OK, resp[3]);
    CHECK_EQ(0x22u, resp[4]);
    CHECK_EQ(0x22u, resp[8]);

    /* TransferBlock write 2 words: data + final RDBUFF check. */
    memset(req, 0, sizeof(req));
    req[0] = 0x06u;
    req[1] = 0u;
    req[2] = 2u;
    req[3] = 0u;
    req[4] = 0x08u;
    req[5] = 0x01u;
    req[6] = 0x00u;
    req[7] = 0x00u;
    req[8] = 0x00u;
    req[9] = 0x02u;
    req[10] = 0x00u;
    req[11] = 0x00u;
    req[12] = 0x00u;
    f.swd_calls = 0u;
    f.swd_write_count = 0u;
    send_dap(&f, req, resp);
    CHECK_EQ(2u, resp[1]);
    CHECK_EQ(0u, resp[2]);
    CHECK_EQ(NYAUSB_CMSIS_DAP_ACK_OK, resp[3]);
    CHECK_EQ(3u, f.swd_calls);
    CHECK_EQ(2u, f.swd_write_count);

    /* WriteABORT in SWD. */
    memset(req, 0, sizeof(req));
    req[0] = 0x08u;
    req[1] = 0u;
    req[2] = 0x04u;
    send_dap(&f, req, resp);
    CHECK_EQ(0u, resp[1]);

    fixture_deinit(&f);
}

static void test_dap_jtag_commands(void)
{
    dap_fixture_t f;
    uint8_t req[DAP_PKT];
    uint8_t resp[DAP_PKT];

    fixture_init(&f, true);
    enumerate_configured(&f);

    memset(req, 0, sizeof(req));
    req[0] = 0x02u;
    req[1] = 2u; /* JTAG */
    send_dap(&f, req, resp);
    CHECK_EQ(2u, resp[1]);

    /* JTAG Configure: two devices, IR lengths 4 and 5. */
    memset(req, 0, sizeof(req));
    req[0] = 0x15u;
    req[1] = 2u;
    req[2] = 4u;
    req[3] = 5u;
    send_dap(&f, req, resp);
    CHECK_EQ(0u, resp[1]);
    CHECK_EQ(0u, f.dap.jtag_ir_before[0]);
    CHECK_EQ(4u, f.dap.jtag_ir_before[1]);
    CHECK_EQ(5u, f.dap.jtag_ir_after[0]);
    CHECK_EQ(0u, f.dap.jtag_ir_after[1]);

    /* JTAG_Sequence: one sequence, 8 bits, TDO capture. */
    memset(req, 0, sizeof(req));
    req[0] = 0x14u;
    req[1] = 1u;
    req[2] = 0x88u; /* 8 TCK + TDO */
    req[3] = 0x55u;
    send_dap(&f, req, resp);
    CHECK_EQ(0x14u, resp[0]);
    CHECK_EQ(0u, resp[1]);
    CHECK_EQ(1u, f.jtag_seq_calls);
    CHECK_EQ(0xA5u, resp[2]);

    /* JTAG_IDCODE device 1. */
    memset(req, 0, sizeof(req));
    req[0] = 0x16u;
    req[1] = 1u;
    f.jtag_idcode_value = 0x4BA00477u;
    send_dap(&f, req, resp);
    CHECK_EQ(0x16u, resp[0]);
    CHECK_EQ(0u, resp[1]);
    CHECK_EQ(0x77u, resp[2]);
    CHECK_EQ(0x04u, resp[3]);
    CHECK_EQ(0xA0u, resp[4]);
    CHECK_EQ(0x4Bu, resp[5]);
    CHECK_EQ(0x0Eu, f.last_jtag_ir);

    /* JTAG_Transfer: read AP (1 request) returns RDBUFF data. */
    memset(req, 0, sizeof(req));
    req[0] = 0x05u;
    req[1] = 0u;
    req[2] = 1u;
    req[3] = 0x07u; /* AP read */
    f.jtag_transfer_calls = 0u;
    send_dap(&f, req, resp);
    CHECK_EQ(1u, resp[1]);
    CHECK_EQ(NYAUSB_CMSIS_DAP_ACK_OK, resp[2]);
    CHECK_EQ(0x78u, resp[3]);

    fixture_deinit(&f);
}

static void test_dap_invalid_and_disabled(void)
{
    dap_fixture_t f;
    uint8_t req[DAP_PKT];
    uint8_t resp[DAP_PKT];
    nyausb_cmsis_dap_config_t cfg;
    nyausb_cmsis_dap_callbacks_t cb;

    fixture_init(&f, false); /* SWD only, no JTAG callbacks */
    enumerate_configured(&f);

    /* Capabilities only SWD. */
    memset(req, 0, sizeof(req));
    req[0] = 0x00u;
    req[1] = 0xF0u;
    send_dap(&f, req, resp);
    CHECK_EQ(0x01u, resp[2]);

    /* JTAG connect fails. */
    memset(req, 0, sizeof(req));
    req[0] = 0x02u;
    req[1] = 2u;
    send_dap(&f, req, resp);
    CHECK_EQ(0u, resp[1]);
    CHECK_EQ(0u, nyausb_cmsis_dap_port(&f.dap));

    /* Transfer without connect -> zero response. */
    memset(req, 0, sizeof(req));
    req[0] = 0x05u;
    req[1] = 0u;
    req[2] = 1u;
    send_dap(&f, req, resp);
    CHECK_EQ(0x05u, resp[0]);
    CHECK_EQ(0u, resp[1]);
    CHECK_EQ(0u, resp[2]);

    /* Unknown command -> 0xFF. */
    memset(req, 0, sizeof(req));
    req[0] = 0x55u;
    send_dap(&f, req, resp);
    CHECK_EQ(0xFFu, resp[0]);
    fixture_deinit(&f);

    /* No callbacks at all -> init fails with unsupported. */
    memset(&f, 0, sizeof(f));
    mock_backend_init(&f.mock);
    memset(&cfg, 0, sizeof(cfg));
    memset(&cb, 0, sizeof(cb));
    nyausb_cmsis_dap_init(&f.dap, &f, &cfg, &cb);
    f.fns[0] = &f.dap.function;
    f.cfg = make_dev_config();
    CHECK(nyausb_init(&f.dev, &f.mock.backend, &f.cfg, f.fns, 1u) !=
          NYAUSB_OK);
}

int main(void)
{
    RUN_TEST(test_dap_descriptors_and_enumeration);
    RUN_TEST(test_dap_control_feature_and_idle);
    RUN_TEST(test_dap_info_and_connect);
    RUN_TEST(test_dap_swj_and_swd_commands);
    RUN_TEST(test_dap_jtag_commands);
    RUN_TEST(test_dap_invalid_and_disabled);
    printf("%d failure(s)\n", g_failures);
    return (g_failures == 0) ? 0 : 1;
}
