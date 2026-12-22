/*
 * nyausb host tests: HID function.
 */
#include <string.h>

#include "nyausb/nyausb.h"
#include "mock_backend.h"
#include "vhost.h"
#include "test_harness.h"

#define RT_STD_DEV_IN ((uint8_t)0x80u)
#define RT_STD_DEV_OUT ((uint8_t)0x00u)
#define RT_STD_EP_OUT ((uint8_t)0x02u)
#define RT_STD_EP_IN ((uint8_t)0x82u)
#define RT_STD_IF_IN ((uint8_t)0x81u)
#define RT_STD_IF_OUT ((uint8_t)0x01u)
#define RT_CLASS_IF_IN ((uint8_t)0xA1u)
#define RT_CLASS_IF_OUT ((uint8_t)0x21u)

#define HID_GET_REPORT 0x01u
#define HID_GET_IDLE 0x02u
#define HID_GET_PROTOCOL 0x03u
#define HID_SET_REPORT 0x09u
#define HID_SET_IDLE 0x0Au
#define HID_SET_PROTOCOL 0x0Bu

static const uint8_t test_report_desc[] = {
    0x06u, 0x00u, 0xFFu, /* Usage Page (vendor) */
    0x09u, 0x01u,        /* Usage 1 */
    0xA1u, 0x01u,        /* Collection (Application) */
    0x09u, 0x01u,        /* Usage 1 */
    0x15u, 0x00u,        /* Logical Min 0 */
    0x26u, 0xFFu, 0x00u, /* Logical Max 255 */
    0x75u, 0x08u,        /* Report Size 8 */
    0x95u, 0x08u,        /* Report Count 8 */
    0x81u, 0x02u,        /* Input */
    0x95u, 0x08u,        /* Report Count 8 */
    0x91u, 0x02u,        /* Output */
    0xC0u                /* End Collection */
};

static const uint8_t test_report_desc2[] = {
    0x06u, 0x00u, 0xFFu, 0x09u, 0x02u, 0xA1u, 0x01u,
    0x09u, 0x02u, 0x15u, 0x00u, 0x26u, 0xFFu, 0x00u,
    0x75u, 0x08u, 0x95u, 0x04u, 0x81u, 0x02u, 0xC0u
};

typedef struct hid_fixture {
    mock_backend_t mock;
    nyausb_device_t dev;
    nyausb_hid_t hid;
    nyausb_function_t *fns[1];
    nyausb_device_config_t cfg;

    uint32_t in_done_calls;
    nyausb_status_t last_in_status;
    uint16_t last_in_transferred;
    uint32_t out_ready_calls;
    uint8_t last_out[64];
    uint16_t last_out_len;
    uint32_t get_report_calls;
    uint8_t last_get_type;
    uint8_t last_get_id;
    uint16_t get_report_len;
    uint8_t get_report_bad;
    uint32_t set_report_calls;
    uint8_t last_set_type;
    uint8_t last_set_id;
    uint8_t last_set_data[64];
    uint16_t last_set_len;
} hid_fixture_t;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static nyausb_rom_t rom_bytes(const uint8_t *data, uint16_t len)
{
    return nyausb_rom_ram(data, len);
}

static nyausb_device_config_t make_config(void)
{
    nyausb_device_config_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    cfg.vid = 0x1209u;
    cfg.pid = 0x0003u;
    cfg.bcd_device = 0x0100u;
    cfg.max_power = 50u;
    cfg.manufacturer = rom_str("TestMfg");
    cfg.product = rom_str("HID Test");
    cfg.serial = rom_str("HID42");
    return cfg;
}

static nyausb_hid_config_t make_hid_config(uint8_t subclass, uint8_t protocol,
                                           uint8_t in_pkt, uint8_t out_pkt,
                                           uint8_t interval)
{
    nyausb_hid_config_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    cfg.report_desc = rom_bytes(test_report_desc,
                                (uint16_t)sizeof(test_report_desc));
    cfg.subclass = subclass;
    cfg.protocol = protocol;
    cfg.in_max_packet = in_pkt;
    cfg.out_max_packet = out_pkt;
    cfg.interval = interval;
    return cfg;
}

