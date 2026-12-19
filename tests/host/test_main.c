/*
 * nyausb host tests: portable core + functions + virtual backend/host.
 */
#include <stdio.h>
#include <string.h>

#include "nyausb/nyausb.h"
#include "mock_backend.h"
#include "vhost.h"
#include "test_function.h"

/* ------------------------------------------------------------------------- */
/* Tiny test harness                                                         */
/* ------------------------------------------------------------------------- */

static int g_failures;
static const char *g_current_test = "";

#define CHECK(cond)                                                           \
    do {                                                                      \
        if (!(cond)) {                                                        \
            printf("  FAIL %s:%d: %s\n", g_current_test, __LINE__, #cond);    \
            g_failures++;                                                     \
        }                                                                     \
    } while (0)

static void check_eq_impl(long expected, long actual, const char *expr,
                          int line)
{
    if (expected != actual) {
        printf("  FAIL %s:%d: %s (expected %ld, got %ld)\n", g_current_test,
               line, expr, expected, actual);
        g_failures++;
    }
}

#define CHECK_EQ(expected, actual)                                            \
    check_eq_impl((long)(expected), (long)(actual), #actual, __LINE__)

static void check_mem_impl(const void *expected, const void *actual,
                           unsigned long len, int line)
{
    if (len > 0u && memcmp(expected, actual, (size_t)len) != 0) {
        printf("  FAIL %s:%d: memory differs (%lu bytes)\n", g_current_test,
               line, len);
        g_failures++;
    }
}

#define CHECK_MEM(expected, actual, len)                                      \
    check_mem_impl((expected), (actual), (unsigned long)(len), __LINE__)

/* Request type shortcuts for vhost_control(). */
#define RT_STD_DEV_IN ((uint8_t)0x80u)
#define RT_STD_DEV_OUT ((uint8_t)0x00u)
#define RT_STD_IF_IN ((uint8_t)0x81u)
#define RT_STD_IF_OUT ((uint8_t)0x01u)
#define RT_STD_EP_IN ((uint8_t)0x82u)
#define RT_STD_EP_OUT ((uint8_t)0x02u)
#define RT_VENDOR_IF_IN ((uint8_t)0xC1u)
#define RT_VENDOR_IF_OUT ((uint8_t)0x41u)
#define RT_VENDOR_EP_IN ((uint8_t)0xC2u)

/* ------------------------------------------------------------------------- */
/* Fixtures and helpers                                                      */
/* ------------------------------------------------------------------------- */

typedef struct fixture {
    mock_backend_t mock;
    nyausb_device_t dev;
    test_function_ctx_t ctx;
    nyausb_function_t fn;
    nyausb_function_t *fns[2];
    nyausb_device_config_t cfg;
} fixture_t;

typedef struct fixture2 {
    mock_backend_t mock;
    nyausb_device_t dev;
    test_function_ctx_t ctx_a;
    test_function_ctx_t ctx_b;
    nyausb_function_t fn_a;
    nyausb_function_t fn_b;
    nyausb_function_t *fns[2];
    nyausb_device_config_t cfg;
} fixture2_t;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static nyausb_device_config_t make_config(void)
{
    nyausb_device_config_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    cfg.vid = 0x1234u;
    cfg.pid = 0x5678u;
    cfg.bcd_device = 0x0100u;
    cfg.attributes = NYAUSB_CONFIG_ATTR_SELF_POWERED |
                     NYAUSB_CONFIG_ATTR_REMOTE_WAKEUP;
    cfg.max_power = 50u; /* 100 mA */
    cfg.manufacturer = rom_str("TestMfg");
    cfg.product = rom_str("Nyausb Test");
    cfg.serial = rom_str("SN42");
    cfg.configuration = rom_str("Default");
    return cfg;
}

static void fixture_init_with_cfg(fixture_t *f, nyausb_device_config_t cfg)
{
    memset(f, 0, sizeof(*f));
    mock_backend_init(&f->mock);
    test_function_setup(&f->ctx, &f->fn);
    f->fns[0] = &f->fn;
    f->fns[1] = NULL;
    f->cfg = cfg;
    CHECK_EQ(NYAUSB_OK, nyausb_init(&f->dev, &f->mock.backend, &f->cfg,
                                    f->fns, 1u));
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f->dev, true));
}

static void fixture_init(fixture_t *f)
{
    fixture_init_with_cfg(f, make_config());
}

static void fixture_deinit(fixture_t *f)
{
    nyausb_deinit(&f->dev);
    CHECK_EQ(0u, f->mock.event_overflow);
}

static void fixture2_init(fixture2_t *f)
{
    memset(f, 0, sizeof(*f));
    mock_backend_init(&f->mock);
    test_function_setup(&f->ctx_a, &f->fn_a);
    test_function_setup(&f->ctx_b, &f->fn_b);
    f->fns[0] = &f->fn_a;
    f->fns[1] = &f->fn_b;
    f->cfg = make_config();
    CHECK_EQ(NYAUSB_OK, nyausb_init(&f->dev, &f->mock.backend, &f->cfg,
                                    f->fns, 2u));
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f->dev, true));
}

static void fixture2_deinit(fixture2_t *f)
{
    nyausb_deinit(&f->dev);
    CHECK_EQ(0u, f->mock.event_overflow);
}

static void inject_event(nyausb_device_t *dev, mock_backend_t *mock,
                         const nyausb_event_t *event)
{
    CHECK(mock_event_push(mock, event));
    nyausb_task(dev);
}

static void inject_setup(nyausb_device_t *dev, mock_backend_t *mock,
                         const uint8_t raw[8])
{
    nyausb_event_t event;

    memset(&event, 0, sizeof(event));
    event.type = NYAUSB_EVENT_SETUP;
    memcpy(event.u.setup.setup, raw, 8u);
    inject_event(dev, mock, &event);
}

static void inject_status_done(nyausb_device_t *dev, mock_backend_t *mock)
{
    nyausb_event_t event;

    mock->ep0_mode = MOCK_EP0_IDLE;
    memset(&event, 0, sizeof(event));
    event.type = NYAUSB_EVENT_EP0_STATUS_DONE;
    inject_event(dev, mock, &event);
}

static void do_reset(fixture_t *f)
{
    vhost_reset(&f->dev, &f->mock);
}

static void enumerate_to_configured(fixture_t *f)
{
    vhost_result_t r;

    vhost_reset(&f->dev, &f->mock);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_IN,
                                      NYAUSB_REQ_GET_DESCRIPTOR, 0x0100u, 0u,
                                      18u, NULL, 0u, &r));
    CHECK_EQ(18u, r.length);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
                                      NYAUSB_REQ_SET_ADDRESS, 9u, 0u, 0u, NULL,
                                      0u, &r));
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
                                      NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u,
                                      NULL, 0u, &r));
    CHECK(nyausb_is_configured(&f->dev));
}

