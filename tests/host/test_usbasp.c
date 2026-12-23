/* nyausb host tests: USBasp / TPI function (vendor control protocol). */
#include <string.h>

#include "nyausb/nyausb.h"
#include "mock_backend.h"
#include "vhost.h"
#include "test_harness.h"

#define RT_VENDOR_OUT 0x40u
#define RT_VENDOR_IN 0xC0u
#define RT_VENDOR_IF_IN 0xC1u
#define RT_STD_DEV_IN 0x80u
#define RT_STD_DEV_OUT 0x00u

/* USBasp function IDs. */
#define UF_CONNECT 1u
#define UF_DISCONNECT 2u
#define UF_TRANSMIT 3u
#define UF_READFLASH 4u
#define UF_ENABLEPROG 5u
#define UF_WRITEFLASH 6u
#define UF_READEEPROM 7u
#define UF_WRITEEEPROM 8u
#define UF_SETLONGADDRESS 9u
#define UF_SETISPSCK 10u
#define UF_TPI_CONNECT 11u
#define UF_TPI_DISCONNECT 12u
#define UF_TPI_RAWREAD 13u
#define UF_TPI_RAWWRITE 14u
#define UF_TPI_READBLOCK 15u
#define UF_TPI_WRITEBLOCK 16u
#define UF_GETCAPABILITIES 127u

#define FLASH_SIM 4096u
#define EEPROM_SIM 512u

typedef struct isp_sim {
    uint8_t flash[FLASH_SIM];
    uint8_t eeprom[EEPROM_SIM];
    uint8_t seq[4];
    uint8_t seq_len;
    uint8_t ext;
    uint8_t max_ok_sck;
    uint8_t sck_option;
    uint8_t enabled;
    uint8_t reset;
    uint32_t enable_calls;
    uint32_t reset_assert_calls;
    uint32_t reset_release_calls;
    uint32_t sck_calls;
    uint32_t delay_calls;
    uint32_t delay_total_ms;
    uint32_t commit_count;
    uint32_t enter_attempts;
    uint8_t log[8192];
    uint32_t log_len;
} isp_sim_t;

typedef struct tpi_sim {
    uint8_t mem[512];
    uint16_t pr;
    uint8_t nvmcmd;
    uint8_t reg[16];
    uint32_t busy_polls;
    uint32_t busy_per_write;
    uint8_t expect;
    uint8_t expect_reg;
    uint8_t rx_val;
    uint32_t send_count;
    uint32_t recv_count;
    uint32_t connect_calls;
    uint32_t disconnect_calls;
    uint16_t connect_delay;
    uint8_t log[8192];
    uint32_t log_len;
} tpi_sim_t;

typedef struct usbasp_fixture {
    mock_backend_t mock;
    nyausb_device_t dev;
    nyausb_usbasp_t usbasp;
    nyausb_function_t *fns[1];
    nyausb_device_config_t cfg;
    isp_sim_t isp;
    tpi_sim_t tpi;
} usbasp_fixture_t;

enum {
    TPI_EXPECT_NONE = 0,
    TPI_EXPECT_PR_LO,
    TPI_EXPECT_PR_HI,
    TPI_EXPECT_REG,
    TPI_EXPECT_MEM
};

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static void isp_log(isp_sim_t *s, uint8_t b)
{
    if (s->log_len < (uint32_t)sizeof(s->log)) {
        s->log[s->log_len++] = b;
    }
}

static bool log_contains(const uint8_t *log, uint32_t log_len,
                         const uint8_t *pat, uint32_t pat_len)
{
    uint32_t i;
    if (pat_len == 0u || pat_len > log_len) {
        return false;
    }
    for (i = 0u; i + pat_len <= log_len; i++) {
        if (memcmp(log + i, pat, (size_t)pat_len) == 0) {
            return true;
        }
    }
    return false;
}

static void tpi_log(tpi_sim_t *s, uint8_t b)
{
    if (s->log_len < (uint32_t)sizeof(s->log)) {
        s->log[s->log_len++] = b;
    }
}

/* ------------------------------------------------------------------------- */
/* ISP target simulator                                                      */
/* ------------------------------------------------------------------------- */