static void cb_in_done(nyausb_hid_t *hid, void *user, nyausb_status_t status,
                       uint16_t transferred)
{
    hid_fixture_t *f = (hid_fixture_t *)user;
    (void)hid;
    f->in_done_calls++;
    f->last_in_status = status;
    f->last_in_transferred = transferred;
}

static void cb_out_ready(nyausb_hid_t *hid, void *user, const uint8_t *data,
                         uint16_t len)
{
    hid_fixture_t *f = (hid_fixture_t *)user;
    (void)hid;
    f->out_ready_calls++;
    f->last_out_len = len;
    if (len > 0u) {
        if (len > (uint16_t)sizeof(f->last_out)) {
            len = (uint16_t)sizeof(f->last_out);
        }
        memcpy(f->last_out, data, len);
    }
}

static uint16_t cb_get_report(nyausb_hid_t *hid, void *user,
                              uint8_t report_type, uint8_t report_id,
                              uint8_t *buf, uint16_t max_len)
{
    hid_fixture_t *f = (hid_fixture_t *)user;
    uint16_t len;
    uint16_t i;

    (void)hid;
    f->get_report_calls++;
    f->last_get_type = report_type;
    f->last_get_id = report_id;
    if (f->get_report_bad != 0u) {
        return (uint16_t)(max_len + 1u);
    }
    len = f->get_report_len;
    if (len > max_len) {
        len = max_len;
    }
    for (i = 0u; i < len; i++) {
        buf[i] = (uint8_t)(0xA0u + i);
    }
    return len;
}

static void cb_set_report(nyausb_hid_t *hid, void *user, uint8_t report_type,
                          uint8_t report_id, const uint8_t *data, uint16_t len)
{
    hid_fixture_t *f = (hid_fixture_t *)user;
    (void)hid;
    f->set_report_calls++;
    f->last_set_type = report_type;
    f->last_set_id = report_id;
    f->last_set_len = len;
    if (len > 0u && data != NULL) {
        if (len > (uint16_t)sizeof(f->last_set_data)) {
            len = (uint16_t)sizeof(f->last_set_data);
        }
        memcpy(f->last_set_data, data, len);
    }
}

static void fixture_init_cfg(hid_fixture_t *f, const nyausb_hid_config_t *hc,
                             bool with_callbacks)
{
    nyausb_hid_callbacks_t cb;

    memset(f, 0, sizeof(*f));
    mock_backend_init(&f->mock);
    memset(&cb, 0, sizeof(cb));
    if (with_callbacks) {
        cb.in_done = cb_in_done;
        cb.out_ready = cb_out_ready;
        cb.get_report = cb_get_report;
        cb.set_report = cb_set_report;
    }
    nyausb_hid_init(&f->hid, f, hc, with_callbacks ? &cb : NULL);
    f->fns[0] = &f->hid.function;
    f->cfg = make_config();
    CHECK_EQ(NYAUSB_OK,
             nyausb_init(&f->dev, &f->mock.backend, &f->cfg, f->fns, 1u));
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f->dev, true));
}

static void fixture_init(hid_fixture_t *f, bool with_callbacks)
{
    nyausb_hid_config_t hc = make_hid_config(NYAUSB_HID_SUBCLASS_BOOT,
                                             NYAUSB_HID_PROTOCOL_KEYBOARD,
                                             8u, 8u, 0u);
    fixture_init_cfg(f, &hc, with_callbacks);
}

static void fixture_deinit(hid_fixture_t *f)
{
    nyausb_deinit(&f->dev);
    CHECK_EQ(0u, f->mock.event_overflow);
}

static void enumerate_configured(hid_fixture_t *f)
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
    CHECK(nyausb_hid_is_configured(&f->hid));
}