static const uint8_t *find_desc(const uint8_t *desc, uint16_t len,
                                uint8_t type, unsigned int nth)
{
    uint16_t off = 0u;

    while (off + 2u <= len) {
        uint8_t blen = desc[off];
        if (blen < 2u || (uint16_t)(off + blen) > len) {
            break;
        }
        if (desc[off + 1u] == type) {
            if (nth == 0u) {
                return desc + off;
            }
            nth--;
        }
        off = (uint16_t)(off + blen);
    }
    return NULL;
}

static const uint8_t *find_interface_desc(const uint8_t *cfg, uint16_t len,
                                          uint8_t iface, uint8_t alt)
{
    uint16_t off = 0u;

    while (off + 2u <= len) {
        uint8_t blen = cfg[off];
        if (blen < 2u || (uint16_t)(off + blen) > len) {
            break;
        }
        if (cfg[off + 1u] == NYAUSB_DESC_INTERFACE && blen >= 9u &&
            cfg[off + 2u] == iface && cfg[off + 3u] == alt) {
            return cfg + off;
        }
        off = (uint16_t)(off + blen);
    }
    return NULL;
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

/* ------------------------------------------------------------------------- */
/* Tests                                                                     */
/* ------------------------------------------------------------------------- */

static void test_init_validation(void)
{
    fixture_t f;
    fixture_t bad;

    fixture_init(&f);
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f.dev, false));
    CHECK_EQ(0u, f.mock.connected);
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f.dev, true));
    CHECK_EQ(1u, f.mock.connected);
    CHECK_EQ(0u, nyausb_device_address(&f.dev));
    CHECK(!nyausb_is_configured(&f.dev));
    CHECK_EQ(1u, f.mock.init_count);

    CHECK_EQ(NYAUSB_ERR_INVALID,
             nyausb_init(NULL, &f.mock.backend, &f.cfg, f.fns, 1u));
    CHECK_EQ(NYAUSB_ERR_INVALID,
             nyausb_init(&f.dev, &f.mock.backend, &f.cfg, f.fns, 0u));
    CHECK_EQ(NYAUSB_ERR_INVALID,
             nyausb_init(&f.dev, &f.mock.backend, &f.cfg, NULL, 1u));
    fixture_deinit(&f);

    /* Backend without full-speed capability must be rejected. */
    memset(&bad, 0, sizeof(bad));
    mock_backend_init(&bad.mock);
    bad.mock.caps = NYAUSB_BACKEND_CAP_REMOTE_WAKEUP;
    test_function_setup(&bad.ctx, &bad.fn);
    bad.fns[0] = &bad.fn;
    bad.fns[1] = NULL;
    bad.cfg = make_config();
    CHECK_EQ(NYAUSB_ERR_UNSUPPORTED,
             nyausb_init(&bad.dev, &bad.mock.backend, &bad.cfg, bad.fns, 1u));
    CHECK_EQ(1u, bad.mock.deinit_count);

    /* Remote wakeup requested but unsupported by backend. */
    memset(&bad, 0, sizeof(bad));
    mock_backend_init(&bad.mock);
    bad.mock.caps = NYAUSB_BACKEND_CAP_FULL_SPEED;
    test_function_setup(&bad.ctx, &bad.fn);
    bad.fns[0] = &bad.fn;
    bad.fns[1] = NULL;
    bad.cfg = make_config();
    CHECK_EQ(NYAUSB_ERR_UNSUPPORTED,
             nyausb_init(&bad.dev, &bad.mock.backend, &bad.cfg, bad.fns, 1u));
    CHECK_EQ(1u, bad.mock.deinit_count);

    /* Invalid EP0 max packet size. */
    memset(&bad, 0, sizeof(bad));
    mock_backend_init(&bad.mock);
    bad.mock.ep0_max_packet = 10u;
    test_function_setup(&bad.ctx, &bad.fn);
    bad.fns[0] = &bad.fn;
    bad.fns[1] = NULL;
    bad.cfg = make_config();
    CHECK_EQ(NYAUSB_ERR_UNSUPPORTED,
             nyausb_init(&bad.dev, &bad.mock.backend, &bad.cfg, bad.fns, 1u));
    CHECK_EQ(1u, bad.mock.deinit_count);
}