static uint8_t sim_isp_handle(isp_sim_t *s, const uint8_t *q)
{
    uint16_t word;
    uint32_t idx;
    uint16_t addr;

    if (q[0] == 0x20u || q[0] == 0x28u) {
        word = (uint16_t)(((uint16_t)q[1] << 8) | q[2]);
        idx = ((uint32_t)word << 1) | ((q[0] & 0x08u) ? 1u : 0u);
        if (s->ext == 0u && idx < FLASH_SIM) {
            return s->flash[idx];
        }
        return 0xFFu;
    }
    if (q[0] == 0x40u || q[0] == 0x48u) {
        word = (uint16_t)(((uint16_t)q[1] << 8) | q[2]);
        idx = ((uint32_t)word << 1) | ((q[0] & 0x08u) ? 1u : 0u);
        if (s->ext == 0u && idx < FLASH_SIM) {
            s->flash[idx] = q[3];
        }
        return 0x00u;
    }
    if (q[0] == 0x4Cu) {
        s->commit_count++;
        return 0x00u;
    }
    if (q[0] == 0x4Du) {
        s->ext = q[2];
        return 0x00u;
    }
    if (q[0] == 0xA0u) {
        addr = (uint16_t)(((uint16_t)q[1] << 8) | q[2]);
        return (addr < EEPROM_SIM) ? s->eeprom[addr] : 0xFFu;
    }
    if (q[0] == 0xC0u) {
        addr = (uint16_t)(((uint16_t)q[1] << 8) | q[2]);
        if (addr < EEPROM_SIM) {
            s->eeprom[addr] = q[3];
        }
        return 0x00u;
    }
    return 0x00u;
}

static uint8_t sim_isp_transfer(void *user, uint8_t out)
{
    isp_sim_t *s = &((usbasp_fixture_t *)user)->isp;
    uint8_t q[4];
    uint8_t resp = 0x00u;

    isp_log(s, out);
    s->seq[s->seq_len++] = out;
    if (s->seq_len == 3u && s->seq[0] == 0xACu && s->seq[1] == 0x53u) {
        s->enter_attempts++;
        if (s->sck_option <= s->max_ok_sck) {
            resp = 0x53u;
        }
    }
    if (s->seq_len == 4u) {
        memcpy(q, s->seq, sizeof(q));
        s->seq_len = 0u;
        resp = sim_isp_handle(s, q);
    }
    return resp;
}

static void sim_isp_enable(void *user, bool enabled)
{
    isp_sim_t *s = &((usbasp_fixture_t *)user)->isp;
    s->enable_calls++;
    s->enabled = enabled ? 1u : 0u;
}

static void sim_isp_reset(void *user, bool asserted)
{
    isp_sim_t *s = &((usbasp_fixture_t *)user)->isp;
    if (asserted) {
        s->reset_assert_calls++;
    } else {
        s->reset_release_calls++;
    }
    s->reset = asserted ? 1u : 0u;
}

static void sim_isp_sck(void *user, uint8_t option)
{
    isp_sim_t *s = &((usbasp_fixture_t *)user)->isp;
    s->sck_calls++;
    s->sck_option = option;
}

static void sim_delay(void *user, uint16_t ms)
{
    isp_sim_t *s = &((usbasp_fixture_t *)user)->isp;
    s->delay_calls++;
    s->delay_total_ms += (uint32_t)ms;
}

/* ------------------------------------------------------------------------- */
/* TPI target simulator (byte/command level)                                 */
/* ------------------------------------------------------------------------- */

static void sim_tpi_connect(void *user, uint16_t delay)
{
    tpi_sim_t *s = &((usbasp_fixture_t *)user)->tpi;
    s->connect_calls++;
    s->connect_delay = delay;
}

static void sim_tpi_disconnect(void *user)
{
    tpi_sim_t *s = &((usbasp_fixture_t *)user)->tpi;
    s->disconnect_calls++;
}

static uint8_t sim_tpi_reg_read(tpi_sim_t *s, uint8_t reg)
{
    if (reg == 0x32u) { /* NVMCSR */
        if (s->busy_polls > 0u) {
            s->busy_polls--;
            return 0x80u;
        }
        return 0x00u;
    }
    return s->reg[reg & 0x0Fu];
}