static void test_hid_descriptors_and_enumeration(void)
{
    hid_fixture_t f;
    vhost_result_t r;

    fixture_init(&f, false);
    CHECK(!nyausb_hid_is_configured(&f.hid));
    CHECK_EQ(0u, nyausb_hid_idle(&f.hid));
    CHECK_EQ(1u, nyausb_hid_protocol(&f.hid));
    CHECK_EQ(NYAUSB_ERR_STATE, nyausb_hid_write(&f.hid, "x", 1u));

    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL,
                           0u, &r));
    /* cfg 9 + interface 9 + HID 9 + interrupt IN 7 + interrupt OUT 7 */
    CHECK_EQ(41u, r.length);
    CHECK_EQ(41u, r.data[2]);
    CHECK_EQ(0u, r.data[3]);
    CHECK_EQ(1u, r.data[4]);

    /* Interface: HID, boot keyboard, 2 endpoints. */
    CHECK_EQ(9u, r.data[9]);
    CHECK_EQ(NYAUSB_DESC_INTERFACE, r.data[10]);
    CHECK_EQ(0u, r.data[11]);
    CHECK_EQ(0u, r.data[12]);
    CHECK_EQ(2u, r.data[13]);
    CHECK_EQ(NYAUSB_HID_CLASS, r.data[14]);
    CHECK_EQ(NYAUSB_HID_SUBCLASS_BOOT, r.data[15]);
    CHECK_EQ(NYAUSB_HID_PROTOCOL_KEYBOARD, r.data[16]);
    CHECK_EQ(0u, r.data[17]);

    /* HID descriptor. */
    CHECK_EQ(9u, r.data[18]);
    CHECK_EQ(NYAUSB_HID_DESC_HID, r.data[19]);
    CHECK_EQ(0x11u, r.data[20]);
    CHECK_EQ(0x01u, r.data[21]);
    CHECK_EQ(0u, r.data[22]);
    CHECK_EQ(1u, r.data[23]);
    CHECK_EQ(NYAUSB_HID_DESC_REPORT, r.data[24]);
    CHECK_EQ((uint8_t)(sizeof(test_report_desc) & 0xFFu), r.data[25]);
    CHECK_EQ(0u, r.data[26]);

    /* Interrupt IN: 8 bytes, default interval 10 ms. */
    CHECK_EQ(7u, r.data[27]);
    CHECK_EQ(NYAUSB_DESC_ENDPOINT, r.data[28]);
    CHECK_EQ(0x81u, r.data[29]);
    CHECK_EQ(NYAUSB_EP_TYPE_INTERRUPT, r.data[30]);
    CHECK_EQ(8u, r.data[31]);
    CHECK_EQ(0u, r.data[32]);
    CHECK_EQ(NYAUSB_HID_DEFAULT_INTERVAL, r.data[33]);

    /* Interrupt OUT: 8 bytes, interval 10 ms. */
    CHECK_EQ(7u, r.data[34]);
    CHECK_EQ(NYAUSB_DESC_ENDPOINT, r.data[35]);
    CHECK_EQ(0x01u, r.data[36]);
    CHECK_EQ(NYAUSB_EP_TYPE_INTERRUPT, r.data[37]);
    CHECK_EQ(8u, r.data[38]);
    CHECK_EQ(0u, r.data[39]);
    CHECK_EQ(NYAUSB_HID_DEFAULT_INTERVAL, r.data[40]);

    CHECK_EQ(0x81u, nyausb_ep_address(f.hid.ep_in));
    CHECK_EQ(0x01u, nyausb_ep_address(f.hid.ep_out));

    enumerate_configured(&f);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->enabled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(8u, mock_ep(&f.mock, 0x01u)->len);

    fixture_deinit(&f);
}

