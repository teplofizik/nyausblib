/* nyausb host tests: AVRISP mkII (V2 protocol) function. */
#include <string.h>

#include "nyausb/nyausb.h"
#include "mock_backend.h"
#include "vhost.h"
#include "test_harness.h"

#define RT_STD_DEV_IN ((uint8_t)0x80u)
#define RT_STD_DEV_OUT ((uint8_t)0x00u)
#define EP_OUT 0x01u
#define EP_IN 0x81u
#define PKT 64u

typedef struct isp_sim {
    uint8_t seq[4];
    uint8_t seq_len;
    uint8_t ext;
    uint8_t flash[2048];
    uint8_t eeprom[512];
    uint32_t busy_polls;
    uint8_t erased;
    uint32_t commit_count;
    uint32_t xfer_count;
    uint8_t log[2048];
    uint32_t reset_assert_calls;
    uint32_t reset_release_calls;
    uint8_t reset_last_polarity;
    uint32_t enable_calls;
    uint8_t enabled;
    uint32_t sck_calls;
    uint8_t sck_value;
    uint32_t delay_calls;
    uint32_t delay_total_ms;
} isp_sim_t;

enum {
    PDI_S_CMD = 0,
    PDI_S_STCS,
    PDI_S_KEY,
    PDI_S_ADDR,
    PDI_S_STS_DATA,
    PDI_S_REPEAT
};

typedef struct pdi_sim {
    uint8_t mem[0x800];
    uint8_t regs[16];
    uint8_t nvmregs[0x40];
    uint8_t crc[3];
    uint8_t nvmcmd;
    uint16_t repeat;
    uint8_t state;
    uint8_t arg[8];
    uint8_t arg_got;
    uint8_t arg_need;
    uint8_t addr_op;
    uint8_t cur_reg;
    uint16_t st_left;
    uint8_t st_pi;
    uint32_t ptr;
    uint32_t cur_addr;
    uint32_t nvm_base;
    uint8_t rxq[512];
    uint16_t rx_head;
    uint16_t rx_tail;
    uint16_t rx_count;
    uint32_t connect_calls;
    uint32_t disconnect_calls;
    uint32_t commit_count;
    uint32_t buf_erase_count;
    uint32_t page_erase_count;
    uint32_t chip_erase_count;
    uint32_t crc_calls;
    uint8_t key_ok;
    uint8_t log[4096];
    uint32_t log_len;
} pdi_sim_t;

typedef struct avrisp_fixture {
    mock_backend_t mock;
    nyausb_device_t dev;
    nyausb_avrisp_t avr;
    nyausb_function_t *fns[1];
    nyausb_device_config_t cfg;
    isp_sim_t sim;
    pdi_sim_t pdi;
} avrisp_fixture_t;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static uint8_t sim_handle(isp_sim_t *s, const uint8_t *q)
{
    uint16_t addr;
    uint32_t idx;

    /* Classic AVR ISP: READ SIGNATURE 0x30 0x00 <addr> 0x00. */
    if (q[0] == 0x30u && q[1] == 0x00u) {
        switch (q[2]) {
        case 0x00u:
            return 0x1Eu;
        case 0x01u:
            return 0x95u;
        case 0x02u:
            return 0x0Fu;
        default:
            return 0x00u;
        }
    }
    /* CHIP ERASE 0xAC 0x80 0x00 0x00. */
    if (q[0] == 0xACu && q[1] == 0x80u) {
        memset(s->flash, 0xFF, sizeof(s->flash));
        memset(s->eeprom, 0xFF, sizeof(s->eeprom));
            s->erased = 1u;
        return 0x00u;
    }
    /* READ CALIBRATION / OSCCAL 0x38 0x00 0x00 0x00. */
    if (q[0] == 0x38u && q[1] == 0x00u) {
        return 0x80u;
    }
    /* READ FUSE / LOCK: low 50 00, high 58 08, ext 50 08, lock 58 00. */
    if (q[0] == 0x50u && q[1] == 0x00u) {
        return 0xFFu;
    }
    if (q[0] == 0x58u && q[1] == 0x08u) {
        return 0xDAu;
    }
    if (q[0] == 0x50u && q[1] == 0x08u) {
        return 0xFDu;
    }
    if (q[0] == 0x58u && q[1] == 0x00u) {
        return 0xFFu;
    }
    if (q[0] == 0x4Du) {
        s->ext = q[2];
        return 0x00u;
    }
    if (q[0] == 0x40u || q[0] == 0x48u) {
        addr = (uint16_t)(((uint16_t)q[1] << 8) | q[2]);
        idx = ((uint32_t)s->ext << 16) + (uint32_t)addr;
        idx = idx * 2u + ((q[0] & 0x08u) ? 1u : 0u);
        if (idx < (uint32_t)sizeof(s->flash)) {
            s->flash[idx] = q[3];
        }
        return 0x00u;
    }
    if (q[0] == 0x20u || q[0] == 0x28u) {
        addr = (uint16_t)(((uint16_t)q[1] << 8) | q[2]);
        idx = ((uint32_t)s->ext << 16) + (uint32_t)addr;
        idx = idx * 2u + ((q[0] & 0x08u) ? 1u : 0u);
        return (idx < (uint32_t)sizeof(s->flash)) ? s->flash[idx] : 0xFFu;
    }
    if (q[0] == 0x4Cu) {
        s->commit_count++;
        return 0x00u;
    }
    if (q[0] == 0xC0u) {
        addr = (uint16_t)(((uint16_t)q[1] << 8) | q[2]);
        if ((uint32_t)addr < (uint32_t)sizeof(s->eeprom)) {
            s->eeprom[addr] = q[3];
        }
        return 0x00u;
    }
    if (q[0] == 0xA0u) {
        addr = (uint16_t)(((uint16_t)q[1] << 8) | q[2]);
        return ((uint32_t)addr < (uint32_t)sizeof(s->eeprom)) ?
               s->eeprom[addr] : 0xFFu;
    }
    if (q[0] == 0xF0u) {
        if (s->busy_polls > 0u) {
            s->busy_polls--;
            return 0x01u;
        }
        return 0x00u;
    }
    return 0x00u;
}