static void sim_tpi_send(void *user, uint8_t byte)
{
    tpi_sim_t *s = &((usbasp_fixture_t *)user)->tpi;
    uint8_t reg;

    s->send_count++;
    tpi_log(s, byte);

    if (s->expect == TPI_EXPECT_PR_LO) {
        s->pr = (uint16_t)((s->pr & 0xFF00u) | byte);
        s->expect = TPI_EXPECT_NONE;
        return;
    }
    if (s->expect == TPI_EXPECT_PR_HI) {
        s->pr = (uint16_t)((s->pr & 0x00FFu) | ((uint16_t)byte << 8));
        s->expect = TPI_EXPECT_NONE;
        return;
    }
    if (s->expect == TPI_EXPECT_REG) {
        if (s->expect_reg == 0x33u) {
            s->nvmcmd = byte;
        } else {
            s->reg[s->expect_reg & 0x0Fu] = byte;
        }
        s->expect = TPI_EXPECT_NONE;
        return;
    }
    if (s->expect == TPI_EXPECT_MEM) {
        if (s->pr < (uint16_t)sizeof(s->mem)) {
            s->mem[s->pr] = byte;
        }
        s->pr++;
        s->expect = TPI_EXPECT_NONE;
        s->busy_polls = s->busy_per_write;
        return;
    }

    if (byte == 0x68u) { /* SSTPR(0) */
        s->expect = TPI_EXPECT_PR_LO;
        return;
    }
    if (byte == 0x69u) { /* SSTPR(1) */
        s->expect = TPI_EXPECT_PR_HI;
        return;
    }
    if (byte == 0x24u) { /* SLD_INC */
        s->rx_val = (s->pr < (uint16_t)sizeof(s->mem)) ? s->mem[s->pr] : 0xFFu;
        s->pr++;
        return;
    }
    if (byte == 0x20u) { /* SLD */
        s->rx_val = (s->pr < (uint16_t)sizeof(s->mem)) ? s->mem[s->pr] : 0xFFu;
        return;
    }
    if (byte == 0x64u || byte == 0x60u) { /* SST_INC / SST */
        s->expect = TPI_EXPECT_MEM;
        return;
    }
    if ((byte & 0x90u) == 0x90u) { /* SOUT(reg) */
        reg = (uint8_t)(((byte & 0x60u) >> 1) | (byte & 0x0Fu));
        s->expect = TPI_EXPECT_REG;
        s->expect_reg = reg;
        return;
    }
    if ((byte & 0x90u) == 0x10u) { /* SIN(reg) */
        reg = (uint8_t)(((byte & 0x60u) >> 1) | (byte & 0x0Fu));
        s->rx_val = sim_tpi_reg_read(s, reg);
        return;
    }
    if ((byte & 0xF0u) == 0x80u) { /* SLDCS(reg) */
        reg = (uint8_t)(byte & 0x0Fu);
        s->rx_val = sim_tpi_reg_read(s, reg);
        return;
    }
    if ((byte & 0xF0u) == 0xC0u) { /* SSTCS(reg) */
        reg = (uint8_t)(byte & 0x0Fu);
        s->expect = TPI_EXPECT_REG;
        s->expect_reg = reg;
        return;
    }
    if (byte == 0xE0u) { /* SKEY: next bytes are key data */
        return;
    }
}

static uint8_t sim_tpi_recv(void *user)
{
    tpi_sim_t *s = &((usbasp_fixture_t *)user)->tpi;
    s->recv_count++;
    return s->rx_val;
}