static void test_hid_in_only_and_interface_string(void)
{
    hid_fixture_t f;
    vhost_result_t r;
    nyausb_hid_config_t hc = make_hid_config(NYAUSB_HID_SUBCLASS_NONE,
                                             NYAUSB_HID_PROTOCOL_NONE,
                                             16u, 0u, 5u);
    const char *str = "HID Dev";
    size_t i;
    size_t n = strlen(str);

    hc.country_code = 33u;
    hc.interface_string = rom_str(str);
    fixture_init_cfg(&f, &hc, false);
    /* Strings: 1 manufacturer, 2 product, 3 serial, 4 interface. */
    CHECK_EQ(4u, f.hid.interface_string_index);

    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL,
                           0u, &r));
    /* cfg 9 + interface 9 + HID 9 + interrupt IN 7 */
    CHECK_EQ(34u, r.length);
    CHECK_EQ(1u, r.data[13]); /* one endpoint */
    CHECK_EQ(4u, r.data[17]); /* iInterface */
    CHECK_EQ(33u, r.data[22]); /* bCountryCode */
    CHECK_EQ(16u, r.data[31]);
    CHECK_EQ(5u, r.data[33]);
    CHECK(f.hid.ep_out == NULL);

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0304u, 0x0409u, 255u,
                           NULL, 0u, &r));
    CHECK_EQ(2u + (2u * n), r.length);
    CHECK_EQ(NYAUSB_DESC_STRING, r.data[1]);
    for (i = 0u; i < n; i++) {
        CHECK_EQ((unsigned char)str[i], r.data[2u + (2u * i)]);
        CHECK_EQ(0u, r.data[3u + (2u * i)]);
    }

    enumerate_configured(&f);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->reserved);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(16u, mock_ep(&f.mock, 0x81u)->spec.max_packet);
    fixture_deinit(&f);
}

static void test_hid_invalid_configs(void)
{
    hid_fixture_t f;
    nyausb_hid_config_t hc;
    nyausb_rom_t empty = nyausb_rom_empty();

    /* Empty report descriptor. */
    memset(&f, 0, sizeof(f));
    mock_backend_init(&f.mock);
    hc = make_hid_config(NYAUSB_HID_SUBCLASS_NONE, NYAUSB_HID_PROTOCOL_NONE,
                         8u, 0u, 0u);
    hc.report_desc = empty;
    nyausb_hid_init(&f.hid, &f, &hc, NULL);
    f.fns[0] = &f.hid.function;
    f.cfg = make_config();
    CHECK(nyausb_init(&f.dev, &f.mock.backend, &f.cfg, f.fns, 1u) !=
          NYAUSB_OK);

    /* Zero / oversized packets. */
    mock_backend_init(&f.mock);
    hc = make_hid_config(NYAUSB_HID_SUBCLASS_NONE, NYAUSB_HID_PROTOCOL_NONE,
                         0u, 0u, 0u);
    nyausb_hid_init(&f.hid, &f, &hc, NULL);
    f.fns[0] = &f.hid.function;
    CHECK(nyausb_init(&f.dev, &f.mock.backend, &f.cfg, f.fns, 1u) !=
          NYAUSB_OK);

    mock_backend_init(&f.mock);
    hc = make_hid_config(NYAUSB_HID_SUBCLASS_NONE, NYAUSB_HID_PROTOCOL_NONE,
                         65u, 0u, 0u);
    nyausb_hid_init(&f.hid, &f, &hc, NULL);
    f.fns[0] = &f.hid.function;
    CHECK(nyausb_init(&f.dev, &f.mock.backend, &f.cfg, f.fns, 1u) !=
          NYAUSB_OK);

    mock_backend_init(&f.mock);
    hc = make_hid_config(NYAUSB_HID_SUBCLASS_NONE, NYAUSB_HID_PROTOCOL_NONE,
                         8u, 65u, 0u);
    nyausb_hid_init(&f.hid, &f, &hc, NULL);
    f.fns[0] = &f.hid.function;
    CHECK(nyausb_init(&f.dev, &f.mock.backend, &f.cfg, f.fns, 1u) !=
          NYAUSB_OK);

    /* Invalid subclass/protocol combinations. */
    mock_backend_init(&f.mock);
    hc = make_hid_config(2u, 0u, 8u, 0u, 0u);
    nyausb_hid_init(&f.hid, &f, &hc, NULL);
    f.fns[0] = &f.hid.function;
    CHECK(nyausb_init(&f.dev, &f.mock.backend, &f.cfg, f.fns, 1u) !=
          NYAUSB_OK);

    mock_backend_init(&f.mock);
    hc = make_hid_config(NYAUSB_HID_SUBCLASS_NONE,
                         NYAUSB_HID_PROTOCOL_KEYBOARD, 8u, 0u, 0u);
    nyausb_hid_init(&f.hid, &f, &hc, NULL);
    f.fns[0] = &f.hid.function;
    CHECK(nyausb_init(&f.dev, &f.mock.backend, &f.cfg, f.fns, 1u) !=
          NYAUSB_OK);
}