static void test_device_descriptor_and_reset(void)
{
    fixture_t f;
    vhost_result_t r;

    fixture_init(&f);
    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(0u, nyausb_device_address(&f.dev));
    CHECK(!nyausb_is_configured(&f.dev));

    /* Initial 8-byte device descriptor read. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0100u, 0u, 8u, NULL, 0u,
                           &r));
    CHECK_EQ(NYAUSB_OK, r.status);
    CHECK_EQ(8u, r.length);
    CHECK_EQ(1u, r.packet_count);
    CHECK_EQ(8u, r.packet_lengths[0]);
    CHECK_EQ(18u, r.data[0]);
    CHECK_EQ(NYAUSB_DESC_DEVICE, r.data[1]);
    CHECK_EQ(0x00u, r.data[2]);
    CHECK_EQ(0x02u, r.data[3]);
    CHECK_EQ(64u, r.data[7]);

    /* Full device descriptor (host asks for 64). */
    memset(&r, 0, sizeof(r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0100u, 0u, 64u, NULL, 0u,
                           &r));
    CHECK_EQ(18u, r.length);
    CHECK_EQ(1u, r.packet_count);
    CHECK_EQ(18u, r.packet_lengths[0]);
    CHECK_EQ(0x34u, r.data[8]);
    CHECK_EQ(0x12u, r.data[9]);
    CHECK_EQ(0x78u, r.data[10]);
    CHECK_EQ(0x56u, r.data[11]);
    CHECK_EQ(0x00u, r.data[12]);
    CHECK_EQ(0x01u, r.data[13]);
    CHECK_EQ(1u, r.data[14]); /* manufacturer */
    CHECK_EQ(2u, r.data[15]); /* product */
    CHECK_EQ(3u, r.data[16]); /* serial */
    CHECK_EQ(1u, r.data[17]); /* bNumConfigurations */

    /* wLength = 0: no data stage, status IN only. */
    memset(&r, 0, sizeof(r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0100u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(0u, r.length);
    CHECK_EQ(0u, r.packet_count);

    /* Unsupported standard descriptor type: device qualifier. */
    memset(&r, 0, sizeof(r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0600u, 0u, 10u, NULL, 0u,
                           &r));
    CHECK_EQ(NYAUSB_ERR_STALL, r.status);
    CHECK_EQ(1u, f.mock.ep0_stall_count);
    CHECK_EQ(0u, f.mock.address);

    fixture_deinit(&f);
}

static void test_set_address_timing(void)
{
    fixture_t f;
    uint8_t raw[8] = {0u, NYAUSB_REQ_SET_ADDRESS, 5u, 0u, 0u, 0u, 0u, 0u};

    fixture_init(&f);
    vhost_reset(&f.dev, &f.mock);

    inject_setup(&f.dev, &f.mock, raw);
    CHECK_EQ(MOCK_EP0_STATUS_IN, f.mock.ep0_mode);
    CHECK_EQ(0u, f.mock.address);
    CHECK_EQ(0u, nyausb_device_address(&f.dev));
    CHECK_EQ(0u, f.mock.set_address_count);

    inject_status_done(&f.dev, &f.mock);
    CHECK_EQ(5u, f.mock.address);
    CHECK_EQ(5u, nyausb_device_address(&f.dev));
    CHECK_EQ(1u, f.mock.set_address_count);
    CHECK_EQ(MOCK_EP0_IDLE, f.mock.ep0_mode);

    fixture_deinit(&f);
}

static void test_configuration_and_config_descriptor(void)
{
    fixture_t f;
    vhost_result_t r;
    const uint8_t *d;

    fixture_init(&f);
    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_ADDRESS, 5u, 0u, 0u, NULL, 0u, &r));

    /* GET_CONFIGURATION before configure -> 0 */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_CONFIGURATION, 0u, 0u, 1u, NULL, 0u,
                           &r));
    CHECK_EQ(1u, r.length);
    CHECK_EQ(0u, r.data[0]);

    /* Full configuration descriptor. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL, 0u,
                           &r));
    CHECK_EQ(38u, r.length);
    CHECK_EQ(38u, r.data[0 + 2]);
    CHECK_EQ(0u, r.data[3]);
    CHECK_EQ(1u, r.data[4]);   /* bNumInterfaces */
    CHECK_EQ(1u, r.data[5]);   /* bConfigurationValue */
    CHECK_EQ(4u, r.data[6]);   /* iConfiguration */
    CHECK_EQ(0xE0u, r.data[7]); /* bus powered + self powered + wakeup */
    CHECK_EQ(50u, r.data[8]);  /* bMaxPower */
    d = find_interface_desc(r.data, r.length, 0u, 0u);
    CHECK(d != NULL);
    if (d != NULL) {
        CHECK_EQ(9u, d[0]);
        CHECK_EQ(NYAUSB_DESC_INTERFACE, d[1]);
        CHECK_EQ(0u, d[2]);
        CHECK_EQ(0u, d[3]);
        CHECK_EQ(2u, d[4]);
        CHECK_EQ(0xFFu, d[5]);
        CHECK_EQ(0xFFu, d[6]);
        CHECK_EQ(0xFFu, d[7]);
        CHECK_EQ(0u, d[8]);
    }
    CHECK_EQ(24, (int)(find_desc(r.data, r.length, NYAUSB_DESC_ENDPOINT, 0u) -
                       r.data));
    CHECK_EQ(31, (int)(find_desc(r.data, r.length, NYAUSB_DESC_ENDPOINT, 1u) -
                       r.data));
    CHECK_EQ(0x81u, r.data[26]);
    CHECK_EQ(NYAUSB_EP_TYPE_BULK, r.data[27]);
    CHECK_EQ(64u, r.data[28]);
    CHECK_EQ(0u, r.data[29]);
    CHECK_EQ(0u, r.data[30]);
    CHECK_EQ(0x01u, r.data[33]);
    CHECK_EQ(NYAUSB_EP_TYPE_BULK, r.data[34]);
    CHECK_EQ(64u, r.data[35]);
    CHECK_EQ(0u, r.data[36]);
    CHECK_EQ(0u, r.data[37]);

    /* Short read of the configuration descriptor. */
    memset(&r, 0, sizeof(r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 9u, NULL, 0u,
                           &r));
    CHECK_EQ(9u, r.length);
    CHECK_EQ(9u, r.packet_lengths[0]);
    CHECK_EQ(38u, r.data[2]);

    /* SET_CONFIGURATION 1 */
    memset(&r, 0, sizeof(r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(NYAUSB_OK, r.status);
    CHECK(nyausb_is_configured(&f.dev));
    CHECK_EQ(1u, f.ctx.configured);
    CHECK_EQ(1u, f.ctx.configured_calls);
    CHECK(f.ctx.ep_in != NULL);
    CHECK(f.ctx.ep_out != NULL);
    CHECK_EQ(0x81u, nyausb_ep_address(f.ctx.ep_in));
    CHECK_EQ(0x01u, nyausb_ep_address(f.ctx.ep_out));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->enabled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy); /* OUT read armed */
    CHECK_EQ(1u, f.mock.set_address_count);

    /* GET_CONFIGURATION -> 1 */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_CONFIGURATION, 0u, 0u, 1u, NULL, 0u,
                           &r));
    CHECK_EQ(1u, r.length);
    CHECK_EQ(1u, r.data[0]);

    /* Setting the same configuration again is idempotent. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(1u, f.ctx.configured_calls);

    /* Unsupported configuration value. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 2u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK(nyausb_is_configured(&f.dev));

    /* Unconfigure. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 0u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK(!nyausb_is_configured(&f.dev));
    CHECK_EQ(0u, f.ctx.configured);
    CHECK_EQ(1u, f.ctx.deconfigured_calls);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->enabled);
    CHECK_EQ(NYAUSB_ERR_STATE,
             nyausb_ep_write(f.ctx.ep_in, "x", 1u, 0u));
    CHECK_EQ(NYAUSB_ERR_STATE, test_function_rearm_out(&f.ctx));

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK(nyausb_is_configured(&f.dev));
    CHECK_EQ(2u, f.ctx.configured_calls);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* Reset returns to default state. */
    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(0u, nyausb_device_address(&f.dev));
    CHECK(!nyausb_is_configured(&f.dev));
    CHECK_EQ(0u, f.ctx.configured);
    CHECK_EQ(2u, f.ctx.deconfigured_calls);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->enabled);

    fixture_deinit(&f);
}