static void fixture_init(usbasp_fixture_t *f)
{
    nyausb_usbasp_config_t cfg;
    nyausb_usbasp_callbacks_t cb;

    memset(f, 0, sizeof(*f));
    mock_backend_init(&f->mock);
    memset(f->isp.flash, 0xFF, sizeof(f->isp.flash));
    memset(f->isp.eeprom, 0xFF, sizeof(f->isp.eeprom));
    f->isp.max_ok_sck = 13u;
    memset(&cb, 0, sizeof(cb));
    cb.isp_enable = sim_isp_enable;
    cb.isp_set_reset = sim_isp_reset;
    cb.isp_set_sck = sim_isp_sck;
    cb.isp_transfer = sim_isp_transfer;
    cb.tpi_connect = sim_tpi_connect;
    cb.tpi_disconnect = sim_tpi_disconnect;
    cb.tpi_send = sim_tpi_send;
    cb.tpi_recv = sim_tpi_recv;
    cb.delay_ms = sim_delay;
    nyausb_usbasp_config_defaults(&cfg);
    cfg.interface_string = rom_str("USBasp");
    nyausb_usbasp_init(&f->usbasp, f, &cfg, &cb);
    f->fns[0] = &f->usbasp.function;
    memset(&f->cfg, 0, sizeof(f->cfg));
    f->cfg.vid = 0x16C0u;
    f->cfg.pid = 0x05DCu;
    f->cfg.bcd_device = 0x0108u;
    f->cfg.device_class = 0xFFu;
    f->cfg.manufacturer = rom_str("www.fischl.de");
    f->cfg.product = rom_str("USBasp");
    f->cfg.serial = rom_str("TEST1234");
    f->cfg.max_power = 100u;
    CHECK_EQ(NYAUSB_OK,
             nyausb_init(&f->dev, &f->mock.backend, &f->cfg, f->fns, 1u));
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f->dev, true));
}

static void enumerate(usbasp_fixture_t *f)
{
    vhost_result_t r;

    vhost_reset(&f->dev, &f->mock);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR, 0x0100u, 0u, 18u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
        NYAUSB_REQ_SET_ADDRESS, 11u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
        NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u, &r));
    CHECK(nyausb_usbasp_is_configured(&f->usbasp));
}

/* Send a USBasp IN request (bmRequestType 0xC0). */
static nyausb_status_t usb_in(usbasp_fixture_t *f, uint8_t cmd,
                              uint16_t wval, uint16_t widx, uint16_t wlen,
                              vhost_result_t *r)
{
    return vhost_control(&f->dev, &f->mock, RT_VENDOR_IN, cmd, wval, widx,
                         wlen, NULL, 0u, r);
}

/* Send a USBasp OUT request with a data stage (bmRequestType 0x40). */
static nyausb_status_t usb_out(usbasp_fixture_t *f, uint8_t cmd,
                               uint16_t wval, uint16_t widx, uint16_t wlen,
                               const void *data, uint16_t dlen,
                               vhost_result_t *r)
{
    return vhost_control(&f->dev, &f->mock, RT_VENDOR_OUT, cmd, wval, widx,
                         wlen, data, dlen, r);
}

static void test_descriptors_and_wcid(void)
{
    usbasp_fixture_t f;
    vhost_result_t r;
    uint16_t total;

    fixture_init(&f);
    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR, 0x0100u, 0u, 18u, NULL, 0u, &r));
    CHECK_EQ(18u, r.length);
    CHECK_EQ(0xC0u, r.data[8]); /* 0x16C0 little endian */
    CHECK_EQ(0x16u, r.data[9]);
    CHECK_EQ(0xDCu, r.data[10]); /* 0x05DC */
    CHECK_EQ(0x05u, r.data[11]);
    CHECK_EQ(0xFFu, r.data[4]);

    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL, 0u, &r));
    CHECK_EQ(18u, r.length);
    total = (uint16_t)(r.data[2] | ((uint16_t)r.data[3] << 8));
    CHECK_EQ(18u, total);
    CHECK_EQ(1u, r.data[4]);  /* bNumInterfaces */
    CHECK_EQ(0x09u, r.data[9]);
    CHECK_EQ(0x04u, r.data[10]);
    CHECK_EQ(0u, r.data[13]); /* bNumEndpoints */
    CHECK_EQ(0xFFu, r.data[14]);

    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
        NYAUSB_REQ_SET_ADDRESS, 5u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
        NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u, &r));
    CHECK(nyausb_usbasp_is_configured(&f.usbasp));

    /* OS string descriptor (0xEE) and WinUSB compat ID (vendor code 0x5D). */
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR, 0x03EEu, 0u, 18u, NULL, 0u, &r));
    CHECK_EQ(18u, r.length);
    CHECK_EQ(0x12u, r.data[0]);
    CHECK_EQ(0x03u, r.data[1]);
    {
        static const uint8_t msft[] = {
            'M', 0u, 'S', 0u, 'F', 0u, 'T', 0u, '1', 0u, '0', 0u, '0', 0u
        };
        CHECK_MEM(msft, &r.data[2], 14u);
    }
    CHECK_EQ(0x5Du, r.data[16]);
    CHECK_EQ(NYAUSB_OK, usb_in(&f, 0x5Du, 0u, 4u, 0x28u, &r));
    CHECK_EQ(40u, r.length);
    CHECK_MEM("WINUSB", &r.data[18], 6u);
    CHECK_EQ(1u, r.data[8]);
    CHECK_EQ(0x28u, r.data[0]);
    CHECK_EQ(NYAUSB_ERR_STALL, usb_in(&f, 0x5Du, 0u, 5u, 0x28u, &r));
}