static void test_hid_class_requests(void)
{
    hid_fixture_t f;
    vhost_result_t r;
    uint8_t out[NYAUSB_HID_CTRL_BUFFER_SIZE + 1u];
    uint8_t set_data[3] = {0x11u, 0x22u, 0x33u};
    uint8_t short_data[2] = {0xAAu, 0xBBu};

    fixture_init(&f, false);
    enumerate_configured(&f);

    /* HID descriptor: standard interface GET_DESCRIPTOR 0x21 (0x81). */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x2100u, 0u, 9u, NULL, 0u,
                           &r));
    CHECK_EQ(9u, r.length);
    CHECK_MEM(f.hid.hid_desc, r.data, 9u);
    /* Short read is clamped to wLength. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x2100u, 0u, 4u, NULL, 0u,
                           &r));
    CHECK_EQ(4u, r.length);
    CHECK_MEM(f.hid.hid_desc, r.data, 4u);

    /* Report descriptor (0x22). */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x2200u, 0u, 255u, NULL,
                           0u, &r));
    CHECK_EQ(sizeof(test_report_desc), r.length);
    CHECK_MEM(test_report_desc, r.data, sizeof(test_report_desc));

    /* Bad descriptor/index/interface/type/direction request -> STALL. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x2300u, 0u, 9u, NULL, 0u,
                           &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x2201u, 0u, 9u, NULL, 0u,
                           &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x2200u, 1u, 9u, NULL, 0u,
                           &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_OUT,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x2200u, 0u, 9u, NULL, 0u,
                           &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x2200u, 0u, 9u, NULL, 0u,
                           &r));

    /* Idle rate: default 0, SET_IDLE / GET_IDLE. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, HID_GET_IDLE, 0u,
                           0u, 1u, NULL, 0u, &r));
    CHECK_EQ(1u, r.length);
    CHECK_EQ(0u, r.data[0]);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT, HID_SET_IDLE,
                           0x1900u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(25u, nyausb_hid_idle(&f.hid));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, HID_GET_IDLE, 0u,
                           0u, 1u, NULL, 0u, &r));
    CHECK_EQ(25u, r.data[0]);
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT, HID_SET_IDLE,
                           0x1900u, 0u, 1u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, HID_SET_IDLE,
                           0x1900u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, HID_GET_IDLE, 0u,
                           0u, 0u, NULL, 0u, &r));

    /* Protocol: default report (1), boot (0), report (1). */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, HID_GET_PROTOCOL,
                           0u, 0u, 1u, NULL, 0u, &r));
    CHECK_EQ(1u, r.data[0]);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT, HID_SET_PROTOCOL,
                           0u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(0u, nyausb_hid_protocol(&f.hid));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, HID_GET_PROTOCOL,
                           0u, 0u, 1u, NULL, 0u, &r));
    CHECK_EQ(0u, r.data[0]);
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT, HID_SET_PROTOCOL,
                           2u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT, HID_SET_PROTOCOL,
                           1u, 0u, 1u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT, HID_SET_PROTOCOL,
                           1u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(1u, nyausb_hid_protocol(&f.hid));

    /* Without callbacks GET_REPORT / SET_REPORT stall. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, HID_GET_REPORT,
                           0x0100u, 0u, 8u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT, HID_SET_REPORT,
                           0x0200u, 0u, 2u, short_data, 2u, &r));

    /* Reinitialize with callbacks: GET_REPORT fills control buffer. */
    fixture_deinit(&f);
    fixture_init(&f, true);
    enumerate_configured(&f);
    f.get_report_len = 4u;
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, HID_GET_REPORT,
                           0x0100u, 0u, 8u, NULL, 0u, &r));
    CHECK_EQ(1u, f.get_report_calls);
    CHECK_EQ(NYAUSB_HID_REPORT_INPUT, f.last_get_type);
    CHECK_EQ(0u, f.last_get_id);
    CHECK_EQ(4u, r.length);
    CHECK_EQ(0xA0u, r.data[0]);
    CHECK_EQ(0xA3u, r.data[3]);

    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, HID_GET_REPORT,
                           0x0400u, 0u, 8u, NULL, 0u, &r));
    f.get_report_bad = 1u;
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, HID_GET_REPORT,
                           0x0100u, 0u, 8u, NULL, 0u, &r));
    f.get_report_bad = 0u;

    /* SET_REPORT control OUT data stage. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT, HID_SET_REPORT,
                           0x0205u, 0u, 3u, set_data, 3u, &r));
    CHECK_EQ(1u, f.set_report_calls);
    CHECK_EQ(NYAUSB_HID_REPORT_OUTPUT, f.last_set_type);
    CHECK_EQ(5u, f.last_set_id);
    CHECK_EQ(3u, f.last_set_len);
    CHECK_MEM(set_data, f.last_set_data, 3u);

    /* Short data stage, invalid type, too long, zero length -> STALL. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT, HID_SET_REPORT,
                           0x0200u, 0u, 3u, short_data, 2u, &r));
    CHECK_EQ(1u, f.set_report_calls);
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT, HID_SET_REPORT,
                           0x0400u, 0u, 3u, set_data, 3u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT, HID_SET_REPORT,
                           0x0200u, 0u,
                           (uint16_t)(NYAUSB_HID_CTRL_BUFFER_SIZE + 1u),
                           out, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT, HID_SET_REPORT,
                           0x0200u, 0u, 0u, NULL, 0u, &r));

    /* Deconfigure resets idle and protocol; reconfigure arms again. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 0u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK(!nyausb_hid_is_configured(&f.hid));
    CHECK_EQ(0u, nyausb_hid_idle(&f.hid));
    CHECK_EQ(1u, nyausb_hid_protocol(&f.hid));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK(nyausb_hid_is_configured(&f.hid));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    fixture_deinit(&f);
}

static void test_hid_in_reports(void)
{
    hid_fixture_t f;
    uint8_t data[8] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
    uint8_t out[16];
    uint16_t transferred;

    fixture_init(&f, true);
    enumerate_configured(&f);

    /* Argument validation. */
    CHECK_EQ(NYAUSB_ERR_INVALID, nyausb_hid_write(&f.hid, NULL, 4u));
    CHECK_EQ(NYAUSB_ERR_INVALID, nyausb_hid_write(&f.hid, data, 9u));
    CHECK_EQ(NYAUSB_ERR_INVALID, nyausb_hid_write(NULL, data, 4u));

    /* Write copies the data; caller may reuse its buffer. */
    CHECK_EQ(NYAUSB_OK, nyausb_hid_write(&f.hid, data, 8u));
    CHECK(nyausb_hid_in_busy(&f.hid));
    data[0] = 0xEEu;
    CHECK_EQ(NYAUSB_ERR_BUSY, nyausb_hid_write(&f.hid, data, 8u));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(8u, mock_ep(&f.mock, 0x81u)->len);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(8u, transferred);
    CHECK_EQ(1u, out[0]);
    CHECK_EQ(8u, out[7]);
    CHECK_EQ(1u, f.in_done_calls);
    CHECK_EQ(NYAUSB_XFER_OK, f.last_in_status);
    CHECK_EQ(8u, f.last_in_transferred);
    CHECK(!nyausb_hid_in_busy(&f.hid));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);

    /* Failed transfer still clears busy and reports status. */
    CHECK_EQ(NYAUSB_OK, nyausb_hid_write(&f.hid, data, 4u));
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_STALL, &transferred));
    CHECK_EQ(2u, f.in_done_calls);
    CHECK_EQ(NYAUSB_XFER_STALL, f.last_in_status);
    CHECK_EQ(0u, f.last_in_transferred);
    CHECK(!nyausb_hid_in_busy(&f.hid));

    /* Zero-length input report (ZLP) is supported. */
    CHECK_EQ(NYAUSB_OK, nyausb_hid_write(&f.hid, NULL, 0u));
    CHECK(nyausb_hid_in_busy(&f.hid));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->len);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(0u, transferred);
    CHECK_EQ(3u, f.in_done_calls);

    fixture_deinit(&f);
}