static void test_string_descriptors(void)
{
    fixture_t f;
    vhost_result_t r;
    const uint8_t lang_expected[4] = {4u, NYAUSB_DESC_STRING, 0x09u, 0x04u};

    fixture_init(&f);
    vhost_reset(&f.dev, &f.mock);

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0300u, 0u, 255u, NULL, 0u,
                           &r));
    CHECK_EQ(4u, r.length);
    CHECK_MEM(lang_expected, r.data, 4u);

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0301u, 0x0409u, 255u,
                           NULL, 0u, &r));
    expect_ascii_string(&r, "TestMfg");
    CHECK_EQ(16u, r.length);
    CHECK_EQ(1u, r.packet_count);

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0302u, 0x0409u, 255u,
                           NULL, 0u, &r));
    expect_ascii_string(&r, "Nyausb Test");

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0303u, 0x0409u, 255u,
                           NULL, 0u, &r));
    expect_ascii_string(&r, "SN42");

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0304u, 0x0409u, 255u,
                           NULL, 0u, &r));
    expect_ascii_string(&r, "Default");

    /* Partial read of string 1 (first 6 bytes). */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0301u, 0x0409u, 6u, NULL,
                           0u, &r));
    CHECK_EQ(6u, r.length);
    CHECK_EQ(6u, r.packet_lengths[0]);
    CHECK_EQ(16u, r.data[0]); /* bLength of the whole string descriptor */
    CHECK_EQ(NYAUSB_DESC_STRING, r.data[1]);
    CHECK_EQ('T', r.data[2]);
    CHECK_EQ(0u, r.data[3]);
    CHECK_EQ('e', r.data[4]);
    CHECK_EQ(0u, r.data[5]);

    /* Unsupported language. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0301u, 0x0407u, 255u,
                           NULL, 0u, &r));
    /* Missing string index. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0305u, 0x0409u, 255u,
                           NULL, 0u, &r));

    fixture_deinit(&f);
}

static void test_control_in_zlp_and_class_descriptor(void)
{
    fixture_t f;
    vhost_result_t r;
    uint8_t model[128];
    uint8_t class_data[70];
    unsigned int i;

    fixture_init(&f);
    vhost_reset(&f.dev, &f.mock);

    memcpy(f.ctx.ram_reply, "HELLO", 5u);
    f.ctx.ram_reply_len = 5u;
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN, 0x01u, 0u, 0u,
                           10u, NULL, 0u, &r));
    CHECK_EQ(5u, r.length);
    CHECK_EQ(1u, r.packet_count);
    CHECK_EQ(5u, r.packet_lengths[0]);
    CHECK_MEM("HELLO", r.data, 5u);

    /* Invalid interface indices and unknown requests. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN, 0x01u, 0u, 1u,
                           10u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN, 0x01u, 0u, 0x0100u,
                           10u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN, 0x33u, 0u, 0u,
                           10u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN, 0x03u, 0u, 0u,
                           10u, NULL, 0u, &r));

    /* No-data request: no data packets, status IN only. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT, 0x04u, 0u, 0u, 0u,
                           NULL, 0u, &r));
    CHECK_EQ(0u, r.length);
    CHECK_EQ(0u, r.packet_count);

    /* Zero-length data stage when wLength > 0: one zero-length data packet. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN, 0x05u, 0u, 0u,
                           10u, NULL, 0u, &r));
    CHECK_EQ(0u, r.length);
    CHECK_EQ(1u, r.packet_count);
    CHECK_EQ(0u, r.packet_lengths[0]);

    /* 64 bytes, wLength=255: data packet + ZLP + status OUT. */
    for (i = 0u; i < 64u; i++) {
        f.ctx.ram_reply[i] = (uint8_t)i;
    }
    f.ctx.ram_reply_len = 64u;
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN, 0x01u, 0u, 0u,
                           255u, NULL, 0u, &r));
    CHECK_EQ(64u, r.length);
    CHECK_EQ(2u, r.packet_count);
    CHECK_EQ(64u, r.packet_lengths[0]);
    CHECK_EQ(0u, r.packet_lengths[1]);
    CHECK_MEM(f.ctx.ram_reply, r.data, 64u);

    /* 64 bytes, wLength=64: no ZLP. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN, 0x01u, 0u, 0u,
                           64u, NULL, 0u, &r));
    CHECK_EQ(64u, r.length);
    CHECK_EQ(1u, r.packet_count);
    CHECK_EQ(64u, r.packet_lengths[0]);

    /* 64 bytes, wLength=65: ZLP needed because host expects more. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN, 0x01u, 0u, 0u,
                           65u, NULL, 0u, &r));
    CHECK_EQ(64u, r.length);
    CHECK_EQ(2u, r.packet_count);
    CHECK_EQ(64u, r.packet_lengths[0]);
    CHECK_EQ(0u, r.packet_lengths[1]);

    /* 128 bytes, wLength=200: two full packets + ZLP. */
    for (i = 0u; i < 128u; i++) {
        model[i] = (uint8_t)(i ^ 0x5Au);
        f.ctx.ram_reply[i] = model[i];
    }
    f.ctx.ram_reply_len = 128u;
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN, 0x01u, 0u, 0u,
                           200u, NULL, 0u, &r));
    CHECK_EQ(128u, r.length);
    CHECK_EQ(3u, r.packet_count);
    CHECK_EQ(64u, r.packet_lengths[0]);
    CHECK_EQ(64u, r.packet_lengths[1]);
    CHECK_EQ(0u, r.packet_lengths[2]);
    CHECK_MEM(model, r.data, 128u);

    /* 63 bytes: short packet terminates data stage, no ZLP. */
    f.ctx.ram_reply_len = 63u;
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN, 0x01u, 0u, 0u,
                           255u, NULL, 0u, &r));
    CHECK_EQ(63u, r.length);
    CHECK_EQ(1u, r.packet_count);

    /* 100 bytes: 64 + 36, no ZLP. */
    f.ctx.ram_reply_len = 100u;
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN, 0x01u, 0u, 0u,
                           255u, NULL, 0u, &r));
    CHECK_EQ(100u, r.length);
    CHECK_EQ(2u, r.packet_count);
    CHECK_EQ(64u, r.packet_lengths[0]);
    CHECK_EQ(36u, r.packet_lengths[1]);

    /* Host requests less than the function supplied. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN, 0x01u, 0u, 0u,
                           10u, NULL, 0u, &r));
    CHECK_EQ(10u, r.length);
    CHECK_EQ(1u, r.packet_count);
    CHECK_EQ(10u, r.packet_lengths[0]);

    /* Class-specific descriptor through interface recipient. */
    for (i = 0u; i < 70u; i++) {
        class_data[i] = (uint8_t)(0xA0u + i);
    }
    f.ctx.class_desc = class_data;
    f.ctx.class_desc_len = 70u;
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x2200u, 0u, 255u, NULL,
                           0u, &r));
    CHECK_EQ(70u, r.length);
    CHECK_EQ(2u, r.packet_count);
    CHECK_EQ(64u, r.packet_lengths[0]);
    CHECK_EQ(6u, r.packet_lengths[1]);
    CHECK_MEM(class_data, r.data, 70u);

    /* Same descriptor with device recipient (routed by wIndex interface). */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x2200u, 0u, 255u, NULL,
                           0u, &r));
    CHECK_EQ(70u, r.length);
    CHECK_MEM(class_data, r.data, 70u);
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x2200u, 5u, 255u, NULL,
                           0u, &r));

    fixture_deinit(&f);
}