static void test_isp_basic(void)
{
    usbasp_fixture_t f;
    vhost_result_t r;

    fixture_init(&f);
    enumerate(&f);

    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_GETCAPABILITIES, 0u, 0u, 4u, &r));
    CHECK_EQ(4u, r.length);
    CHECK_EQ(0x01u, r.data[0]);
    CHECK_EQ(0x00u, r.data[1]);
    CHECK_EQ(0x00u, r.data[2]);
    CHECK_EQ(0x00u, r.data[3]);

    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_SETISPSCK, 0u, 0u, 4u, &r));
    CHECK_EQ(1u, r.length);
    CHECK_EQ(0u, r.data[0]);

    /* CONNECT: AUTO (0) resolves to 12 (1.5 MHz). */
    f.isp.max_ok_sck = 12u; /* ACK works at the initial 1.5 MHz */
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_CONNECT, 0u, 0u, 4u, &r));
    CHECK_EQ(0u, r.length);
    CHECK_EQ(1u, r.packet_count);
    CHECK_EQ(0u, r.packet_lengths[0]);
    CHECK_EQ(1u, f.isp.enabled);
    CHECK_EQ(1u, f.isp.enable_calls);
    CHECK_EQ(1u, f.isp.reset_assert_calls);
    CHECK_EQ(1u, f.isp.reset_release_calls);
    CHECK_EQ(1u, f.isp.sck_calls);
    CHECK_EQ(12u, f.isp.sck_option);

    /* TRANSMIT 4 raw ISP bytes: AC 53 00 00 -> ACK 0x53 on 3rd response. */
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_TRANSMIT, 0x53ACu, 0x0000u, 4u, &r));
    CHECK_EQ(4u, r.length);
    CHECK_EQ(0x00u, r.data[0]);
    CHECK_EQ(0x00u, r.data[1]);
    CHECK_EQ(0x53u, r.data[2]);
    CHECK_EQ(0x00u, r.data[3]);

    /* ENABLEPROG with AUTO: target only answers at <= 9, so SCK is lowered
     * 12 -> 11 -> 10 -> 9 before the ACK succeeds. */
    f.isp.max_ok_sck = 9u;
    f.isp.enter_attempts = 0u;
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_ENABLEPROG, 0u, 0u, 4u, &r));
    CHECK_EQ(1u, r.length);
    CHECK_EQ(0u, r.data[0]);
    CHECK_EQ(9u, f.isp.sck_option);
    CHECK_EQ(4u, f.isp.sck_calls); /* CONNECT + 3 speed drops */
    CHECK_EQ(10u, f.isp.enter_attempts); /* 3 * 3 fails + 1 success */

    /* Explicit fast SCK is accepted but the target NAKs the ACK. */
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_SETISPSCK, 12u, 0u, 4u, &r));
    CHECK_EQ(1u, r.length);
    CHECK_EQ(0u, r.data[0]);
    CHECK_EQ(12u, f.isp.sck_option);
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_TRANSMIT, 0x53ACu, 0x0000u, 4u, &r));
    CHECK_EQ(0x00u, r.data[2]);

    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_DISCONNECT, 0u, 0u, 4u, &r));
    CHECK_EQ(0u, r.length);
    CHECK_EQ(0u, f.isp.enabled);
    CHECK_EQ(0u, f.usbasp.sck_option);

    /* Deconfigure while connected releases the ISP pins. */
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_SETISPSCK, 9u, 0u, 4u, &r));
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_CONNECT, 0u, 0u, 4u, &r));
    CHECK_EQ(1u, f.isp.enabled);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
        NYAUSB_REQ_SET_CONFIGURATION, 0u, 0u, 0u, NULL, 0u, &r));
    CHECK(!nyausb_usbasp_is_configured(&f.usbasp));
    CHECK_EQ(0u, f.isp.enabled);
}