static void test_hid_out_reports_and_halt(void)
{
    hid_fixture_t f;
    vhost_result_t r;
    uint8_t data[8] = {0x10u, 0x20u, 0x30u, 0x40u, 0x50u, 0x60u, 0x70u, 0x80u};
    uint16_t transferred;

    fixture_init(&f, true);
    enumerate_configured(&f);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* OUT report callback and automatic re-arm. */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, data, 6u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(6u, transferred);
    CHECK_EQ(1u, f.out_ready_calls);
    CHECK_EQ(6u, f.last_out_len);
    CHECK_MEM(data, f.last_out, 6u);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* Empty OUT packet: no callback, still re-armed. */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, data, 0u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(1u, f.out_ready_calls);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* A STALL completion does not deliver a report and does not re-arm. */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, data, 4u, NYAUSB_XFER_STALL,
                       &transferred));
    CHECK_EQ(1u, f.out_ready_calls);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->busy);

    /* Set halt on OUT cancels the pending read; clear re-arms. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_SET_FEATURE, 0u, 0x01u, 0u, NULL, 0u, &r));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->stalled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->busy);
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
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, data, 8u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(2u, f.out_ready_calls);
    CHECK_EQ(8u, f.last_out_len);

    /* IN halt cancels in-flight report; new writes fail until clear. */
    {
        uint8_t ep_in = nyausb_ep_address(f.hid.ep_in);
        CHECK_EQ(0x81u, ep_in);
        CHECK_EQ(NYAUSB_OK, nyausb_hid_write(&f.hid, data, 8u));
        CHECK_EQ(NYAUSB_OK,
                 vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                               NYAUSB_REQ_SET_FEATURE, 0u, ep_in, 0u, NULL, 0u,
                               &r));
        CHECK_EQ(0u, mock_ep(&f.mock, ep_in)->busy);
        CHECK(!nyausb_hid_in_busy(&f.hid));
        CHECK_EQ(NYAUSB_ERR_STATE, nyausb_hid_write(&f.hid, data, 8u));
        CHECK_EQ(NYAUSB_ERR_STATE, nyausb_hid_write(&f.hid, data, 8u));
        CHECK_EQ(NYAUSB_OK,
                 vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                               NYAUSB_REQ_CLEAR_FEATURE, 0u, ep_in, 0u, NULL, 0u,
                               &r));
        CHECK_EQ(NYAUSB_OK, nyausb_hid_write(&f.hid, data, 8u));
        CHECK_EQ(1u, mock_ep(&f.mock, ep_in)->busy);
    }

    fixture_deinit(&f);
}