static void test_control_out_data_stage(void)
{
    fixture_t f;
    vhost_result_t r;
    uint8_t out_data[128];
    unsigned int i;

    fixture_init(&f);
    vhost_reset(&f.dev, &f.mock);
    for (i = 0u; i < 128u; i++) {
        out_data[i] = (uint8_t)(i * 3u + 1u);
    }

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT, 0x02u, 0u, 0u, 4u,
                           out_data, 4u, &r));
    CHECK_EQ(1u, f.ctx.control_rx_count);
    CHECK_EQ(4u, f.ctx.control_rx_len);
    CHECK_MEM(out_data, f.ctx.control_rx, 4u);
    CHECK_EQ(0u, r.length);
    CHECK_EQ(0u, r.packet_count);

    /* 100 bytes: 64 + 36. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT, 0x02u, 0u, 0u,
                           100u, out_data, 100u, &r));
    CHECK_EQ(2u, f.ctx.control_rx_count);
    CHECK_EQ(100u, f.ctx.control_rx_len);
    CHECK_MEM(out_data, f.ctx.control_rx, 100u);

    /* Short data stage: host sends only 3 of requested 10 bytes. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT, 0x02u, 0u, 0u,
                           10u, out_data, 3u, &r));
    CHECK_EQ(3u, f.ctx.control_rx_len);
    CHECK_MEM(out_data, f.ctx.control_rx, 3u);

    /* Exactly wLength=64: full packet completes data stage by length. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT, 0x02u, 0u, 0u,
                           64u, out_data, 64u, &r));
    CHECK_EQ(64u, f.ctx.control_rx_len);
    CHECK_MEM(out_data, f.ctx.control_rx, 64u);

    /* 64 bytes sent for wLength=100: host terminates with zero-length OUT. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT, 0x02u, 0u, 0u,
                           100u, out_data, 64u, &r));
    CHECK_EQ(64u, f.ctx.control_rx_len);
    CHECK_MEM(out_data, f.ctx.control_rx, 64u);

    /* Function rejects data in control_data: status stage must stall. */
    f.ctx.stall_control_data = 1u;
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT, 0x02u, 0u, 0u, 4u,
                           out_data, 4u, &r));
    CHECK_EQ(6u, f.ctx.control_rx_count);
    CHECK_EQ(4u, f.ctx.control_rx_len);
    f.ctx.stall_control_data = 0u;

    /* wLength larger than the function buffer: stall before any data. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT, 0x02u, 0u, 0u,
                           129u, out_data, 4u, &r));
    CHECK_EQ(6u, f.ctx.control_rx_count);

    /* Data stage expected by wLength, but function accepted no data. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT, 0x04u, 0u, 0u, 4u,
                           out_data, 4u, &r));

    /* Invalid interface. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_OUT, 0x02u, 0u, 2u, 4u,
                           out_data, 4u, &r));

    fixture_deinit(&f);
}

static void test_endpoints_transfers_stall_status(void)
{
    fixture_t f;
    uint8_t in_data[64];
    uint8_t out_data[64];
    uint8_t host_buf[64];
    vhost_result_t r;
    uint16_t transferred;
    unsigned int i;

    fixture_init(&f);
    for (i = 0u; i < 64u; i++) {
        in_data[i] = (uint8_t)(0x40u + i);
        out_data[i] = (uint8_t)(0xC0u + i);
    }
    enumerate_to_configured(&f);
    CHECK_EQ(1u, f.mock.connected);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* OUT transfer; function re-arms automatically. */
    transferred = 0u;
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, out_data, 4u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(4u, transferred);
    CHECK_EQ(1u, f.ctx.ep_out_count);
    CHECK_EQ(4u, f.ctx.ep_out_len);
    CHECK_EQ(NYAUSB_XFER_OK, f.ctx.ep_out_last_status);
    CHECK_MEM(out_data, f.ctx.ep_out_buf, 4u);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* Second OUT transfer, 64 bytes. */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, out_data, 64u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(64u, transferred);
    CHECK_EQ(2u, f.ctx.ep_out_count);
    CHECK_EQ(64u, f.ctx.ep_out_len);
    CHECK_MEM(out_data, f.ctx.ep_out_buf, 64u);

    /* No auto re-arm: host gets NAK (no pending read). */
    f.ctx.auto_rearm_out = 0u;
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, out_data, 2u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK(!vhost_ep_out(&f.dev, &f.mock, 0x01u, out_data, 2u, NYAUSB_XFER_OK,
                        &transferred));
    CHECK_EQ(NYAUSB_OK, test_function_rearm_out(&f.ctx));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    /* IN transfer: busy, completion, callback. */
    CHECK_EQ(NYAUSB_OK, test_function_send_in(&f.ctx, in_data, 10u, 0u));
    CHECK_EQ(NYAUSB_ERR_BUSY, test_function_send_in(&f.ctx, in_data, 10u, 0u));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->busy);
    CHECK_EQ(10u, mock_ep(&f.mock, 0x81u)->len);
    memset(host_buf, 0, sizeof(host_buf));
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, host_buf, sizeof(host_buf),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(10u, transferred);
    CHECK_MEM(in_data, host_buf, 10u);
    CHECK_EQ(1u, f.ctx.ep_in_count);
    CHECK_EQ(10u, f.ctx.ep_in_last_transferred);
    CHECK_EQ(NYAUSB_XFER_OK, f.ctx.ep_in_last_status);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);

    /* ZLP flag is forwarded to the backend. */
    CHECK_EQ(NYAUSB_OK,
             test_function_send_in(&f.ctx, in_data, 64u, NYAUSB_XFER_ZLP));
    CHECK_EQ(NYAUSB_XFER_ZLP, mock_ep(&f.mock, 0x81u)->flags);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, host_buf, sizeof(host_buf),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(64u, transferred);
    CHECK_EQ(2u, f.ctx.ep_in_count);

    /* Failed transfer completes with error and frees the endpoint. */
    CHECK_EQ(NYAUSB_OK, test_function_send_in(&f.ctx, in_data, 3u, 0u));
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, host_buf, sizeof(host_buf),
                      NYAUSB_XFER_ERROR, &transferred));
    CHECK_EQ(0u, transferred);
    CHECK_EQ(NYAUSB_XFER_ERROR, f.ctx.ep_in_last_status);
    CHECK_EQ(3u, f.ctx.ep_in_count);
    CHECK_EQ(NYAUSB_OK, test_function_send_in(&f.ctx, in_data, 3u, 0u));
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, host_buf, sizeof(host_buf),
                      NYAUSB_XFER_OK, &transferred));

    /* Direction mismatch. */
    CHECK_EQ(NYAUSB_ERR_INVALID, nyausb_ep_write(f.ctx.ep_out, in_data, 1u, 0u));
    CHECK_EQ(NYAUSB_ERR_INVALID,
             nyausb_ep_read(f.ctx.ep_in, host_buf, 1u, 0u));

    /* Host sets ENDPOINT_HALT via standard request. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_SET_FEATURE, 0u, 0x81u, 0u, NULL, 0u, &r));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->stalled);
    CHECK_EQ(1u, f.ctx.ep_halt_calls);
    CHECK_EQ(1u, f.ctx.last_halt);
    CHECK_EQ(NYAUSB_ERR_STATE, test_function_send_in(&f.ctx, in_data, 1u, 0u));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_IN,
                           NYAUSB_REQ_GET_STATUS, 0u, 0x81u, 2u, NULL, 0u, &r));
    CHECK_EQ(2u, r.length);
    CHECK_EQ(1u, r.data[0]);
    CHECK_EQ(0u, r.data[1]);

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_CLEAR_FEATURE, 0u, 0x81u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->stalled);
    CHECK_EQ(2u, f.ctx.ep_halt_calls);
    CHECK_EQ(0u, f.ctx.last_halt);
    CHECK_EQ(NYAUSB_OK, test_function_send_in(&f.ctx, in_data, 4u, 0u));
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, host_buf, sizeof(host_buf),
                      NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(4u, transferred);

    /* Halt is rejected while a transfer is pending. */
    CHECK_EQ(NYAUSB_OK, test_function_send_in(&f.ctx, in_data, 4u, 0u));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_SET_FEATURE, 0u, 0x81u, 0u, NULL, 0u, &r));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->stalled);
    CHECK(vhost_ep_in(&f.dev, &f.mock, 0x81u, host_buf, sizeof(host_buf),
                      NYAUSB_XFER_OK, &transferred));

    /* Unknown/invalid endpoints. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_IN,
                           NYAUSB_REQ_GET_STATUS, 0u, 0x83u, 2u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_SET_FEATURE, 0u, 0x83u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_IN,
                           NYAUSB_REQ_GET_STATUS, 0u, 0x80u, 2u, NULL, 0u, &r));
    CHECK_EQ(0u, r.data[0]);

    /* OUT error path: callback sees error, endpoint is not re-armed. */
    f.ctx.auto_rearm_out = 0u;
    /* Current OUT read is still armed from earlier. */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, out_data, 4u,
                       NYAUSB_XFER_ERROR, &transferred));
    CHECK_EQ(0u, transferred);
    CHECK_EQ(NYAUSB_XFER_ERROR, f.ctx.ep_out_last_status);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->busy);

    fixture_deinit(&f);
}