static void test_isp_memory(void)
{
    usbasp_fixture_t f;
    vhost_result_t r;
    uint8_t img[256];
    uint8_t tail[100];
    uint8_t ee[3] = { 0xDEu, 0xADu, 0xBEu };
    uint16_t i;
    uint8_t ext_cmd[4] = { 0x4Du, 0x00u, 0x01u, 0x00u };

    fixture_init(&f);
    enumerate(&f);
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_SETISPSCK, 8u, 0u, 4u, &r));
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_CONNECT, 0u, 0u, 4u, &r));

    /* Legacy 16-bit address read + initial extended address command. */
    for (i = 0u; i < 16u; i++) {
        f.isp.flash[0x10u + i] = (uint8_t)(0x40u + i);
    }
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_READFLASH, 0x0010u, 0u, 16u, &r));
    CHECK_EQ(16u, r.length);
    CHECK_MEM(&f.isp.flash[0x10], r.data, 16u);
    {
        static const uint8_t ext0[4] = { 0x4Du, 0x00u, 0x00u, 0x00u };
        CHECK(log_contains(f.isp.log, f.isp.log_len, ext0, 4u));
    }

    for (i = 0u; i < 4u; i++) {
        f.isp.eeprom[5u + i] = (uint8_t)(0xA0u + i);
    }
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_READEEPROM, 5u, 0u, 4u, &r));
    CHECK_EQ(4u, r.length);
    CHECK_MEM(&f.isp.eeprom[5], r.data, 4u);

    /* SETLONGADDRESS (IN, no data) + 200-byte multi-packet read. */
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_SETLONGADDRESS, 0x0100u, 0u, 4u, &r));
    CHECK_EQ(0u, r.length);
    for (i = 0u; i < 200u; i++) {
        f.isp.flash[0x100u + i] = (uint8_t)(i ^ 0x5Au);
    }
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_READFLASH, 0xFFFFu, 0u, 200u, &r));
    CHECK_EQ(200u, r.length);
    CHECK_MEM(&f.isp.flash[0x100], r.data, 200u);
    CHECK(r.packet_count >= 4u);
    CHECK_EQ(64u, r.packet_lengths[0]);

    /* The stored address advanced by 200; the next read continues at 0x1C8. */
    f.isp.flash[0x1C8] = 0x77u;
    f.isp.flash[0x1C9] = 0x88u;
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_READFLASH, 0u, 0u, 2u, &r));
    CHECK_EQ(2u, r.length);
    CHECK_EQ(0x77u, r.data[0]);
    CHECK_EQ(0x88u, r.data[1]);

    /* Paged flash write: 256 bytes in blocks of 200 + 56, page size 128. */
    for (i = 0u; i < 256u; i++) {
        img[i] = (uint8_t)(i * 3u + 1u);
    }
    memset(f.isp.flash, 0, sizeof(f.isp.flash));
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_SETLONGADDRESS, 0u, 0u, 4u, &r));
    /* wIndex: low byte = page_size low, high byte = flags|(page_size>>4) */
    CHECK_EQ(NYAUSB_OK, usb_out(&f, UF_WRITEFLASH, 0u, 0x0180u, 200u,
                                img, 200u, &r));
    CHECK_EQ(1u, f.isp.commit_count);
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_SETLONGADDRESS, 200u, 0u, 4u, &r));
    CHECK_EQ(NYAUSB_OK, usb_out(&f, UF_WRITEFLASH, 200u, 0x0080u, 56u,
                                img + 200, 56u, &r));
    CHECK_EQ(2u, f.isp.commit_count);
    CHECK_MEM(img, f.isp.flash, 256u);

    /* LAST flag flushes a partially filled page. */
    for (i = 0u; i < 100u; i++) {
        tail[i] = (uint8_t)(0xC0u + i);
    }
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_SETLONGADDRESS, 0x0400u, 0u, 4u, &r));
    CHECK_EQ(NYAUSB_OK, usb_out(&f, UF_WRITEFLASH, 0x0400u, 0x0380u, 100u,
                                tail, 100u, &r));
    CHECK_EQ(3u, f.isp.commit_count);
    CHECK_MEM(tail, &f.isp.flash[0x400], 100u);

    /* Non-paged write commits after each complete word. */
    {
        static const uint8_t w2[2] = { 0xAAu, 0x55u };
        f.isp.flash[0x500] = 0xFFu;
        f.isp.flash[0x501] = 0xFFu;
        CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_SETLONGADDRESS, 0x0500u, 0u, 4u, &r));
        CHECK_EQ(NYAUSB_OK, usb_out(&f, UF_WRITEFLASH, 0x0500u, 0x0000u, 2u,
                                    w2, 2u, &r));
        CHECK_EQ(4u, f.isp.commit_count);
        CHECK_EQ(0xAAu, f.isp.flash[0x500]);
        CHECK_EQ(0x55u, f.isp.flash[0x501]);
    }

    /* EEPROM write (10 ms per byte) and readback. */
    {
        uint32_t delays_before = f.isp.delay_total_ms;
        CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_SETLONGADDRESS, 0x0010u, 0u, 4u, &r));
        CHECK_EQ(NYAUSB_OK, usb_out(&f, UF_WRITEEEPROM, 0x0010u, 0u, 3u,
                                    ee, 3u, &r));
        CHECK_EQ(delays_before + 30u, f.isp.delay_total_ms);
        CHECK_MEM(ee, &f.isp.eeprom[0x10], 3u);
        CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_SETLONGADDRESS, 0x0010u, 0u, 4u, &r));
        CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_READEEPROM, 0xFFFFu, 0u, 3u, &r));
        CHECK_EQ(3u, r.length);
        CHECK_MEM(ee, r.data, 3u);
    }

    /* Crossing into the extended address region emits LOAD EXTENDED ADDRESS. */
    f.isp.log_len = 0u;
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_SETLONGADDRESS, 0x0000u, 0x0002u, 4u,
                               &r));
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_READFLASH, 0u, 0u, 2u, &r));
    CHECK(log_contains(f.isp.log, f.isp.log_len, ext_cmd, 4u));
}