static void test_hid_non_boot_protocol_requests(void)
{
    hid_fixture_t f;
    vhost_result_t r;
    nyausb_hid_config_t hc = make_hid_config(NYAUSB_HID_SUBCLASS_NONE,
                                             NYAUSB_HID_PROTOCOL_NONE,
                                             8u, 0u, 10u);

    fixture_init_cfg(&f, &hc, false);
    enumerate_configured(&f);
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN, HID_GET_PROTOCOL,
                           0u, 0u, 1u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT, HID_SET_PROTOCOL,
                           0u, 0u, 0u, NULL, 0u, &r));
    fixture_deinit(&f);
}

static void test_hid_composite(void)
{
    mock_backend_t mock;
    nyausb_device_t dev;
    nyausb_device_config_t cfg;
    nyausb_hid_t hid1;
    nyausb_hid_t hid2;
    nyausb_function_t *fns[2];
    hid_fixture_t cb1;
    hid_fixture_t cb2;
    nyausb_hid_config_t hc1;
    nyausb_hid_config_t hc2;
    vhost_result_t r;
    uint8_t out[16];
    uint16_t transferred;

    memset(&cb1, 0, sizeof(cb1));
    memset(&cb2, 0, sizeof(cb2));
    mock_backend_init(&mock);
    hc1 = make_hid_config(NYAUSB_HID_SUBCLASS_BOOT,
                          NYAUSB_HID_PROTOCOL_KEYBOARD, 8u, 8u, 10u);
    hc2 = make_hid_config(NYAUSB_HID_SUBCLASS_BOOT,
                          NYAUSB_HID_PROTOCOL_MOUSE, 8u, 0u, 10u);
    hc2.report_desc = rom_bytes(test_report_desc2,
                                (uint16_t)sizeof(test_report_desc2));
    nyausb_hid_callbacks_t hcb;

    memset(&hcb, 0, sizeof(hcb));
    hcb.in_done = cb_in_done;
    nyausb_hid_init(&hid1, &cb1, &hc1, &hcb);
    nyausb_hid_init(&hid2, &cb2, &hc2, &hcb);
    fns[0] = &hid1.function;
    fns[1] = &hid2.function;
    cfg = make_config();
    CHECK_EQ(NYAUSB_OK,
             nyausb_init(&dev, &mock.backend, &cfg, fns, 2u));
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&dev, true));

    vhost_reset(&dev, &mock);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&dev, &mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL,
                           0u, &r));
    /* One cfg header (9) + keyboard HID (32) + mouse HID (25) = 66. */
    CHECK_EQ(66u, r.length);
    CHECK_EQ(2u, r.data[4]);
    CHECK_EQ(0u, r.data[11]);
    CHECK_EQ(1u, r.data[43]); /* second interface number */
    CHECK_EQ(0x82u, nyausb_ep_address(hid2.ep_in));
    CHECK_EQ(0x01u, nyausb_ep_address(hid1.ep_out));

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&dev, &mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_ADDRESS, 5u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&dev, &mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK(nyausb_hid_is_configured(&hid1));
    CHECK(nyausb_hid_is_configured(&hid2));
    CHECK_EQ(0x81u, nyausb_ep_address(hid1.ep_in));
    CHECK_EQ(0x82u, nyausb_ep_address(hid2.ep_in));
    CHECK_EQ(0x01u, nyausb_ep_address(hid1.ep_out));
    CHECK(hid2.ep_out == NULL);

    CHECK_EQ(NYAUSB_OK, nyausb_hid_write(&hid1, (const uint8_t *)"ABCDEFGH", 8u));
    CHECK_EQ(NYAUSB_OK, nyausb_hid_write(&hid2, (const uint8_t *)"12345678", 8u));
    CHECK(vhost_ep_in(&dev, &mock, 0x81u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_MEM("ABCDEFGH", out, 8u);
    CHECK_EQ(1u, cb1.in_done_calls);
    CHECK_EQ(0u, cb2.in_done_calls);
    CHECK(vhost_ep_in(&dev, &mock, 0x82u, out, (uint16_t)sizeof(out),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_MEM("12345678", out, 8u);
    CHECK_EQ(1u, cb2.in_done_calls);

    nyausb_deinit(&dev);
    CHECK_EQ(0u, mock.event_overflow);
}

int main(void)
{
    RUN_TEST(test_hid_descriptors_and_enumeration);
    RUN_TEST(test_hid_in_only_and_interface_string);
    RUN_TEST(test_hid_invalid_configs);
    RUN_TEST(test_hid_class_requests);
    RUN_TEST(test_hid_in_reports);
    RUN_TEST(test_hid_out_reports_and_halt);
    RUN_TEST(test_hid_non_boot_protocol_requests);
    RUN_TEST(test_hid_composite);

    printf("\n%d failure(s)\n", g_failures);
    return (g_failures == 0) ? 0 : 1;
}