static void test_alt_setting_switch(void)
{
    fixture_t f;
    vhost_result_t r;
    const uint8_t *d;
    uint8_t data[4] = {1u, 2u, 3u, 4u};
    uint16_t transferred;

    memset(&f, 0, sizeof(f));
    mock_backend_init(&f.mock);
    test_function_setup(&f.ctx, &f.fn);
    f.ctx.with_alt = 1u; /* read during describe(), so set before nyausb_init */
    f.fns[0] = &f.fn;
    f.fns[1] = NULL;
    f.cfg = make_config();
    CHECK_EQ(NYAUSB_OK,
             nyausb_init(&f.dev, &f.mock.backend, &f.cfg, f.fns, 1u));
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f.dev, true));

    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL, 0u,
                           &r));
    /* 9 header + 9 iface alt0 + 6 raw + 7 ep + 7 ep + 9 iface alt1 = 47 */
    CHECK_EQ(47u, r.length);
    CHECK_EQ(47u, r.data[2]);
    CHECK_EQ(1u, r.data[4]);
    d = find_interface_desc(r.data, r.length, 0u, 0u);
    CHECK(d != NULL);
    if (d != NULL) {
        CHECK_EQ(2u, d[4]);
    }
    d = find_interface_desc(r.data, r.length, 0u, 1u);
    CHECK(d != NULL);
    if (d != NULL) {
        CHECK_EQ(9u, d[0]);
        CHECK_EQ(1u, d[3]);
        CHECK_EQ(0u, d[4]);
    }

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_ADDRESS, 9u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->enabled);

    /* GET_INTERFACE -> 0 */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_IN,
                           NYAUSB_REQ_GET_INTERFACE, 0u, 0u, 1u, NULL, 0u, &r));
    CHECK_EQ(1u, r.length);
    CHECK_EQ(0u, r.data[0]);

    /* Switch to alt 1: endpoints of alt 0 are disabled. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_OUT,
                           NYAUSB_REQ_SET_INTERFACE, 1u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(1u, f.ctx.set_interface_calls);
    CHECK_EQ(0u, f.ctx.last_set_interface);
    CHECK_EQ(1u, f.ctx.last_set_alt);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->enabled);
    CHECK_EQ(NYAUSB_ERR_STATE, test_function_send_in(&f.ctx, data, 4u, 0u));
    CHECK_EQ(NYAUSB_ERR_STATE, test_function_rearm_out(&f.ctx));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_IN,
                           NYAUSB_REQ_GET_INTERFACE, 0u, 0u, 1u, NULL, 0u, &r));
    CHECK_EQ(1u, r.data[0]);

    /* Same alt: no callback, no changes. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_OUT,
                           NYAUSB_REQ_SET_INTERFACE, 1u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(1u, f.ctx.set_interface_calls);

    /* Callback failure: rollback to alt 1. */
    f.ctx.fail_set_interface = 1u;
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_OUT,
                           NYAUSB_REQ_SET_INTERFACE, 0u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(2u, f.ctx.set_interface_calls);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_IN,
                           NYAUSB_REQ_GET_INTERFACE, 0u, 0u, 1u, NULL, 0u, &r));
    CHECK_EQ(1u, r.data[0]);
    f.ctx.fail_set_interface = 0u;

    /* Back to alt 0: endpoints are enabled again, handles remain valid. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_OUT,
                           NYAUSB_REQ_SET_INTERFACE, 0u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(3u, f.ctx.set_interface_calls);
    CHECK_EQ(0u, f.ctx.last_set_alt);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(NYAUSB_OK, test_function_rearm_out(&f.ctx));
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, data, 4u, NYAUSB_XFER_OK,
                       &transferred));
    CHECK_EQ(4u, transferred);
    CHECK_EQ(NYAUSB_OK, test_function_send_in(&f.ctx, data, 4u, 0u));

    /* Invalid alt setting. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_OUT,
                           NYAUSB_REQ_SET_INTERFACE, 2u, 0u, 0u, NULL, 0u, &r));

    fixture_deinit(&f);
}

static void test_composite_functions_and_routing(void)
{
    fixture2_t f;
    vhost_result_t r;
    const uint8_t *d;
    static const uint8_t unicode_str[] = {
        'A', 0xC3u, 0xA9u, 0xE2u, 0x82u, 0xACu, 0xF0u, 0x9Fu, 0x98u, 0x80u
    };
    static const uint8_t unicode_expected[] = {
        12u, 0x03u,
        0x41u, 0x00u, /* A */
        0xE9u, 0x00u, /* e-acute */
        0xACu, 0x20u, /* euro */
        0x3Du, 0xD8u, 0x00u, 0xDEu /* U+1F600 */
    };
    static const uint8_t class_a[7] = {'A', '_', 'C', 'L', 'A', 'S', 'S'};
    static const uint8_t class_b[12] = {'B', '_', 'C', 'L', 'A', 'S', 'S',
                                        '_', 'D', 'E', 'S', 'C'};

    memset(&f, 0, sizeof(f));
    mock_backend_init(&f.mock);
    test_function_setup(&f.ctx_a, &f.fn_a);
    test_function_setup(&f.ctx_b, &f.fn_b);
    f.ctx_a.interface_count = 2u;
    f.ctx_a.use_iad = 1u;
    f.ctx_a.class0 = 0x02u;
    f.ctx_a.subclass0 = 0x02u;
    f.ctx_a.protocol0 = 0x01u;
    f.ctx_a.class1 = 0x0Au;
    f.ctx_a.subclass1 = 0x00u;
    f.ctx_a.protocol1 = 0x00u;
    f.ctx_b.interface_count = 1u;
    f.ctx_b.class0 = 0x03u;
    f.ctx_b.subclass0 = 0x00u;
    f.ctx_b.protocol0 = 0x01u;
    f.ctx_b.iface_string = nyausb_rom_ram(unicode_str, (uint16_t)sizeof(unicode_str));
    f.fns[0] = &f.fn_a;
    f.fns[1] = &f.fn_b;
    f.cfg = make_config();
    CHECK_EQ(NYAUSB_OK, nyausb_init(&f.dev, &f.mock.backend, &f.cfg, f.fns, 2u));
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f.dev, true));

    CHECK_EQ(0u, nyausb_function_interface(&f.fn_a, 0u));
    CHECK_EQ(1u, nyausb_function_interface(&f.fn_a, 1u));
    CHECK_EQ(2u, nyausb_function_interface(&f.fn_b, 0u));
    CHECK_EQ(0xFFu, nyausb_function_interface(&f.fn_b, 1u));
    CHECK_EQ(5u, f.ctx_b.iface_string_index);
    CHECK_EQ(0x81u, nyausb_ep_address(f.ctx_a.ep_in));
    CHECK_EQ(0x01u, nyausb_ep_address(f.ctx_a.ep_out));
    CHECK_EQ(0x82u, nyausb_ep_address(f.ctx_b.ep_in));
    CHECK_EQ(0x02u, nyausb_ep_address(f.ctx_b.ep_out));

    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL, 0u,
                           &r));
    /* 9 + 8 IAD + (9+6+9+7+7) + (9+6+7+7) = 84 */
    CHECK_EQ(84u, r.length);
    CHECK_EQ(84u, r.data[2]);
    CHECK_EQ(3u, r.data[4]); /* bNumInterfaces */

    /* IAD at offset 9. */
    CHECK_EQ(8u, r.data[9]);
    CHECK_EQ(0x0Bu, r.data[10]);
    CHECK_EQ(0u, r.data[11]);
    CHECK_EQ(2u, r.data[12]);
    CHECK_EQ(0x02u, r.data[13]);
    CHECK_EQ(0x02u, r.data[14]);
    CHECK_EQ(0x01u, r.data[15]);
    CHECK_EQ(0u, r.data[16]);

    d = find_interface_desc(r.data, r.length, 0u, 0u);
    CHECK(d != NULL);
    if (d != NULL) {
        CHECK_EQ(0u, d[4]);
        CHECK_EQ(0x02u, d[5]);
        CHECK_EQ(0x02u, d[6]);
        CHECK_EQ(0x01u, d[7]);
    }
    d = find_interface_desc(r.data, r.length, 1u, 0u);
    CHECK(d != NULL);
    if (d != NULL) {
        CHECK_EQ(2u, d[4]);
        CHECK_EQ(0x0Au, d[5]);
    }
    d = find_interface_desc(r.data, r.length, 2u, 0u);
    CHECK(d != NULL);
    if (d != NULL) {
        CHECK_EQ(2u, d[4]);
        CHECK_EQ(0x03u, d[5]);
        CHECK_EQ(1u, d[7]);
        CHECK_EQ(5u, d[8]); /* interface string index */
    }
    CHECK_EQ(0x81u, r.data[41 + 2]);
    CHECK_EQ(0x01u, r.data[48 + 2]);
    CHECK_EQ(0x82u, r.data[70 + 2]);
    CHECK_EQ(0x02u, r.data[77 + 2]);

    /* Unicode string descriptor (index 5). */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0305u, 0x0409u, 255u,
                           NULL, 0u, &r));
    CHECK_EQ(12u, r.length);
    CHECK_MEM(unicode_expected, r.data, 12u);

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_ADDRESS, 3u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(1u, f.ctx_a.configured);
    CHECK_EQ(1u, f.ctx_b.configured);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x82u)->enabled);

    memcpy(f.ctx_a.ram_reply, "AAAA", 4u);
    f.ctx_a.ram_reply_len = 4u;
    memcpy(f.ctx_b.ram_reply, "BBBB", 4u);
    f.ctx_b.ram_reply_len = 4u;

    /* Interface routing: A owns 0,1; B owns 2. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN, 0x01u, 0u, 0u,
                           10u, NULL, 0u, &r));
    CHECK_MEM("AAAA", r.data, 4u);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN, 0x01u, 0u, 1u,
                           10u, NULL, 0u, &r));
    CHECK_MEM("AAAA", r.data, 4u);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN, 0x01u, 0u, 2u,
                           10u, NULL, 0u, &r));
    CHECK_MEM("BBBB", r.data, 4u);
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_IF_IN, 0x01u, 0u, 3u,
                           10u, NULL, 0u, &r));

    /* Endpoint recipient routing. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_EP_IN, 0x01u, 0u, 0x81u,
                           10u, NULL, 0u, &r));
    CHECK_MEM("AAAA", r.data, 4u);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_EP_IN, 0x01u, 0u, 0x82u,
                           10u, NULL, 0u, &r));
    CHECK_MEM("BBBB", r.data, 4u);
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_VENDOR_EP_IN, 0x01u, 0u, 0x83u,
                           10u, NULL, 0u, &r));

    /* Class-specific GET_DESCRIPTOR by interface. */
    f.ctx_a.class_desc = class_a;
    f.ctx_a.class_desc_len = (uint16_t)sizeof(class_a);
    f.ctx_b.class_desc = class_b;
    f.ctx_b.class_desc_len = (uint16_t)sizeof(class_b);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x2200u, 0u, 255u, NULL,
                           0u, &r));
    CHECK_EQ(7u, r.length);
    CHECK_MEM(class_a, r.data, 7u);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_IF_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x2200u, 2u, 255u, NULL,
                           0u, &r));
    CHECK_EQ(12u, r.length);
    CHECK_MEM(class_b, r.data, 12u);

    /* Deconfigure/reconfigure both functions. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 0u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(0u, f.ctx_a.configured);
    CHECK_EQ(0u, f.ctx_b.configured);
    CHECK_EQ(1u, f.ctx_a.deconfigured_calls);
    CHECK_EQ(1u, f.ctx_b.deconfigured_calls);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->enabled);

    /* Failure in the second function rolls the whole configuration back. */
    f.ctx_b.fail_configured = 1u;
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK(!nyausb_is_configured(&f.dev));
    CHECK_EQ(0u, f.ctx_a.configured);
    CHECK_EQ(0u, f.ctx_b.configured);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x82u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->busy);
    f.ctx_b.fail_configured = 0u;

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK(nyausb_is_configured(&f.dev));
    CHECK_EQ(1u, f.ctx_a.configured);
    CHECK_EQ(1u, f.ctx_b.configured);

    fixture2_deinit(&f);
}