static uint8_t sim_transfer(void *user, uint8_t out)
{
    isp_sim_t *s = &((avrisp_fixture_t *)user)->sim;
    uint8_t q[4];
    uint8_t resp = 0x00u;

    if (s->xfer_count < (uint32_t)sizeof(s->log)) {
        s->log[s->xfer_count] = out;
    }
    s->xfer_count++;
    s->seq[s->seq_len++] = out;
    if (s->seq_len == 3u && s->seq[0] == 0xACu && s->seq[1] == 0x53u &&
        s->seq[2] == 0x00u) {
        resp = 0x53u; /* Enter Programming Mode acknowledge (3rd byte). */
    }
    if (s->seq_len == 4u) {
        memcpy(q, s->seq, sizeof(q));
        s->seq_len = 0u;
        resp = sim_handle(s, q);
    }
    return resp;
}

static void sim_reset(void *user, bool asserted, uint8_t polarity)
{
    isp_sim_t *s = &((avrisp_fixture_t *)user)->sim;
    if (asserted) {
        s->reset_assert_calls++;
    } else {
        s->reset_release_calls++;
    }
    s->reset_last_polarity = polarity;
}

static void sim_sck(void *user, uint8_t duration)
{
    isp_sim_t *s = &((avrisp_fixture_t *)user)->sim;
    s->sck_calls++;
    s->sck_value = duration;
}

static void sim_enable(void *user, bool enabled)
{
    isp_sim_t *s = &((avrisp_fixture_t *)user)->sim;
    s->enable_calls++;
    s->enabled = enabled ? 1u : 0u;
}

static void sim_delay(void *user, uint16_t ms)
{
    isp_sim_t *s = &((avrisp_fixture_t *)user)->sim;
    s->delay_calls++;
    s->delay_total_ms += (uint32_t)ms;
}

static bool pdi_log_contains(const pdi_sim_t *s, const uint8_t *pat,
                             uint32_t pat_len)
{
    uint32_t i;

    if (pat_len == 0u || pat_len > s->log_len) {
        return false;
    }
    for (i = 0u; i + pat_len <= s->log_len; i++) {
        if (memcmp(s->log + i, pat, (size_t)pat_len) == 0) {
            return true;
        }
    }
    return false;
}

static bool pdi_nvm_reg(const pdi_sim_t *s, uint32_t addr, uint8_t *reg)
{
    uint32_t base = s->nvm_base & 0x00FFFFFFu;
    uint32_t a = addr & 0x00FFFFFFu;

    if (a >= base && a < base + 0x40u) {
        *reg = (uint8_t)(a - base);
        return true;
    }
    return false;
}

static uint8_t pdi_read_byte(pdi_sim_t *s, uint32_t addr)
{
    uint8_t reg;

    if (pdi_nvm_reg(s, addr, &reg)) {
        if (reg >= 0x04u && reg <= 0x06u) {
            return s->crc[reg - 0x04u];
        }
        if (reg == 0x0Fu) {
            return 0x00u;
        }
        return s->nvmregs[reg & 0x3Fu];
    }
    return s->mem[addr & 0x7FFu];
}

static bool pdi_is_page_write_cmd(uint8_t cmd)
{
    return cmd == 0x2Eu || cmd == 0x24u || cmd == 0x2Cu ||
           cmd == 0x35u || cmd == 0x1Au;
}

static bool pdi_is_page_erase_cmd(uint8_t cmd)
{
    return cmd == 0x22u || cmd == 0x2Au || cmd == 0x32u || cmd == 0x18u;
}

static void pdi_write_byte(pdi_sim_t *s, uint32_t addr, uint8_t value)
{
    uint8_t reg;

    if (pdi_nvm_reg(s, addr, &reg)) {
        s->nvmregs[reg & 0x3Fu] = value;
        if (reg == 0x0Au) {
            s->nvmcmd = value;
        } else if (reg == 0x0Bu && (value & 0x01u) != 0u) {
            if (s->nvmcmd == 0x40u) {
                s->chip_erase_count++;
                memset(s->mem, 0xFF, sizeof(s->mem));
            } else if (s->nvmcmd == 0x78u || s->nvmcmd == 0x38u ||
                       s->nvmcmd == 0x39u) {
                s->crc_calls++;
                s->crc[0] = 0x22u;
                s->crc[1] = 0x11u;
                s->crc[2] = 0x33u;
            } else if (s->nvmcmd == 0x26u || s->nvmcmd == 0x36u) {
                s->buf_erase_count++;
            }
        }
        return;
    }
    if (pdi_is_page_write_cmd(s->nvmcmd)) {
        s->commit_count++;
        return;
    }
    if (pdi_is_page_erase_cmd(s->nvmcmd)) {
        s->page_erase_count++;
        return;
    }
    s->mem[addr & 0x7FFu] = value;
}

static void pdi_rx_push(pdi_sim_t *s, uint8_t b)
{
    if (s->rx_count < (uint16_t)sizeof(s->rxq)) {
        s->rxq[s->rx_tail] = b;
        s->rx_tail = (uint16_t)((s->rx_tail + 1u) % sizeof(s->rxq));
        s->rx_count++;
    }
}