static void test_tpi(void)
{
    usbasp_fixture_t f;
    vhost_result_t r;
    uint8_t pattern[16];
    uint8_t wdata[8] = { 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u };
    uint8_t i;
    uint32_t recv_before;

    fixture_init(&f);
    enumerate(&f);

    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_TPI_CONNECT, 7u, 0u, 4u, &r));
    CHECK_EQ(0u, r.length);
    CHECK_EQ(1u, f.tpi.connect_calls);
    CHECK_EQ(7u, f.tpi.connect_delay);

    /* Raw writes set PR=0x0010, then SLD_INC and RAWREAD return mem[0x10]. */
    f.tpi.mem[0x10] = 0xABu;
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_TPI_RAWWRITE, 0x68u, 0u, 4u, &r));
    CHECK_EQ(0u, r.length);
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_TPI_RAWWRITE, 0x10u, 0u, 4u, &r));
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_TPI_RAWWRITE, 0x69u, 0u, 4u, &r));
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_TPI_RAWWRITE, 0x00u, 0u, 4u, &r));
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_TPI_RAWWRITE, 0x24u, 0u, 4u, &r));
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_TPI_RAWREAD, 0u, 0u, 4u, &r));
    CHECK_EQ(1u, r.length);
    CHECK_EQ(0xABu, r.data[0]);

    /* READBLOCK: PR update then SLD_INC per byte. */
    for (i = 0u; i < 16u; i++) {
        pattern[i] = (uint8_t)(0x30u + i);
        f.tpi.mem[0x20u + i] = pattern[i];
    }
    f.tpi.log_len = 0u;
    recv_before = f.tpi.recv_count;
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_TPI_READBLOCK, 0x0020u, 0u, 16u, &r));
    CHECK_EQ(16u, r.length);
    CHECK_MEM(pattern, r.data, 16u);
    CHECK_EQ(recv_before + 16u, f.tpi.recv_count);
    CHECK_EQ(0x68u, f.tpi.log[0]);
    CHECK_EQ(0x20u, f.tpi.log[1]);
    CHECK_EQ(0x69u, f.tpi.log[2]);
    CHECK_EQ(0x00u, f.tpi.log[3]);
    CHECK_EQ(0x24u, f.tpi.log[4]);

    /* WRITEBLOCK: PR update, per byte WORD_WRITE/SST_INC + NVMCSR polling. */
    f.tpi.busy_per_write = 2u;
    f.tpi.busy_polls = 0u;
    f.tpi.log_len = 0u;
    recv_before = f.tpi.recv_count;
    CHECK_EQ(NYAUSB_OK, usb_out(&f, UF_TPI_WRITEBLOCK, 0x0040u, 0u, 8u,
                                wdata, 8u, &r));
    CHECK_EQ(0u, r.length);
    CHECK_MEM(wdata, &f.tpi.mem[0x40], 8u);
    CHECK_EQ(0x1Du, f.tpi.nvmcmd);
    CHECK_EQ(0xF3u, f.tpi.log[4]); /* SOUT(NVMCMD) */
    CHECK_EQ(0x1Du, f.tpi.log[5]);
    CHECK_EQ(0x64u, f.tpi.log[6]); /* SST_INC */
    CHECK_EQ(1u, f.tpi.log[7]);
    CHECK_EQ(recv_before + 24u, f.tpi.recv_count); /* 3 polls * 8 bytes */
    f.tpi.busy_per_write = 0u;

    /* DISCONNECT sends SSTCS(TPISR)=0 then calls board disconnect. */
    f.tpi.log_len = 0u;
    CHECK_EQ(NYAUSB_OK, usb_in(&f, UF_TPI_DISCONNECT, 0u, 0u, 4u, &r));
    CHECK_EQ(0u, r.length);
    CHECK_EQ(1u, f.tpi.disconnect_calls);
    CHECK_EQ(2u, f.tpi.log_len);
    CHECK_EQ(0xC0u, f.tpi.log[0]);
    CHECK_EQ(0x00u, f.tpi.log[1]);
}