static void test_reset_during_control(void)
{
    fixture_t f;
    vhost_result_t r;
    nyausb_event_t done;
    uint8_t raw_in[8] = {0xC1u, 0x01u, 0u, 0u, 0u, 0u, 10u, 0u};
    uint8_t raw_out[8] = {0x41u, 0x02u, 0u, 0u, 0u, 0u, 4u, 0u};

    fixture_init(&f);
    memcpy(f.ctx.ram_reply, "HELLO", 5u);
    f.ctx.ram_reply_len = 5u;
    enumerate_to_configured(&f);
    CHECK_EQ(1u, f.ctx.configured);
    CHECK_EQ(1u, f.mock.connected);

    /* Host has sent SETUP and the device posted the first data packet. */
    inject_setup(&f.dev, &f.mock, raw_in);
    CHECK_EQ(MOCK_EP0_TX_PACKET, f.mock.ep0_mode);
    CHECK_EQ(5u, f.mock.ep0_tx_len);

    /* Bus reset aborts the control transfer and deconfigures the device. */
    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(0u, nyausb_device_address(&f.dev));
    CHECK(!nyausb_is_configured(&f.dev));
    CHECK_EQ(0u, f.ctx.configured);
    CHECK_EQ(1u, f.ctx.deconfigured_calls);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->enabled);
    CHECK_EQ(MOCK_EP0_IDLE, f.mock.ep0_mode);

    /* Re-enumeration works after the reset. */
    enumerate_to_configured(&f);
    CHECK_EQ(1u, f.ctx.configured);

    /* Reset while EP0 is waiting for OUT data. */
    inject_setup(&f.dev, &f.mock, raw_out);
    CHECK_EQ(MOCK_EP0_RX_PACKET, f.mock.ep0_mode);
    vhost_reset(&f.dev, &f.mock);
    CHECK(!nyausb_is_configured(&f.dev));
    CHECK_EQ(0u, nyausb_device_address(&f.dev));
    CHECK_EQ(0u, f.ctx.configured);
    CHECK_EQ(2u, f.ctx.deconfigured_calls);

    /* A second setup packet also aborts a pending control transfer. */
    enumerate_to_configured(&f);
    inject_setup(&f.dev, &f.mock, raw_out);
    CHECK_EQ(MOCK_EP0_RX_PACKET, f.mock.ep0_mode);
    /* Overwrite pending EP0 state on the host side (new SETUP instead of data). */
    f.mock.ep0_mode = MOCK_EP0_IDLE;
    inject_setup(&f.dev, &f.mock, raw_in);
    CHECK_EQ(MOCK_EP0_TX_PACKET, f.mock.ep0_mode);
    CHECK_EQ(5u, f.mock.ep0_tx_len);
    /* Finish the second transfer: data IN -> status OUT. */
    f.mock.ep0_mode = MOCK_EP0_IDLE;
    memset(&done, 0, sizeof(done));
    done.type = NYAUSB_EVENT_EP0_TX_DONE;
    inject_event(&f.dev, &f.mock, &done);
    CHECK_EQ(MOCK_EP0_STATUS_OUT, f.mock.ep0_mode);
    inject_status_done(&f.dev, &f.mock);
    CHECK_EQ(MOCK_EP0_IDLE, f.mock.ep0_mode);

    /* The device still enumerates and serves requests normally. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0100u, 0u, 18u, NULL, 0u,
                           &r));
    CHECK_EQ(18u, r.length);
    CHECK_EQ(9u, nyausb_device_address(&f.dev));

    fixture_deinit(&f);
}

static void test_remote_wakeup_sof_suspend_resume(void)
{
    fixture_t f;
    vhost_result_t r;
    nyausb_event_t event;

    fixture_init(&f);
    enumerate_to_configured(&f);

    /* Device status: self-powered, remote wakeup initially disabled. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_STATUS, 0u, 0u, 2u, NULL, 0u, &r));
    CHECK_EQ(2u, r.length);
    CHECK_EQ(0x01u, r.data[0]);
    CHECK_EQ(0u, r.data[1]);

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_FEATURE,
                           NYAUSB_FEATURE_DEVICE_REMOTE_WAKEUP, 0u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_STATUS, 0u, 0u, 2u, NULL, 0u, &r));
    CHECK_EQ(0x03u, r.data[0]);

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_CLEAR_FEATURE,
                           NYAUSB_FEATURE_DEVICE_REMOTE_WAKEUP, 0u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_STATUS, 0u, 0u, 2u, NULL, 0u, &r));
    CHECK_EQ(0x01u, r.data[0]);

    /* Unsupported device feature / malformed status request. */
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_FEATURE, NYAUSB_FEATURE_TEST_MODE, 0u,
                           0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_STATUS, 1u, 0u, 2u, NULL, 0u, &r));

    /* SOF events reach functions even when configured. */
    CHECK(vhost_sof(&f.dev, &f.mock, 0x1234u));
    CHECK_EQ(1u, f.ctx.sof_count);
    CHECK_EQ(0x1234u, f.ctx.last_sof_frame);
    CHECK(vhost_sof(&f.dev, &f.mock, 0x1235u));
    CHECK_EQ(2u, f.ctx.sof_count);
    CHECK_EQ(0x1235u, f.ctx.last_sof_frame);

    /* Suspend/resume preserve configuration state. */
    memset(&event, 0, sizeof(event));
    event.type = NYAUSB_EVENT_SUSPEND;
    inject_event(&f.dev, &f.mock, &event);
    CHECK_EQ(1u, f.ctx.suspend_count);
    CHECK(nyausb_is_configured(&f.dev));
    event.type = NYAUSB_EVENT_RESUME;
    inject_event(&f.dev, &f.mock, &event);
    CHECK_EQ(1u, f.ctx.resume_count);
    CHECK(nyausb_is_configured(&f.dev));

    fixture_deinit(&f);
}