static bool sim_pdi_send(void *user, uint8_t byte)
{
    pdi_sim_t *s = &((avrisp_fixture_t *)user)->pdi;

    if (s->log_len < (uint32_t)sizeof(s->log)) {
        s->log[s->log_len++] = byte;
    }
    if (s->st_left > 0u) {
        pdi_write_byte(s, s->ptr, byte);
        if (s->st_pi != 0u) {
            s->ptr++;
        }
        s->st_left--;
        return true;
    }
    switch (s->state) {
    case PDI_S_CMD:
        if ((byte & 0xF0u) == 0x80u) { /* LDCS */
            pdi_rx_push(s, s->regs[byte & 0x0Fu]);
        } else if ((byte & 0xF0u) == 0xC0u) { /* STCS */
            s->cur_reg = (uint8_t)(byte & 0x0Fu);
            s->state = PDI_S_STCS;
        } else if (byte == 0xE0u) { /* KEY */
            s->state = PDI_S_KEY;
            s->arg_got = 0u;
        } else if ((byte & 0xF0u) == 0x00u) { /* LDS */
            s->addr_op = 1u;
            s->arg_need = (uint8_t)(((byte >> 2) & 3u) + 1u);
            s->arg_got = 0u;
            s->state = PDI_S_ADDR;
        } else if ((byte & 0xF0u) == 0x40u) { /* STS */
            s->addr_op = 2u;
            s->arg_need = (uint8_t)(((byte >> 2) & 3u) + 1u);
            s->arg_got = 0u;
            s->state = PDI_S_ADDR;
        } else if ((byte & 0xF0u) == 0x60u) { /* ST */
            uint8_t pa = (uint8_t)((byte >> 2) & 3u);
            uint8_t dsz = (uint8_t)(byte & 3u);

            if (pa == 2u) {
                s->addr_op = 3u;
                s->arg_need = (uint8_t)(dsz + 1u);
                s->arg_got = 0u;
                s->state = PDI_S_ADDR;
            } else {
                s->st_left = (uint16_t)(s->repeat + 1u);
                s->st_pi = (pa == 1u) ? 1u : 0u;
                s->repeat = 0u;
            }
        } else if ((byte & 0xF0u) == 0x20u) { /* LD */
            uint8_t pa = (uint8_t)((byte >> 2) & 3u);

            if (pa == 2u) {
                s->addr_op = 4u;
                s->arg_need = (uint8_t)((byte & 3u) + 1u);
                s->arg_got = 0u;
                s->state = PDI_S_ADDR;
            } else {
                uint16_t n = (uint16_t)s->repeat + 1u;
                uint16_t i;
                for (i = 0u; i < n; i++) {
                    pdi_rx_push(s, pdi_read_byte(s, s->ptr));
                    if (pa == 1u) {
                        s->ptr++;
                    }
                }
                s->repeat = 0u;
            }
        } else if ((byte & 0xF0u) == 0xA0u) { /* REPEAT */
            s->arg_need = (uint8_t)((byte & 3u) + 1u);
            s->arg_got = 0u;
            s->state = PDI_S_REPEAT;
        }
        break;

    case PDI_S_STCS:
        s->regs[s->cur_reg] = byte;
        s->state = PDI_S_CMD;
        break;

    case PDI_S_KEY:
        s->arg[s->arg_got++] = byte;
        if (s->arg_got == 8u) {
            static const uint8_t expect[8] = {
                0x12u, 0x89u, 0xABu, 0x45u, 0xCDu, 0xD8u, 0x88u, 0xFFu
            };
            bool ok = true;
            uint8_t i;
            for (i = 0u; i < 8u; i++) {
                if (s->arg[i] != expect[7u - i]) {
                    ok = false;
                }
            }
            if (ok) {
                s->key_ok = 1u;
                s->regs[0] |= 0x02u;
            }
            s->state = PDI_S_CMD;
        }
        break;

    case PDI_S_ADDR: {
        uint32_t addr = 0u;
        uint8_t i;

        s->arg[s->arg_got++] = byte;
        if (s->arg_got < s->arg_need) {
            break;
        }
        for (i = 0u; i < s->arg_need; i++) {
            addr |= (uint32_t)s->arg[i] << (8u * i);
        }
        if (s->addr_op == 1u) { /* LDS */
            pdi_rx_push(s, pdi_read_byte(s, addr));
        } else if (s->addr_op == 2u) { /* STS */
            s->cur_addr = addr;
            s->state = PDI_S_STS_DATA;
            break;
        } else { /* ST direct pointer or LD direct */
            s->ptr = addr;
        }
        s->state = PDI_S_CMD;
        break;
    }

    case PDI_S_STS_DATA:
        pdi_write_byte(s, s->cur_addr, byte);
        s->state = PDI_S_CMD;
        break;

    case PDI_S_REPEAT:
        s->arg[s->arg_got++] = byte;
        if (s->arg_got < s->arg_need) {
            break;
        }
        s->repeat = s->arg[0];
        if (s->arg_need > 1u) {
            s->repeat |= (uint16_t)s->arg[1] << 8;
        }
        s->state = PDI_S_CMD;
        break;

    default:
        s->state = PDI_S_CMD;
        break;
    }
    return true;
}

static bool sim_pdi_recv(void *user, uint8_t *byte)
{
    pdi_sim_t *s = &((avrisp_fixture_t *)user)->pdi;

    if (s->rx_count == 0u) {
        return false;
    }
    *byte = s->rxq[s->rx_head];
    s->rx_head = (uint16_t)((s->rx_head + 1u) % sizeof(s->rxq));
    s->rx_count--;
    return true;
}

static void sim_pdi_connect(void *user)
{
    pdi_sim_t *s = &((avrisp_fixture_t *)user)->pdi;

    s->connect_calls++;
    s->state = PDI_S_CMD;
    s->st_left = 0u;
    s->repeat = 0u;
    s->rx_head = 0u;
    s->rx_tail = 0u;
    s->rx_count = 0u;
}

static void sim_pdi_disconnect(void *user)
{
    pdi_sim_t *s = &((avrisp_fixture_t *)user)->pdi;

    s->disconnect_calls++;
}

static void fixture_init(avrisp_fixture_t *f)
{
    nyausb_avrisp_config_t ac;
    nyausb_avrisp_callbacks_t cb;

    memset(f, 0, sizeof(*f));
    mock_backend_init(&f->mock);
    memset(f->pdi.mem, 0xFF, sizeof(f->pdi.mem));
    f->pdi.nvm_base = 0x010001C0u;
    nyausb_avrisp_config_defaults(&ac);
    memset(&cb, 0, sizeof(cb));
    cb.transfer = sim_transfer;
    cb.set_reset = sim_reset;
    cb.set_sck = sim_sck;
    cb.enable = sim_enable;
    cb.delay_ms = sim_delay;
    cb.pdi_connect = sim_pdi_connect;
    cb.pdi_disconnect = sim_pdi_disconnect;
    cb.pdi_send = sim_pdi_send;
    cb.pdi_recv = sim_pdi_recv;
    ac.interface_string = rom_str("AVRISP");
    ac.build_number_low = 4u;
    ac.build_number_high = 5u;
    ac.hw_version = 3u;
    ac.sw_major = 1u;
    ac.sw_minor = 2u;
    ac.vtarget = 50u;
    ac.sck_duration = 6u;
    ac.reset_polarity = 1u;
    ac.discharge_delay = 7u;
    ac.poll_limit = 8u;
    nyausb_avrisp_init(&f->avr, f, &ac, &cb);
    f->fns[0] = &f->avr.function;
    memset(&f->cfg, 0, sizeof(f->cfg));
    f->cfg.vid = 0x03EBu;
    f->cfg.pid = 0x2104u;
    f->cfg.device_class = 0xFFu;
    f->cfg.max_power = 50u;
    f->cfg.manufacturer = rom_str("TestMfg");
    f->cfg.product = rom_str("AVRISP Test");
    f->cfg.serial = rom_str("AVR42");
    CHECK_EQ(NYAUSB_OK,
             nyausb_init(&f->dev, &f->mock.backend, &f->cfg, f->fns, 1u));
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f->dev, true));
}