static void test_errors_and_routing(void)
{
    usbasp_fixture_t f;
    vhost_result_t r;

    fixture_init(&f);
    enumerate(&f);

    /* Oversized transfers are stalled. */
    CHECK_EQ(NYAUSB_ERR_STALL, usb_in(&f, UF_READFLASH, 0u, 0u, 300u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, usb_in(&f, UF_READEEPROM, 0u, 0u, 300u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, usb_in(&f, UF_TPI_READBLOCK, 0u, 0u, 300u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL, usb_out(&f, UF_WRITEFLASH, 0u, 0u, 300u,
                                       f.isp.log, 0u, &r));

    /* Zero-length write is accepted without a data stage. */
    CHECK_EQ(NYAUSB_OK, usb_out(&f, UF_WRITEFLASH, 0u, 0u, 0u, NULL, 0u, &r));

    /* Unknown request: reference firmware returns a zero-length stage. */
    CHECK_EQ(NYAUSB_OK, usb_in(&f, 0x55u, 0u, 0u, 4u, &r));
    CHECK_EQ(0u, r.length);
    CHECK_EQ(1u, r.packet_count);
    CHECK_EQ(0u, r.packet_lengths[0]);
    CHECK_EQ(NYAUSB_OK, usb_out(&f, 0x56u, 0u, 0u, 0u, NULL, 0u, &r));

    /* Interface-recipient vendor requests are not handled by USBasp. */
    CHECK_EQ(NYAUSB_ERR_STALL, vhost_control(&f.dev, &f.mock,
        RT_VENDOR_IF_IN, UF_GETCAPABILITIES, 0u, 0u, 4u, NULL, 0u, &r));
}

int main(void)
{
    RUN_TEST(test_descriptors_and_wcid);
    RUN_TEST(test_isp_basic);
    RUN_TEST(test_isp_memory);
    RUN_TEST(test_tpi);
    RUN_TEST(test_errors_and_routing);
    printf("\n%d failure(s)\n", g_failures);
    return (g_failures == 0) ? 0 : 1;
}