/* ------------------------------------------------------------------------- */
/* Runner                                                                    */
/* ------------------------------------------------------------------------- */

typedef struct test_case {
    const char *name;
    void (*fn)(void);
} test_case_t;

static const test_case_t g_tests[] = {
    {"init_validation", test_init_validation},
    {"device_descriptor_and_reset", test_device_descriptor_and_reset},
    {"set_address_timing", test_set_address_timing},
    {"configuration_and_config_descriptor",
     test_configuration_and_config_descriptor},
    {"string_descriptors", test_string_descriptors},
    {"control_in_zlp_and_class_descriptor",
     test_control_in_zlp_and_class_descriptor},
    {"control_out_data_stage", test_control_out_data_stage},
    {"endpoints_transfers_stall_status",
     test_endpoints_transfers_stall_status},
    {"alt_setting_switch", test_alt_setting_switch},
    {"composite_functions_and_routing",
     test_composite_functions_and_routing},
    {"reset_during_control", test_reset_during_control},
    {"remote_wakeup_sof_suspend_resume",
     test_remote_wakeup_sof_suspend_resume}
};

int main(void)
{
    size_t i;

    for (i = 0u; i < (sizeof(g_tests) / sizeof(g_tests[0])); i++) {
        int before = g_failures;
        g_current_test = g_tests[i].name;
        g_tests[i].fn();
        printf("%s %s\n", (g_failures == before) ? "PASS" : "FAIL",
               g_tests[i].name);
    }
    printf("\n%d failure(s)\n", g_failures);
    return (g_failures == 0) ? 0 : 1;
}