static void enumerate(avrisp_fixture_t *f)
{
    vhost_result_t r;
    vhost_reset(&f->dev, &f->mock);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR, 0x0100u, 0u, 18u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
        NYAUSB_REQ_SET_ADDRESS, 9u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK, vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
        NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u, &r));
    CHECK(nyausb_avrisp_is_configured(&f->avr));
}

static void send_packet(avrisp_fixture_t *f, const uint8_t *data, uint16_t len)
{
    uint16_t transferred = 0u;
    CHECK_EQ(1u, mock_ep(&f->mock, EP_OUT)->busy);
    CHECK(vhost_ep_out(&f->dev, &f->mock, EP_OUT, data, len,
                       NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(len, transferred);
}

static void send_command(avrisp_fixture_t *f, const uint8_t *data, uint16_t len)
{
    uint16_t off = 0u;
    while (off < len) {
        uint16_t n = (uint16_t)(len - off);
        if (n > PKT) {
            n = PKT;
        }
        send_packet(f, data + off, n);
        off = (uint16_t)(off + n);
    }
    if (len != 0u && (len % PKT) == 0u) {
        send_packet(f, data, 0u); /* ZLP after a full-size transfer */
    }
}

static uint16_t read_reply(avrisp_fixture_t *f, uint8_t *out, uint16_t cap)
{
    uint16_t total = 0u;
    for (;;) {
        uint8_t pkt[PKT];
        uint16_t transferred = 0u;
        if (mock_ep(&f->mock, EP_IN)->busy == 0u) {
            break;
        }
        CHECK(vhost_ep_in(&f->dev, &f->mock, EP_IN, pkt, (uint16_t)sizeof(pkt),
                          NYAUSB_XFER_OK, &transferred));
        if (transferred == 0u) {
            break; /* terminating ZLP */
        }
        CHECK(total + transferred <= cap);
        memcpy(out + total, pkt, transferred);
        total = (uint16_t)(total + transferred);
        if (transferred < PKT) {
            break;
        }
    }
    return total;
}

static void run_command(avrisp_fixture_t *f, const uint8_t *cmd, uint16_t len,
                        uint8_t *out, uint16_t *out_len)
{
    send_command(f, cmd, len);
    *out_len = read_reply(f, out, 300u);
}

static void test_descriptors(void)
{
    avrisp_fixture_t f;
    vhost_result_t r;

    fixture_init(&f);
    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(NYAUSB_OK, vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
        NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL, 0u, &r));
    /* config 9 + interface 9 + 2 * endpoint 7 = 32 */
    CHECK_EQ(32u, r.length);
    CHECK_EQ(32u, r.data[2]);
    CHECK_EQ(1u, r.data[4]);
    CHECK_EQ(9u, r.data[9]);
    CHECK_EQ(2u, r.data[13]);
    CHECK_EQ(0xFFu, r.data[14]);
    CHECK_EQ(4u, r.data[17]);
    CHECK_EQ(0x01u, r.data[20]);
    CHECK_EQ(64u, r.data[22]);
    CHECK_EQ(0x81u, r.data[27]);
    CHECK_EQ(64u, r.data[29]);
    CHECK_EQ(0x01u, nyausb_ep_address(f.avr.ep_out));
    CHECK_EQ(0x81u, nyausb_ep_address(f.avr.ep_in));
    CHECK(!nyausb_avrisp_is_configured(&f.avr));
    enumerate(&f);
    CHECK_EQ(1u, mock_ep(&f.mock, EP_OUT)->busy);
    CHECK_EQ(64u, mock_ep(&f.mock, EP_OUT)->len);
    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

static void test_protocol_basic(void)
{
    avrisp_fixture_t f;
    uint8_t cmd[64];
    uint8_t out[300];
    uint16_t n = 0u;

    fixture_init(&f);
    enumerate(&f);

    {
        uint8_t sign_on[] = { 0x01u };
        run_command(&f, sign_on, 1u, out, &n);
        CHECK_EQ(13u, n);
        CHECK_EQ(0x01u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        CHECK_EQ(10u, out[2]);
        CHECK(memcmp(&out[3], "AVRISP_MK2", 10u) == 0);
    }
    {
        uint8_t get_vtarget[] = { 0x03u, 0x94u };
        run_command(&f, get_vtarget, 2u, out, &n);
        CHECK_EQ(3u, n);
        CHECK_EQ(0x03u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        CHECK_EQ(50u, out[2]);
    }
    {
        uint8_t set_sck[] = { 0x02u, 0x98u, 0x03u };
        uint8_t get_sck[] = { 0x03u, 0x98u };
        run_command(&f, set_sck, 3u, out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0x02u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        run_command(&f, get_sck, 2u, out, &n);
        CHECK_EQ(3u, n);
        CHECK_EQ(3u, out[2]);
    }
    {
        uint8_t set_ro[] = { 0x02u, 0x94u, 0x10u };
        uint8_t get_bad[] = { 0x03u, 0x7Fu };
        run_command(&f, set_ro, 3u, out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0xC0u, out[1]);
        run_command(&f, get_bad, 2u, out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0xC0u, out[1]);
    }
    {
        uint8_t load_addr[] = { 0x06u, 0x00u, 0x01u, 0x23u, 0x45u };
        run_command(&f, load_addr, 5u, out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0x06u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        CHECK_EQ(0x00012345u, f.avr.address);
    }
    {
        uint8_t reset_prot[] = { 0x0Au };
        uint8_t unknown[] = { 0x77u };
        run_command(&f, reset_prot, 1u, out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0x0Au, out[0]);
        CHECK_EQ(0x00u, out[1]);
        run_command(&f, unknown, 1u, out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0x77u, out[0]);
        CHECK_EQ(0xC9u, out[1]);
    }
    {
        uint8_t read_sig[] = { 0x1Bu, 0x04u, 0x30u, 0x00u, 0x00u, 0x00u };
        uint8_t read_bad[] = { 0x18u, 0x05u, 0x50u, 0x00u, 0x00u, 0x00u };
        uint8_t read_osc[] = { 0x1Cu, 0x04u, 0x38u, 0x00u, 0x00u, 0x00u };
        run_command(&f, read_sig, 6u, out, &n);
        CHECK_EQ(4u, n);
        CHECK_EQ(0x1Bu, out[0]);
        CHECK_EQ(0x00u, out[1]);
        CHECK_EQ(0x1Eu, out[2]);
        CHECK_EQ(0x00u, out[3]);
        run_command(&f, read_bad, 6u, out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0x18u, out[0]);
        CHECK_EQ(0xCAu, out[1]);
        run_command(&f, read_osc, 6u, out, &n);
        CHECK_EQ(4u, n);
        CHECK_EQ(0x80u, out[2]);
    }
    {
        uint8_t rd_fuse[] = { 0x18u, 0x04u, 0x50u, 0x00u, 0x00u, 0x00u };
        uint8_t rd_hfuse[] = { 0x18u, 0x04u, 0x58u, 0x08u, 0x00u, 0x00u };
        uint8_t rd_efuse[] = { 0x18u, 0x04u, 0x50u, 0x08u, 0x00u, 0x00u };
        uint8_t rd_lock[] = { 0x1Au, 0x04u, 0x58u, 0x00u, 0x00u, 0x00u };
        run_command(&f, rd_fuse, 6u, out, &n);
        CHECK_EQ(4u, n);
        CHECK_EQ(0x18u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        CHECK_EQ(0xFFu, out[2]);
        CHECK_EQ(0x00u, out[3]);
        run_command(&f, rd_hfuse, 6u, out, &n);
        CHECK_EQ(4u, n);
        CHECK_EQ(0xDAu, out[2]);
        run_command(&f, rd_efuse, 6u, out, &n);
        CHECK_EQ(4u, n);
        CHECK_EQ(0xFDu, out[2]);
        run_command(&f, rd_lock, 6u, out, &n);
        CHECK_EQ(4u, n);
        CHECK_EQ(0x1Au, out[0]);
        CHECK_EQ(0xFFu, out[2]);
    }
    {
        uint8_t spi_multi[] = { 0x1Du, 0x04u, 0x01u, 0x03u,
                                0x30u, 0x00u, 0x00u, 0x00u };
        run_command(&f, spi_multi, 8u, out, &n);
        CHECK_EQ(4u, n);
        CHECK_EQ(0x1Du, out[0]);
        CHECK_EQ(0x00u, out[1]);
        CHECK_EQ(0x1Eu, out[2]);
        CHECK_EQ(0x00u, out[3]);
    }
    {
        /* Full-size unknown command: device drains until the ZLP. */
        memset(cmd, 0, sizeof(cmd));
        cmd[0] = 0x77u;
        send_packet(&f, cmd, 64u);
        CHECK_EQ(0u, read_reply(&f, out, 300u));
        send_packet(&f, cmd, 0u);
        n = read_reply(&f, out, 300u);
        CHECK_EQ(2u, n);
        CHECK_EQ(0x77u, out[0]);
        CHECK_EQ(0xC9u, out[1]);
    }

    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

static void test_isp_program_read(void)
{
    avrisp_fixture_t f;
    uint8_t cmd[280];
    uint8_t out[300];
    uint16_t n = 0u;
    uint8_t img[8] = { 0x11u, 0x22u, 0x33u, 0x44u,
                       0x55u, 0x66u, 0x77u, 0x88u };
    uint16_t i;

    fixture_init(&f);
    enumerate(&f);

    {
        uint8_t enter[] = { 0x10u, 10u, 1u, 2u, 2u, 0u, 0x53u, 3u,
                            0xACu, 0x53u, 0x00u, 0x00u };
        run_command(&f, enter, (uint16_t)sizeof(enter), out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0x10u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        CHECK_EQ(1u, f.sim.reset_assert_calls);
        CHECK_EQ(0u, f.sim.reset_release_calls);
        CHECK_EQ(1u, f.sim.reset_last_polarity);
        CHECK_EQ(1u, f.sim.enable_calls);
        CHECK_EQ(1u, f.sim.enabled);
        CHECK_EQ(1u, f.sim.sck_calls);
        CHECK_EQ(6u, f.sim.sck_value);
        CHECK_EQ(3u, f.sim.delay_total_ms);
    }

    /* Program 8 bytes of flash in one page (paged writes + commit, delay). */
    {
        uint8_t load[] = { 0x06u, 0x00u, 0x00u, 0x00u, 0x00u };
        uint8_t prog[18] = { 0x13u, 0x00u, 0x08u, 0x91u, 5u,
                             0x40u, 0x4Cu, 0x20u, 0x7Fu, 0x7Fu,
                             0x11u, 0x22u, 0x33u, 0x44u,
                             0x55u, 0x66u, 0x77u, 0x88u };
        run_command(&f, load, 5u, out, &n);
        CHECK_EQ(0x00u, out[1]);
        run_command(&f, prog, (uint16_t)sizeof(prog), out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0x13u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        CHECK(memcmp(f.sim.flash, img, sizeof(img)) == 0);
        CHECK_EQ(1u, f.sim.commit_count);
        CHECK_EQ(4u, f.avr.address);
        CHECK_EQ(8u, f.sim.delay_total_ms); /* +5 ms page commit */
    }

    /* Read the same bytes back from address 0. */
    {
        uint8_t load[] = { 0x06u, 0x00u, 0x00u, 0x00u, 0x00u };
        uint8_t read[] = { 0x14u, 0x00u, 0x08u, 0x20u };
        run_command(&f, load, 5u, out, &n);
        run_command(&f, read, 4u, out, &n);
        CHECK_EQ(11u, n);
        CHECK_EQ(0x14u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        CHECK(memcmp(&out[2], img, sizeof(img)) == 0);
        CHECK_EQ(0x00u, out[10]);
        CHECK_EQ(4u, f.avr.address);
    }

    /* EEPROM byte programming and reading. */
    {
        uint8_t load[] = { 0x06u, 0x00u, 0x00u, 0x00u, 0x00u };
        uint8_t prog[13] = { 0x15u, 0x00u, 0x03u, 0x02u, 3u,
                             0xC0u, 0x00u, 0xA0u, 0xFFu, 0xFFu,
                             0xA1u, 0xB2u, 0xC3u };
        uint8_t read[] = { 0x16u, 0x00u, 0x03u, 0xA0u };
        run_command(&f, load, 5u, out, &n);
        run_command(&f, prog, (uint16_t)sizeof(prog), out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0x15u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        CHECK_EQ(0xA1u, f.sim.eeprom[0]);
        CHECK_EQ(0xB2u, f.sim.eeprom[1]);
        CHECK_EQ(0xC3u, f.sim.eeprom[2]);
        CHECK_EQ(17u, f.sim.delay_total_ms); /* +3 ms per byte */
        run_command(&f, load, 5u, out, &n);
        run_command(&f, read, 4u, out, &n);
        CHECK_EQ(6u, n);
        CHECK_EQ(0x16u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        CHECK_EQ(0xA1u, out[2]);
        CHECK_EQ(0xB2u, out[3]);
        CHECK_EQ(0xC3u, out[4]);
        CHECK_EQ(0x00u, out[5]);
    }

    /* 256-byte flash read: 259-byte response split into 64-byte packets. */
    for (i = 0u; i < 256u; i++) {
        f.sim.flash[i] = (uint8_t)i;
    }
    {
        uint8_t load[] = { 0x06u, 0x00u, 0x00u, 0x00u, 0x00u };
        uint8_t read[4] = { 0x14u, 0x01u, 0x00u, 0x20u };
        run_command(&f, load, 5u, out, &n);
        run_command(&f, read, 4u, out, &n);
        CHECK_EQ(259u, n);
        CHECK_EQ(0x14u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        for (i = 0u; i < 256u; i++) {
            CHECK_EQ((uint8_t)i, out[2u + i]);
        }
        CHECK_EQ(0x00u, out[258]);
    }

    /* 61-byte read gives a 64-byte response followed by a ZLP. */
    {
        uint8_t load[] = { 0x06u, 0x00u, 0x00u, 0x00u, 0x00u };
        uint8_t read[4] = { 0x14u, 0x00u, 0x3Du, 0x20u };
        run_command(&f, load, 5u, out, &n);
        run_command(&f, read, 4u, out, &n);
        CHECK_EQ(64u, n);
        CHECK_EQ(0x14u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        for (i = 0u; i < 61u; i++) {
            CHECK_EQ((uint8_t)i, out[2u + i]);
        }
        CHECK_EQ(0x00u, out[63]);
        CHECK_EQ(0u, mock_ep(&f.mock, EP_IN)->busy);
    }

    /* 54 data bytes -> 64-byte OUT transfer + host ZLP. */
    {
        uint8_t load[] = { 0x06u, 0x00u, 0x00u, 0x00u, 0x00u };
        memset(cmd, 0, sizeof(cmd));
        cmd[0] = 0x13u;
        cmd[1] = 0x00u;
        cmd[2] = 54u;
        cmd[3] = 0x91u;
        cmd[4] = 4u;
        cmd[5] = 0x40u;
        cmd[6] = 0x4Cu;
        cmd[7] = 0x20u;
        cmd[8] = 0x7Fu;
        cmd[9] = 0x7Fu;
        for (i = 0u; i < 54u; i++) {
            cmd[10u + i] = (uint8_t)(i + 1u);
        }
        memset(f.sim.flash, 0, sizeof(f.sim.flash));
        run_command(&f, load, 5u, out, &n);
        run_command(&f, cmd, 64u, out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0x13u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        for (i = 0u; i < 54u; i++) {
            CHECK_EQ((uint8_t)(i + 1u), f.sim.flash[i]);
        }
        CHECK_EQ(2u, f.sim.commit_count);
    }

    /* 60 data bytes -> 70-byte OUT transfer split into 64 + 6 bytes. */
    {
        uint8_t load[] = { 0x06u, 0x00u, 0x00u, 0x00u, 0x00u };
        memset(cmd, 0, sizeof(cmd));
        cmd[0] = 0x13u;
        cmd[1] = 0x00u;
        cmd[2] = 60u;
        cmd[3] = 0x91u;
        cmd[4] = 4u;
        cmd[5] = 0x40u;
        cmd[6] = 0x4Cu;
        cmd[7] = 0x20u;
        cmd[8] = 0x7Fu;
        cmd[9] = 0x7Fu;
        for (i = 0u; i < 60u; i++) {
            cmd[10u + i] = (uint8_t)(0x80u + i);
        }
        memset(f.sim.flash, 0, sizeof(f.sim.flash));
        run_command(&f, load, 5u, out, &n);
        run_command(&f, cmd, 70u, out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0x00u, out[1]);
        for (i = 0u; i < 60u; i++) {
            CHECK_EQ((uint8_t)(0x80u + i), f.sim.flash[i]);
        }
        CHECK_EQ(3u, f.sim.commit_count);
    }

    /* Framing is still in sync after all multi-packet transfers. */
    {
        uint8_t sign_on[] = { 0x01u };
        run_command(&f, sign_on, 1u, out, &n);
        CHECK_EQ(13u, n);
        CHECK_EQ(0x01u, out[0]);
    }

    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

static bool log_contains(const isp_sim_t *s, const uint8_t *pat, uint32_t len)
{
    uint32_t count = s->xfer_count;
    uint32_t i;
    if (count > (uint32_t)sizeof(s->log)) {
        count = (uint32_t)sizeof(s->log);
    }
    if (len == 0u || len > count) {
        return false;
    }
    for (i = 0u; i + len <= count; i++) {
        if (memcmp(&s->log[i], pat, len) == 0) {
            return true;
        }
    }
    return false;
}

static void test_isp_misc(void)
{
    avrisp_fixture_t f;
    uint8_t out[300];
    uint16_t n = 0u;
    uint32_t xfers_before;

    fixture_init(&f);
    enumerate(&f);

    /* Chip erase with ready/busy polling: 2 busy replies, then ready. */
    f.sim.flash[0] = 0xAAu;
    f.sim.busy_polls = 2u;
    {
        uint8_t erase[] = { 0x12u, 1u, 1u, 0xACu, 0x80u, 0x00u, 0x00u };
        run_command(&f, erase, 7u, out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0x12u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        CHECK_EQ(1u, f.sim.erased);
        CHECK_EQ(0xFFu, f.sim.flash[0]);
        CHECK_EQ(0u, f.sim.busy_polls);
    }

    /* Busy forever: poll_limit=8 stops the wait and reports RDY/BSY timeout. */
    f.sim.busy_polls = 1000u;
    {
        uint8_t erase[] = { 0x12u, 1u, 1u, 0xACu, 0x80u, 0x00u, 0x00u };
        run_command(&f, erase, 7u, out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0x12u, out[0]);
        CHECK_EQ(0x81u, out[1]);
        CHECK_EQ(992u, f.sim.busy_polls);
    }
    f.sim.busy_polls = 0u;

    /* Chip erase with fixed delay. */
    {
        uint8_t erase[] = { 0x12u, 12u, 0u, 0xACu, 0x80u, 0x00u, 0x00u };
        uint32_t delay_before = f.sim.delay_total_ms;
        run_command(&f, erase, 7u, out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0x00u, out[1]);
        CHECK_EQ(delay_before + 12u, f.sim.delay_total_ms);
    }

    /* Leave programming mode: release reset, disable ISP, pre/post delays. */
    {
        uint8_t leave[] = { 0x11u, 2u, 3u };
        uint32_t delay_before = f.sim.delay_total_ms;
        run_command(&f, leave, 3u, out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0x11u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        CHECK_EQ(1u, f.sim.reset_release_calls);
        CHECK_EQ(1u, f.sim.reset_last_polarity);
        CHECK_EQ(1u, f.sim.enable_calls);
        CHECK_EQ(0u, f.sim.enabled);
        CHECK_EQ(delay_before + 5u, f.sim.delay_total_ms);
    }

    /* Program fuse and lock: write 4 SPI bytes, reply OK/OK. */
    {
        uint8_t prog_fuse[] = { 0x17u, 0xACu, 0x01u, 0x00u, 0x00u };
        uint8_t prog_lock[] = { 0x19u, 0xACu, 0xE0u, 0x00u, 0x00u };
        xfers_before = f.sim.xfer_count;
        run_command(&f, prog_fuse, 5u, out, &n);
        CHECK_EQ(3u, n);
        CHECK_EQ(0x17u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        CHECK_EQ(0x00u, out[2]);
        CHECK_EQ(xfers_before + 4u, f.sim.xfer_count);
        run_command(&f, prog_lock, 5u, out, &n);
        CHECK_EQ(3u, n);
        CHECK_EQ(0x19u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        CHECK_EQ(0x00u, out[2]);
        CHECK_EQ(xfers_before + 8u, f.sim.xfer_count);
    }

    /* Reading across the 64 KiB flash boundary issues LOAD EXTENDED ADDRESS. */
    {
        uint8_t load[] = { 0x06u, 0x00u, 0x00u, 0xFFu, 0xFEu };
        uint8_t read[4] = { 0x14u, 0x00u, 0x06u, 0x20u };
        uint8_t ext_pat[4] = { 0x4Du, 0x00u, 0x01u, 0x00u };
        f.sim.xfer_count = 0u;
        memset(f.sim.log, 0, sizeof(f.sim.log));
        run_command(&f, load, 5u, out, &n);
        CHECK_EQ(0x00u, out[1]);
        run_command(&f, read, 4u, out, &n);
        CHECK_EQ(9u, n);
        CHECK_EQ(0x14u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        CHECK_EQ(0x00u, out[8]);
        CHECK(log_contains(&f.sim, ext_pat, 4u));
    }

    /* LOAD_ADDRESS with bit 31 set arms the extended-address load. */
    {
        uint8_t load[] = { 0x06u, 0x80u, 0x00u, 0x00u, 0x00u };
        run_command(&f, load, 5u, out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0x00u, out[1]);
        CHECK_EQ(1u, f.avr.must_load_extended);
    }

    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

static void test_xprog_pdi(void)
{
    avrisp_fixture_t f;
    uint8_t out[300];
    uint16_t n;
    uint8_t i;

    fixture_init(&f);
    enumerate(&f);

    /* CMD_XPROG_SETMODE: PDI accepted, JTAG rejected. */
    {
        uint8_t setmode[] = { 0x51u, 0x00u };
        uint8_t jtag[] = { 0x51u, 0x01u };
        run_command(&f, setmode, 2u, out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0x51u, out[0]);
        CHECK_EQ(0x00u, out[1]);
        run_command(&f, jtag, 2u, out, &n);
        CHECK_EQ(2u, n);
        CHECK_EQ(0x51u, out[0]);
        CHECK_EQ(0xC0u, out[1]);
    }

    /* XPROG SET_PARAM: NVMBASE and EEPROM page size (big-endian). */
    {
        uint8_t setbase[] = { 0x50u, 0x07u, 0x01u, 0x01u, 0x00u, 0x01u, 0xC0u };
        uint8_t seteep[] = { 0x50u, 0x07u, 0x02u, 0x00u, 0x20u };
        run_command(&f, setbase, 7u, out, &n);
        CHECK_EQ(3u, n);
        CHECK_EQ(0x50u, out[0]);
        CHECK_EQ(0x07u, out[1]);
        CHECK_EQ(0x00u, out[2]);
        run_command(&f, seteep, 5u, out, &n);
        CHECK_EQ(3u, n);
        CHECK_EQ(0x00u, out[2]);
        CHECK_EQ(0x010001C0u, f.avr.xprog_nvm_base);
        CHECK_EQ(32u, f.avr.xprog_eeprom_page_size);
    }

    /* ENTER_PROGMODE: PDI activation, CTRL=0xC6, STATUS=0xFD, RESET
     * key, NVM key (Atmel-ICE sequence). */
    {
        uint8_t enter[] = { 0x50u, 0x01u };
        static const uint8_t keyseq[] = {
            0xE0u, 0xFFu, 0x88u, 0xD8u, 0xCDu, 0x45u, 0xABu, 0x89u, 0x12u
        };
        static const uint8_t ctrlseq[] = {
            0xC2u, 0xC6u, 0x82u, 0xC0u, 0xFDu, 0x80u
        };
        run_command(&f, enter, 2u, out, &n);
        CHECK_EQ(3u, n);
        CHECK_EQ(0x50u, out[0]);
        CHECK_EQ(0x01u, out[1]);
        CHECK_EQ(0x00u, out[2]);
        CHECK_EQ(1u, f.pdi.connect_calls);
        CHECK_EQ(1u, f.pdi.key_ok);
        CHECK_EQ(0x59u, f.pdi.regs[1]);
        CHECK_EQ(0xC6u, f.pdi.regs[2]);
        CHECK(pdi_log_contains(&f.pdi, ctrlseq, sizeof(ctrlseq)));
        CHECK(pdi_log_contains(&f.pdi, keyseq, sizeof(keyseq)));
    }

    /* READ_MEM 16 bytes (prep NVM + ST ptr + REPEAT 2-byte + LD PI). */
    for (i = 0u; i < 16u; i++) {
        f.pdi.mem[0x10u + i] = (uint8_t)(0x40u + i);
    }
    {
        uint8_t rd16[] = { 0x50u, 0x05u, 0x01u, 0x00u, 0x00u, 0x00u, 0x10u,
                           0x00u, 0x10u };
        static const uint8_t prelude[] = {
            0x4Cu, 0xCAu, 0x01u, 0x00u, 0x01u, 0x00u,
            0x4Cu, 0xC4u, 0x01u, 0x00u, 0x01u, 0xFFu
        };
        static const uint8_t repeatseq[] = {
            0x6Bu, 0x10u, 0x00u, 0x00u, 0x00u,
            0xA1u, 0x0Fu, 0x00u, 0x24u
        };
        run_command(&f, rd16, 9u, out, &n);
        CHECK_EQ(19u, n);
        CHECK_EQ(0x50u, out[0]);
        CHECK_EQ(0x05u, out[1]);
        CHECK_EQ(0x00u, out[2]);
        CHECK_MEM(&f.pdi.mem[0x10], out + 3, 16u);
        CHECK(pdi_log_contains(&f.pdi, prelude, sizeof(prelude)));
        CHECK(pdi_log_contains(&f.pdi, repeatseq, sizeof(repeatseq)));
    }
    /* READ_MEM 1 byte (ST ptr + LD indirect PI). */
    f.pdi.mem[0x20] = 0x5Au;
    {
        uint8_t rd1[] = { 0x50u, 0x05u, 0x01u, 0x00u, 0x00u, 0x00u, 0x20u,
                          0x00u, 0x01u };
        run_command(&f, rd1, 9u, out, &n);
        CHECK_EQ(4u, n);
        CHECK_EQ(0x00u, out[2]);
        CHECK_EQ(0x5Au, out[3]);
    }

    /* WRITE_MEM paged (APPL, page erase buffer + load + write page). */
    {
        uint8_t wr[] = { 0x50u, 0x04u, 0x01u, 0x03u,
                         0x00u, 0x00u, 0x00u, 0x40u, 0x00u, 0x08u,
                         1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u };
        static const uint8_t cmd_erase_buff[] = {
            0x4Cu, 0xCAu, 0x01u, 0x00u, 0x01u, 0x26u
        };
        static const uint8_t cmd_load_buff[] = {
            0x4Cu, 0xCAu, 0x01u, 0x00u, 0x01u, 0x23u
        };
        static const uint8_t cmd_write_page[] = {
            0x4Cu, 0xCAu, 0x01u, 0x00u, 0x01u, 0x24u
        };
        run_command(&f, wr, 18u, out, &n);
        CHECK_EQ(3u, n);
        CHECK_EQ(0x00u, out[2]);
        CHECK_EQ(1u, f.pdi.commit_count);
        CHECK_EQ(1u, f.pdi.buf_erase_count);
        for (i = 0u; i < 8u; i++) {
            CHECK_EQ(i + 1u, f.pdi.mem[0x40u + i]);
        }
        CHECK(pdi_log_contains(&f.pdi, cmd_erase_buff, sizeof(cmd_erase_buff)));
        CHECK(pdi_log_contains(&f.pdi, cmd_load_buff, sizeof(cmd_load_buff)));
        CHECK(pdi_log_contains(&f.pdi, cmd_write_page, sizeof(cmd_write_page)));
    }

    /* WRITE_MEM non-paged (fuse byte). */
    f.pdi.mem[0x60] = 0xFFu;
    {
        uint8_t wr[] = { 0x50u, 0x04u, 0x04u, 0x00u, 0x00u, 0x00u, 0x00u,
                         0x60u, 0x00u, 0x01u, 0xAAu };
        run_command(&f, wr, 11u, out, &n);
        CHECK_EQ(3u, n);
        CHECK_EQ(0x00u, out[2]);
        CHECK_EQ(0xAAu, f.pdi.mem[0x60]);
    }

    /* ERASE app page, then chip erase. */
    {
        uint8_t er_page[] = { 0x50u, 0x03u, 0x05u, 0x00u, 0x00u, 0x00u, 0x40u };
        uint8_t er_chip[] = { 0x50u, 0x03u, 0x01u, 0x00u, 0x00u, 0x00u, 0x00u };
        run_command(&f, er_page, 7u, out, &n);
        CHECK_EQ(3u, n);
        CHECK_EQ(0x00u, out[2]);
        CHECK_EQ(1u, f.pdi.page_erase_count);
        run_command(&f, er_chip, 7u, out, &n);
        CHECK_EQ(3u, n);
        CHECK_EQ(0x00u, out[2]);
        CHECK_EQ(1u, f.pdi.chip_erase_count);
        CHECK_EQ(0xFFu, f.pdi.mem[0x10]);
    }

    /* CRC: fake target returns crc[0..2] = 22 11 33; reply puts
     * byte 2 first then low16 little-endian (33 22 11). */
    {
        uint8_t crc[] = { 0x50u, 0x06u, 0x01u };
        run_command(&f, crc, 3u, out, &n);
        CHECK_EQ(6u, n);
        CHECK_EQ(0x50u, out[0]);
        CHECK_EQ(0x06u, out[1]);
        CHECK_EQ(0x00u, out[2]);
        CHECK_EQ(0x33u, out[3]);
        CHECK_EQ(0x22u, out[4]);
        CHECK_EQ(0x11u, out[5]);
        CHECK_EQ(1u, f.pdi.crc_calls);
    }

    /* LEAVE_PROGMODE clears the RESET key and releases PDI pins. */
    {
        uint8_t leave[] = { 0x50u, 0x02u };
        run_command(&f, leave, 2u, out, &n);
        CHECK_EQ(3u, n);
        CHECK_EQ(0x50u, out[0]);
        CHECK_EQ(0x02u, out[1]);
        CHECK_EQ(0x00u, out[2]);
        CHECK_EQ(0x00u, f.pdi.regs[1]);
        CHECK_EQ(1u, f.pdi.disconnect_calls);
    }

    nyausb_deinit(&f.dev);
    CHECK_EQ(0u, f.mock.event_overflow);
}

int main(void)
{
    RUN_TEST(test_descriptors);
    RUN_TEST(test_protocol_basic);
    RUN_TEST(test_isp_program_read);
    RUN_TEST(test_isp_misc);
    RUN_TEST(test_xprog_pdi);
    printf("\n%d failure(s)\n", g_failures);
    return (g_failures == 0) ? 0 : 1;
}
