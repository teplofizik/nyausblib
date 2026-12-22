/* nyausb - AVRISP mkII (V2 protocol) programmer function over bulk USB. */
#include <stddef.h>
#include <string.h>

#include "nyausb/avrisp.h"

#define AVR_PKT NYAUSB_AVRISP_PACKET_SIZE
#define AVR_BUF NYAUSB_AVRISP_MAX_BUFFER

/* V2 protocol commands. */
#define CMD_SIGN_ON 0x01u
#define CMD_SET_PARAMETER 0x02u
#define CMD_GET_PARAMETER 0x03u
#define CMD_LOAD_ADDRESS 0x06u
#define CMD_RESET_PROTECTION 0x0Au
#define CMD_ENTER_PROGMODE_ISP 0x10u
#define CMD_LEAVE_PROGMODE_ISP 0x11u
#define CMD_CHIP_ERASE_ISP 0x12u
#define CMD_PROGRAM_FLASH_ISP 0x13u
#define CMD_READ_FLASH_ISP 0x14u
#define CMD_PROGRAM_EEPROM_ISP 0x15u
#define CMD_READ_EEPROM_ISP 0x16u
#define CMD_PROGRAM_FUSE_ISP 0x17u
#define CMD_READ_FUSE_ISP 0x18u
#define CMD_PROGRAM_LOCK_ISP 0x19u
#define CMD_READ_LOCK_ISP 0x1Au
#define CMD_READ_SIGNATURE_ISP 0x1Bu
#define CMD_READ_OSCCAL_ISP 0x1Cu
#define CMD_SPI_MULTI 0x1Du

/* V2 protocol status codes. */
#define ST_OK 0x00u
#define ST_TOUT 0x80u
#define ST_RDY_BSY_TOUT 0x81u
#define ST_CMD_FAILED 0xC0u
#define ST_CMD_UNKNOWN 0xC9u
#define ST_ILLEGAL_PARAM 0xCAu

/* Parameter IDs. */
#define PARAM_BUILD_LOW 0x80u
#define PARAM_BUILD_HIGH 0x81u
#define PARAM_HW_VER 0x90u
#define PARAM_SW_MAJOR 0x91u
#define PARAM_SW_MINOR 0x92u
#define PARAM_VTARGET 0x94u
#define PARAM_SCK_DURATION 0x98u
#define PARAM_RESET_POLARITY 0x9Eu
#define PARAM_STATUS_TGT_CONN 0xA1u
#define PARAM_DISCHARGEDELAY 0xA4u

#define PRIV_READ 0x01u
#define PRIV_WRITE 0x02u

/* ISP programming commands / modes. */
#define LOAD_EXTENDED_ADDRESS_CMD 0x4Du
#define HIGH_BYTE_MASK 0x08u
#define PROG_MODE_PAGED_WRITES_MASK 0x01u
#define PROG_MODE_WORD_TIMEDELAY_MASK 0x02u
#define PROG_MODE_WORD_VALUE_MASK 0x04u
#define PROG_MODE_WORD_READYBUSY_MASK 0x08u
#define PROG_MODE_PAGED_TIMEDELAY_MASK 0x10u
#define PROG_MODE_PAGED_VALUE_MASK 0x20u
#define PROG_MODE_PAGED_READYBUSY_MASK 0x40u
#define PROG_MODE_COMMIT_PAGE_MASK 0x80u

static const uint8_t avr_programmer_id[] = "AVRISP_MK2";

typedef struct avr_param_desc {
    uint8_t id;
    uint8_t privs;
    uint8_t index;
} avr_param_desc_t;

static const avr_param_desc_t avr_param_table[] = {
    { PARAM_BUILD_LOW, PRIV_READ, NYAUSB_AVRISP_PARAM_BUILD_LOW },
    { PARAM_BUILD_HIGH, PRIV_READ, NYAUSB_AVRISP_PARAM_BUILD_HIGH },
    { PARAM_HW_VER, PRIV_READ, NYAUSB_AVRISP_PARAM_HW_VERSION },
    { PARAM_SW_MAJOR, PRIV_READ, NYAUSB_AVRISP_PARAM_SW_MAJOR },
    { PARAM_SW_MINOR, PRIV_READ, NYAUSB_AVRISP_PARAM_SW_MINOR },
    { PARAM_VTARGET, PRIV_READ, NYAUSB_AVRISP_PARAM_VTARGET },
    { PARAM_SCK_DURATION, PRIV_READ | PRIV_WRITE, NYAUSB_AVRISP_PARAM_SCK_DURATION },
    { PARAM_RESET_POLARITY, PRIV_READ | PRIV_WRITE, NYAUSB_AVRISP_PARAM_RESET_POLARITY },
    { PARAM_STATUS_TGT_CONN, PRIV_READ, NYAUSB_AVRISP_PARAM_STATUS_TGT_CONN },
    { PARAM_DISCHARGEDELAY, PRIV_READ | PRIV_WRITE, NYAUSB_AVRISP_PARAM_DISCHARGE_DELAY }
};

static const avr_param_desc_t *avr_param_find(uint8_t id)
{
    size_t i;
    for (i = 0u; i < (sizeof(avr_param_table) / sizeof(avr_param_table[0])); i++) {
        if (avr_param_table[i].id == id) {
            return &avr_param_table[i];
        }
    }
    return NULL;
}

static uint16_t avr_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t avr_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* ------------------------------------------------------------------------- */
/* Descriptors                                                               */
/* ------------------------------------------------------------------------- */

static nyausb_status_t avr_declare(nyausb_function_t *fn,
                                   nyausb_desc_builder_t *builder)
{
    nyausb_avrisp_t *avr = (nyausb_avrisp_t *)fn->ctx;
    nyausb_status_t status = nyausb_desc_declare(builder, 1u, NULL);
    if (status != NYAUSB_OK) {
        return status;
    }
    if (avr->config.interface_string.size > 0u) {
        return nyausb_desc_add_string(builder, &avr->config.interface_string,
                                      &avr->interface_string_index);
    }
    avr->interface_string_index = 0u;
    return NYAUSB_OK;
}

static nyausb_status_t avr_describe(nyausb_function_t *fn,
                                    nyausb_desc_builder_t *builder)
{
    nyausb_avrisp_t *avr = (nyausb_avrisp_t *)fn->ctx;
    nyausb_ep_spec_t spec;
    nyausb_status_t status;
    uint8_t iface = nyausb_function_interface(fn, 0u);

    if (iface == 0xFFu) {
        return NYAUSB_ERR_INVALID;
    }
    avr->interface = iface;
    avr->ep_in = NULL;
    avr->ep_out = NULL;
    status = nyausb_desc_interface(builder, iface, 0u, 0xFFu, 0x00u, 0x00u,
                                   avr->interface_string_index);
    if (status != NYAUSB_OK) {
        return status;
    }
    spec.type = NYAUSB_EP_TYPE_BULK;
    spec.interval = 0u;
    spec.max_packet = (uint16_t)AVR_PKT;
    spec.direction = NYAUSB_EP_DIR_OUT;
    status = nyausb_desc_endpoint(builder, &spec, &avr->ep_out);
    if (status != NYAUSB_OK) {
        return status;
    }
    spec.direction = NYAUSB_EP_DIR_IN;
    return nyausb_desc_endpoint(builder, &spec, &avr->ep_in);
}

/* ------------------------------------------------------------------------- */
/* Bulk transport and response queue                                         */
/* ------------------------------------------------------------------------- */

static void avr_arm_out(nyausb_avrisp_t *avr);
static void avr_kick_tx(nyausb_avrisp_t *avr);
static void avr_process(nyausb_avrisp_t *avr, uint16_t len);

static void avr_tx_begin(nyausb_avrisp_t *avr)
{
    avr->tx_len = 0u;
    avr->tx_off = 0u;
    avr->tx_zlp = 0u;
}

static void avr_tx_put(nyausb_avrisp_t *avr, uint8_t b)
{
    if (avr->tx_len < (uint16_t)AVR_BUF) {
        avr->tx_buf[avr->tx_len++] = b;
    }
}

static void avr_tx_send(nyausb_avrisp_t *avr)
{
    avr->tx_off = 0u;
    avr->tx_zlp = (avr->tx_len > 0u && (avr->tx_len % AVR_PKT) == 0u) ? 1u : 0u;
    avr_kick_tx(avr);
}

static void avr_reply2(nyausb_avrisp_t *avr, uint8_t a, uint8_t b)
{
    avr_tx_begin(avr);
    avr_tx_put(avr, a);
    avr_tx_put(avr, b);
    avr_tx_send(avr);
}

static void avr_arm_out(nyausb_avrisp_t *avr)
{
    uint16_t space;
    uint16_t want;
    if (avr->active == 0u || avr->ep_out == NULL || avr->out_busy != 0u) {
        return;
    }
    if (avr->rx_len >= (uint16_t)AVR_BUF) {
        return;
    }
    space = (uint16_t)((uint16_t)AVR_BUF - avr->rx_len);
    want = (space < (uint16_t)AVR_PKT) ? space : (uint16_t)AVR_PKT;
    if (nyausb_ep_read(avr->ep_out, avr->rx_buf + avr->rx_len, want, 0u) == NYAUSB_OK) {
        avr->out_busy = 1u;
    }
}

static void avr_kick_tx(nyausb_avrisp_t *avr)
{
    uint16_t n;
    if (avr->active == 0u || avr->ep_in == NULL || avr->in_busy != 0u) {
        return;
    }
    if (avr->tx_off < avr->tx_len) {
        n = (uint16_t)(avr->tx_len - avr->tx_off);
        if (n > (uint16_t)AVR_PKT) {
            n = (uint16_t)AVR_PKT;
        }
        if (nyausb_ep_write(avr->ep_in, avr->tx_buf + avr->tx_off, n, 0u) == NYAUSB_OK) {
            avr->in_busy = 1u;
            avr->tx_is_zlp = 0u;
            avr->last_in_len = n;
        }
    } else if (avr->tx_zlp != 0u) {
        if (nyausb_ep_write(avr->ep_in, avr->tx_buf, 0u, 0u) == NYAUSB_OK) {
            avr->in_busy = 1u;
            avr->tx_is_zlp = 1u;
            avr->last_in_len = 0u;
            avr->tx_zlp = 0u;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Low-level ISP helpers                                                     */
/* ------------------------------------------------------------------------- */

static uint8_t avr_isp_xfer(nyausb_avrisp_t *avr, uint8_t out)
{
    if (avr->callbacks.transfer == NULL) {
        return 0xFFu;
    }
    return avr->callbacks.transfer(avr->user, out);
}

static void avr_isp_send(nyausb_avrisp_t *avr, uint8_t out)
{
    (void)avr_isp_xfer(avr, out);
}

static void avr_isp_delay(nyausb_avrisp_t *avr, uint16_t ms)
{
    if (ms > 0u && avr->callbacks.delay_ms != NULL) {
        avr->callbacks.delay_ms(avr->user, ms);
    }
}

static uint8_t avr_reset_polarity(const nyausb_avrisp_t *avr)
{
    return avr->params[NYAUSB_AVRISP_PARAM_RESET_POLARITY];
}

static void avr_isp_reset(nyausb_avrisp_t *avr, bool asserted)
{
    if (avr->callbacks.set_reset != NULL) {
        avr->callbacks.set_reset(avr->user, asserted,
                                  avr_reset_polarity(avr));
    }
}

static void avr_isp_enable(nyausb_avrisp_t *avr, bool enabled)
{
    if (avr->callbacks.enable != NULL) {
        avr->callbacks.enable(avr->user, enabled);
    }
}

static void avr_isp_load_extended(nyausb_avrisp_t *avr)
{
    avr_isp_send(avr, LOAD_EXTENDED_ADDRESS_CMD);
    avr_isp_send(avr, 0x00u);
    avr_isp_send(avr, (uint8_t)(avr->address >> 16));
    avr_isp_send(avr, 0x00u);
}

static uint8_t avr_wait_while_busy(nyausb_avrisp_t *avr)
{
    uint32_t i;
    for (i = 0u; i < avr->poll_limit; i++) {
        avr_isp_send(avr, 0xF0u);
        avr_isp_send(avr, 0x00u);
        avr_isp_send(avr, 0x00u);
        if ((avr_isp_xfer(avr, 0x00u) & 0x01u) == 0u) {
            return ST_OK;
        }
    }
    return ST_RDY_BSY_TOUT;
}

static uint8_t avr_wait_prog_complete(nyausb_avrisp_t *avr, uint8_t mode,
                                      uint16_t poll_addr, uint8_t poll_value,
                                      uint8_t delay_ms, uint8_t read_cmd)
{
    uint8_t method = (uint8_t)(mode &
        (uint8_t)(0xFFu ^ (PROG_MODE_PAGED_WRITES_MASK |
                           PROG_MODE_COMMIT_PAGE_MASK)));
    uint32_t i;

    switch (method) {
    case PROG_MODE_WORD_TIMEDELAY_MASK:
    case PROG_MODE_PAGED_TIMEDELAY_MASK:
        avr_isp_delay(avr, delay_ms);
        return ST_OK;
    case PROG_MODE_WORD_VALUE_MASK:
    case PROG_MODE_PAGED_VALUE_MASK:
        for (i = 0u; i < avr->poll_limit; i++) {
            avr_isp_send(avr, read_cmd);
            avr_isp_send(avr, (uint8_t)(poll_addr >> 8));
            avr_isp_send(avr, (uint8_t)(poll_addr & 0xFFu));
            if (avr_isp_xfer(avr, 0x00u) != poll_value) {
                return ST_OK;
            }
        }
        return ST_TOUT;
    case PROG_MODE_WORD_READYBUSY_MASK:
    case PROG_MODE_PAGED_READYBUSY_MASK:
        return avr_wait_while_busy(avr);
    default:
        return ST_OK;
    }
}

/* ------------------------------------------------------------------------- */
/* V2 protocol command handlers                                              */
/* ------------------------------------------------------------------------- */

static void avr_proc_sign_on(nyausb_avrisp_t *avr)
{
    uint16_t i;
    uint16_t n = (uint16_t)(sizeof(avr_programmer_id) - 1u);
    avr_tx_begin(avr);
    avr_tx_put(avr, CMD_SIGN_ON);
    avr_tx_put(avr, ST_OK);
    avr_tx_put(avr, (uint8_t)n);
    for (i = 0u; i < n; i++) {
        avr_tx_put(avr, avr_programmer_id[i]);
    }
    avr_tx_send(avr);
}

static void avr_proc_param(nyausb_avrisp_t *avr, uint8_t cmd,
                           const uint8_t *data, uint16_t len)
{
    const avr_param_desc_t *desc;
    uint8_t id;
    uint8_t value;

    if (cmd == CMD_SET_PARAMETER) {
        if (len < 3u) {
            avr_reply2(avr, cmd, ST_CMD_FAILED);
            return;
        }
        id = data[1];
        value = data[2];
        desc = avr_param_find(id);
        if (desc == NULL || (desc->privs & PRIV_WRITE) == 0u) {
            avr_reply2(avr, cmd, ST_CMD_FAILED);
            return;
        }
        avr->params[desc->index] = value;
        avr_reply2(avr, cmd, ST_OK);
        return;
    }

    if (len < 2u) {
        avr_reply2(avr, cmd, ST_CMD_FAILED);
        return;
    }
    id = data[1];
    desc = avr_param_find(id);
    if (desc == NULL || (desc->privs & PRIV_READ) == 0u) {
        avr_reply2(avr, cmd, ST_CMD_FAILED);
        return;
    }
    avr_tx_begin(avr);
    avr_tx_put(avr, cmd);
    avr_tx_put(avr, ST_OK);
    avr_tx_put(avr, avr->params[desc->index]);
    avr_tx_send(avr);
}

static void avr_proc_enter_prog(nyausb_avrisp_t *avr, const uint8_t *data,
                                uint16_t len)
{
    uint8_t pin_stab;
    uint8_t exec_delay;
    uint8_t synch_loops;
    uint8_t byte_delay;
    uint8_t poll_value;
    uint8_t poll_index;
    const uint8_t *prog_bytes;
    uint8_t resp[4];
    uint8_t status = ST_CMD_FAILED;
    uint32_t loop;
    uint8_t i;

    if (len < 12u) {
        avr_reply2(avr, CMD_ENTER_PROGMODE_ISP, ST_CMD_FAILED);
        return;
    }
    pin_stab = data[2];
    exec_delay = data[3];
    synch_loops = data[4];
    byte_delay = data[5];
    poll_value = data[6];
    poll_index = data[7];
    prog_bytes = &data[8];

    avr->address = 0u;
    avr_isp_delay(avr, exec_delay);
    if (avr->callbacks.set_sck != NULL) {
        avr->callbacks.set_sck(avr->user,
                                avr->params[NYAUSB_AVRISP_PARAM_SCK_DURATION]);
    }
    avr_isp_enable(avr, true);
    avr_isp_reset(avr, true);
    avr_isp_delay(avr, pin_stab);

    for (loop = 0u; loop < (uint32_t)synch_loops; loop++) {
        for (i = 0u; i < 4u; i++) {
            avr_isp_delay(avr, byte_delay);
            resp[i] = avr_isp_xfer(avr, prog_bytes[i]);
        }
        if (poll_index == 0u ||
            (poll_index <= 4u && resp[poll_index - 1u] == poll_value)) {
            status = ST_OK;
            break;
        }
        avr_isp_reset(avr, false);
        avr_isp_delay(avr, pin_stab);
        avr_isp_reset(avr, true);
        avr_isp_delay(avr, pin_stab);
    }
    avr_reply2(avr, CMD_ENTER_PROGMODE_ISP, status);
}

static void avr_proc_leave_prog(nyausb_avrisp_t *avr, const uint8_t *data,
                                uint16_t len)
{
    uint8_t pre_delay = (len >= 2u) ? data[1] : 0u;
    uint8_t post_delay = (len >= 3u) ? data[2] : 0u;
    avr_isp_delay(avr, pre_delay);
    avr_isp_reset(avr, false);
    avr_isp_enable(avr, false);
    avr_isp_delay(avr, post_delay);
    avr_reply2(avr, CMD_LEAVE_PROGMODE_ISP, ST_OK);
}

static void avr_proc_chip_erase(nyausb_avrisp_t *avr, const uint8_t *data,
                                uint16_t len)
{
    uint8_t status;
    uint8_t i;
    if (len < 7u) {
        avr_reply2(avr, CMD_CHIP_ERASE_ISP, ST_CMD_FAILED);
        return;
    }
    for (i = 0u; i < 4u; i++) {
        avr_isp_send(avr, data[3u + i]);
    }
    if (data[2] == 0u) {
        avr_isp_delay(avr, data[1]);
        status = ST_OK;
    } else {
        status = avr_wait_while_busy(avr);
    }
    avr_reply2(avr, CMD_CHIP_ERASE_ISP, status);
}

static void avr_proc_read_fuse(nyausb_avrisp_t *avr, uint8_t cmd,
                               const uint8_t *data, uint16_t len)
{
    uint8_t ret_byte;
    uint8_t resp[4];
    uint8_t i;
    if (len < 6u) {
        avr_reply2(avr, cmd, ST_CMD_FAILED);
        return;
    }
    ret_byte = data[1];
    if (ret_byte < 1u || ret_byte > 4u) {
        avr_reply2(avr, cmd, ST_ILLEGAL_PARAM);
        return;
    }
    for (i = 0u; i < 4u; i++) {
        resp[i] = avr_isp_xfer(avr, data[2u + i]);
    }
    avr_tx_begin(avr);
    avr_tx_put(avr, cmd);
    avr_tx_put(avr, ST_OK);
    avr_tx_put(avr, resp[ret_byte - 1u]);
    avr_tx_put(avr, ST_OK);
    avr_tx_send(avr);
}

static void avr_proc_write_fuse(nyausb_avrisp_t *avr, uint8_t cmd,
                                const uint8_t *data, uint16_t len)
{
    uint8_t i;
    if (len < 5u) {
        avr_reply2(avr, cmd, ST_CMD_FAILED);
        return;
    }
    for (i = 0u; i < 4u; i++) {
        avr_isp_send(avr, data[1u + i]);
    }
    avr_tx_begin(avr);
    avr_tx_put(avr, cmd);
    avr_tx_put(avr, ST_OK);
    avr_tx_put(avr, ST_OK);
    avr_tx_send(avr);
}

static void avr_proc_program_memory(nyausb_avrisp_t *avr, uint8_t cmd,
                                    const uint8_t *data, uint16_t len)
{
    uint16_t count;
    uint8_t prog_mode;
    uint8_t delay_ms;
    uint8_t pcmd[3];
    uint8_t poll_value;
    uint16_t poll_addr = 0u;
    uint16_t page_start;
    uint8_t status = ST_OK;
    uint16_t i;

    if (len < 10u) {
        avr_reply2(avr, cmd, ST_CMD_FAILED);
        return;
    }
    count = avr_be16(&data[1]);
    prog_mode = data[3];
    delay_ms = data[4];
    pcmd[0] = data[5];
    pcmd[1] = data[6];
    pcmd[2] = data[7];
    poll_value = (cmd == CMD_PROGRAM_FLASH_ISP) ? data[8] : data[9];
    if (count > 256u || (uint16_t)(10u + count) > len) {
        avr_reply2(avr, cmd, ST_CMD_FAILED);
        return;
    }
    page_start = (uint16_t)(avr->address & 0xFFFFu);

    for (i = 0u; i < count; i++) {
        uint8_t byte = data[10u + i];
        uint8_t pmode = prog_mode;

        if (avr->must_load_extended != 0u) {
            avr_isp_load_extended(avr);
            avr->must_load_extended = 0u;
        }
        avr_isp_send(avr, pcmd[0]);
        avr_isp_send(avr, (uint8_t)(avr->address >> 8));
        avr_isp_send(avr, (uint8_t)(avr->address & 0xFFu));
        avr_isp_send(avr, byte);

        if (cmd == CMD_PROGRAM_FLASH_ISP) {
            pcmd[0] = (uint8_t)(pcmd[0] ^ HIGH_BYTE_MASK);
        }
        if (poll_addr == 0u && byte != poll_value) {
            if ((i & 1u) != 0u && cmd == CMD_PROGRAM_FLASH_ISP) {
                pcmd[2] = (uint8_t)(pcmd[2] | HIGH_BYTE_MASK);
            } else {
                pcmd[2] = (uint8_t)(pcmd[2] &
                                    (uint8_t)(0xFFu ^ HIGH_BYTE_MASK));
            }
            poll_addr = (uint16_t)(avr->address & 0xFFFFu);
        }
        if ((pmode & PROG_MODE_PAGED_WRITES_MASK) == 0u) {
            if (poll_addr == 0u &&
                (pmode & PROG_MODE_WORD_READYBUSY_MASK) == 0u) {
                pmode = (uint8_t)((pmode &
                    (uint8_t)(0xFFu ^ PROG_MODE_WORD_VALUE_MASK)) |
                    PROG_MODE_WORD_TIMEDELAY_MASK);
            }
            status = avr_wait_prog_complete(avr, pmode, poll_addr, poll_value,
                                            delay_ms, pcmd[2]);
            if (status != ST_OK) {
                break;
            }
            poll_addr = 0u;
        }
        if ((i & 1u) != 0u || cmd == CMD_PROGRAM_EEPROM_ISP) {
            avr->address++;
            if (cmd == CMD_PROGRAM_FLASH_ISP &&
                (avr->address & 0xFFFFu) == 0u) {
                avr->must_load_extended = 1u;
            }
        }
    }

    if ((prog_mode & PROG_MODE_COMMIT_PAGE_MASK) != 0u) {
        uint8_t cmode = prog_mode;
        avr_isp_send(avr, pcmd[1]);
        avr_isp_send(avr, (uint8_t)(page_start >> 8));
        avr_isp_send(avr, (uint8_t)(page_start & 0xFFu));
        avr_isp_send(avr, 0x00u);
        if ((cmode & PROG_MODE_PAGED_VALUE_MASK) != 0u && poll_addr == 0u) {
            cmode = (uint8_t)((cmode &
                (uint8_t)(0xFFu ^ PROG_MODE_PAGED_VALUE_MASK)) |
                PROG_MODE_PAGED_TIMEDELAY_MASK);
        }
        status = avr_wait_prog_complete(avr, cmode, poll_addr, poll_value,
                                        delay_ms, pcmd[2]);
        if (cmd == CMD_PROGRAM_FLASH_ISP &&
            (avr->address & 0xFFFFu) == 0u) {
            avr->must_load_extended = 1u;
        }
    }
    avr_reply2(avr, cmd, status);
}

static void avr_proc_read_memory(nyausb_avrisp_t *avr, uint8_t cmd,
                                 const uint8_t *data, uint16_t len)
{
    uint16_t count;
    uint8_t rcmd;
    uint16_t i;

    if (len < 4u) {
        avr_reply2(avr, cmd, ST_CMD_FAILED);
        return;
    }
    count = avr_be16(&data[1]);
    rcmd = data[3];
    if (count > 256u) {
        avr_reply2(avr, cmd, ST_CMD_FAILED);
        return;
    }
    avr_tx_begin(avr);
    avr_tx_put(avr, cmd);
    avr_tx_put(avr, ST_OK);
    for (i = 0u; i < count; i++) {
        if (avr->must_load_extended != 0u) {
            avr_isp_load_extended(avr);
            avr->must_load_extended = 0u;
        }
        avr_isp_send(avr, rcmd);
        avr_isp_send(avr, (uint8_t)(avr->address >> 8));
        avr_isp_send(avr, (uint8_t)(avr->address & 0xFFu));
        avr_tx_put(avr, avr_isp_xfer(avr, 0x00u));
        if (cmd == CMD_READ_FLASH_ISP) {
            rcmd = (uint8_t)(rcmd ^ HIGH_BYTE_MASK);
        }
        if ((i & 1u) != 0u || cmd == CMD_READ_EEPROM_ISP) {
            avr->address++;
            if (cmd != CMD_READ_EEPROM_ISP &&
                (avr->address & 0xFFFFu) == 0u) {
                avr->must_load_extended = 1u;
            }
        }
    }
    avr_tx_put(avr, ST_OK);
    avr_tx_send(avr);
}

static void avr_proc_spi_multi(nyausb_avrisp_t *avr, const uint8_t *data,
                               uint16_t len)
{
    uint8_t tx_bytes;
    uint8_t rx_bytes;
    uint8_t rx_start;
    uint16_t tx_pos = 0u;
    uint16_t rx_pos;

    if (len < 4u) {
        avr_reply2(avr, CMD_SPI_MULTI, ST_CMD_FAILED);
        return;
    }
    tx_bytes = data[1];
    rx_bytes = data[2];
    rx_start = data[3];
    if ((uint16_t)(4u + tx_bytes) > len) {
        avr_reply2(avr, CMD_SPI_MULTI, ST_CMD_FAILED);
        return;
    }
    while (tx_pos < (uint16_t)rx_start) {
        avr_isp_send(avr, (tx_pos < (uint16_t)tx_bytes) ?
                          data[4u + tx_pos] : 0x00u);
        tx_pos++;
    }
    avr_tx_begin(avr);
    avr_tx_put(avr, CMD_SPI_MULTI);
    avr_tx_put(avr, ST_OK);
    for (rx_pos = 0u; rx_pos < (uint16_t)rx_bytes; rx_pos++) {
        uint8_t byte;
        if (tx_pos < (uint16_t)tx_bytes) {
            byte = avr_isp_xfer(avr, data[4u + tx_pos]);
            tx_pos++;
        } else {
            byte = avr_isp_xfer(avr, 0x00u);
        }
        avr_tx_put(avr, byte);
    }
    avr_tx_put(avr, ST_OK);
    avr_tx_send(avr);
}

static void avr_process(nyausb_avrisp_t *avr, uint16_t len)
{
    const uint8_t *data = avr->rx_buf;
    uint8_t cmd = data[0];

    switch (cmd) {
    case CMD_SIGN_ON:
        avr_proc_sign_on(avr);
        break;
    case CMD_SET_PARAMETER:
    case CMD_GET_PARAMETER:
        avr_proc_param(avr, cmd, data, len);
        break;
    case CMD_LOAD_ADDRESS:
        if (len < 5u) {
            avr_reply2(avr, cmd, ST_CMD_FAILED);
        } else {
            avr->address = avr_be32(&data[1]);
            if ((avr->address & 0x80000000u) != 0u) {
                avr->must_load_extended = 1u;
            }
            avr_reply2(avr, cmd, ST_OK);
        }
        break;
    case CMD_RESET_PROTECTION:
        avr_reply2(avr, cmd, ST_OK);
        break;
    case CMD_ENTER_PROGMODE_ISP:
        avr_proc_enter_prog(avr, data, len);
        break;
    case CMD_LEAVE_PROGMODE_ISP:
        avr_proc_leave_prog(avr, data, len);
        break;
    case CMD_CHIP_ERASE_ISP:
        avr_proc_chip_erase(avr, data, len);
        break;
    case CMD_PROGRAM_FLASH_ISP:
    case CMD_PROGRAM_EEPROM_ISP:
        avr_proc_program_memory(avr, cmd, data, len);
        break;
    case CMD_READ_FLASH_ISP:
    case CMD_READ_EEPROM_ISP:
        avr_proc_read_memory(avr, cmd, data, len);
        break;
    case CMD_READ_FUSE_ISP:
    case CMD_READ_LOCK_ISP:
    case CMD_READ_SIGNATURE_ISP:
    case CMD_READ_OSCCAL_ISP:
        avr_proc_read_fuse(avr, cmd, data, len);
        break;
    case CMD_PROGRAM_FUSE_ISP:
    case CMD_PROGRAM_LOCK_ISP:
        avr_proc_write_fuse(avr, cmd, data, len);
        break;
    case CMD_SPI_MULTI:
        avr_proc_spi_multi(avr, data, len);
        break;
    default:
        avr_reply2(avr, cmd, ST_CMD_UNKNOWN);
        break;
    }
}

/* ------------------------------------------------------------------------- */
/* Input packet framing                                                      */
/* ------------------------------------------------------------------------- */

static bool avr_cmd_known(uint8_t cmd)
{
    switch (cmd) {
    case CMD_SIGN_ON:
    case CMD_SET_PARAMETER:
    case CMD_GET_PARAMETER:
    case CMD_LOAD_ADDRESS:
    case CMD_RESET_PROTECTION:
    case CMD_ENTER_PROGMODE_ISP:
    case CMD_LEAVE_PROGMODE_ISP:
    case CMD_CHIP_ERASE_ISP:
    case CMD_PROGRAM_FLASH_ISP:
    case CMD_READ_FLASH_ISP:
    case CMD_PROGRAM_EEPROM_ISP:
    case CMD_READ_EEPROM_ISP:
    case CMD_PROGRAM_FUSE_ISP:
    case CMD_READ_FUSE_ISP:
    case CMD_PROGRAM_LOCK_ISP:
    case CMD_READ_LOCK_ISP:
    case CMD_READ_SIGNATURE_ISP:
    case CMD_READ_OSCCAL_ISP:
    case CMD_SPI_MULTI:
        return true;
    default:
        return false;
    }
}

static uint16_t avr_expected_len(const uint8_t *p, uint16_t have)
{
    if (have == 0u) {
        return 0u;
    }
    switch (p[0]) {
    case CMD_SIGN_ON:
    case CMD_RESET_PROTECTION:
        return 1u;
    case CMD_SET_PARAMETER:
        return 3u;
    case CMD_GET_PARAMETER:
        return 2u;
    case CMD_LOAD_ADDRESS:
        return 5u;
    case CMD_ENTER_PROGMODE_ISP:
        return 12u;
    case CMD_LEAVE_PROGMODE_ISP:
        return 3u;
    case CMD_CHIP_ERASE_ISP:
        return 7u;
    case CMD_PROGRAM_FLASH_ISP:
    case CMD_PROGRAM_EEPROM_ISP:
        if (have < 3u) {
            return 0u;
        } else {
            uint16_t count = avr_be16(&p[1]);
            return (count <= 256u) ? (uint16_t)(10u + count) : 10u;
        }
    case CMD_READ_FLASH_ISP:
    case CMD_READ_EEPROM_ISP:
        return 4u;
    case CMD_PROGRAM_FUSE_ISP:
    case CMD_PROGRAM_LOCK_ISP:
        return 5u;
    case CMD_READ_FUSE_ISP:
    case CMD_READ_LOCK_ISP:
    case CMD_READ_SIGNATURE_ISP:
    case CMD_READ_OSCCAL_ISP:
        return 6u;
    case CMD_SPI_MULTI:
        if (have < 2u) {
            return 0u;
        }
        return (uint16_t)(4u + p[1]);
    default:
        return 1u;
    }
}

static void avr_start_discard(nyausb_avrisp_t *avr, uint8_t cmd, uint8_t status)
{
    avr->discarding = 1u;
    avr->discard_cmd = cmd;
    avr->discard_status = status;
    avr->rx_len = 0u;
    avr->rx_expected = 0u;
    avr_arm_out(avr);
}

static void avr_handle_out(nyausb_avrisp_t *avr, uint16_t n)
{
    uint8_t cmd;
    uint16_t total;

    if (n == 0u) {
        if (avr->drop_zlp != 0u) {
            avr->drop_zlp = 0u;
        } else if (avr->discarding != 0u) {
            avr->discarding = 0u;
            avr_reply2(avr, avr->discard_cmd, avr->discard_status);
        }
        avr_arm_out(avr);
        return;
    }

    if (avr->discarding != 0u) {
        if (n < (uint16_t)AVR_PKT) {
            avr->discarding = 0u;
            avr_reply2(avr, avr->discard_cmd, avr->discard_status);
        }
        avr_arm_out(avr);
        return;
    }

    /* A non-zero packet after a full-size command means no ZLP was sent. */
    if (avr->drop_zlp != 0u) {
        avr->drop_zlp = 0u;
    }
    if ((uint32_t)avr->rx_len + (uint32_t)n > (uint32_t)AVR_BUF) {
        avr->rx_len = 0u;
        avr->rx_expected = 0u;
        avr_arm_out(avr);
        return;
    }
    avr->rx_len = (uint16_t)(avr->rx_len + n);
    cmd = avr->rx_buf[0];

    if (avr->rx_expected == 0u) {
        if (!avr_cmd_known(cmd)) {
            if (n < (uint16_t)AVR_PKT) {
                avr->rx_len = 0u;
                avr_reply2(avr, cmd, ST_CMD_UNKNOWN);
                avr_arm_out(avr);
            } else {
                avr_start_discard(avr, cmd, ST_CMD_UNKNOWN);
            }
            return;
        }
        if ((cmd == CMD_PROGRAM_FLASH_ISP || cmd == CMD_PROGRAM_EEPROM_ISP) &&
            avr->rx_len >= 3u && avr_be16(&avr->rx_buf[1]) > 256u) {
            if (n < (uint16_t)AVR_PKT) {
                avr->rx_len = 0u;
                avr_reply2(avr, cmd, ST_CMD_FAILED);
                avr_arm_out(avr);
            } else {
                avr_start_discard(avr, cmd, ST_CMD_FAILED);
            }
            return;
        }
        avr->rx_expected = avr_expected_len(avr->rx_buf, avr->rx_len);
    }

    if (avr->rx_expected != 0u && avr->rx_len >= avr->rx_expected) {
        total = avr->rx_expected;
        avr->rx_len = 0u;
        avr->rx_expected = 0u;
        avr->drop_zlp = ((total % (uint16_t)AVR_PKT) == 0u) ? 1u : 0u;
        avr_process(avr, total);
    }
    avr_arm_out(avr);
}

/* ------------------------------------------------------------------------- */
/* Function callbacks and public API                                         */
/* ------------------------------------------------------------------------- */

static nyausb_status_t avr_configured(nyausb_function_t *fn, bool configured)
{
    nyausb_avrisp_t *avr = (nyausb_avrisp_t *)fn->ctx;
    avr->in_busy = 0u;
    avr->out_busy = 0u;
    avr->drop_zlp = 0u;
    avr->discarding = 0u;
    avr->tx_len = 0u;
    avr->tx_off = 0u;
    avr->tx_zlp = 0u;
    avr->tx_is_zlp = 0u;
    avr->last_in_len = 0u;
    avr->rx_len = 0u;
    avr->rx_expected = 0u;
    avr->must_load_extended = 0u;
    avr->address = 0u;
    avr->active = 0u;
    if (!configured) {
        return NYAUSB_OK;
    }
    if (avr->ep_in == NULL || avr->ep_out == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    avr->active = 1u;
    avr_arm_out(avr);
    return NYAUSB_OK;
}

static void avr_ep_complete(nyausb_function_t *fn, nyausb_ep_t *ep,
                            nyausb_status_t status, uint16_t transferred)
{
    nyausb_avrisp_t *avr = (nyausb_avrisp_t *)fn->ctx;
    if (ep == avr->ep_in) {
        avr->in_busy = 0u;
        if (status == NYAUSB_XFER_OK) {
            if (avr->tx_is_zlp == 0u) {
                avr->tx_off = (uint16_t)(avr->tx_off + avr->last_in_len);
            }
        } else {
            avr->tx_off = avr->tx_len;
            avr->tx_zlp = 0u;
        }
        avr->tx_is_zlp = 0u;
        avr_kick_tx(avr);
    } else if (ep == avr->ep_out) {
        avr->out_busy = 0u;
        if (status == NYAUSB_XFER_OK) {
            avr_handle_out(avr, transferred);
        } else if (status != NYAUSB_XFER_STALL) {
            avr_arm_out(avr);
        }
    }
}

static void avr_ep_halt(nyausb_function_t *fn, nyausb_ep_t *ep, bool halted)
{
    nyausb_avrisp_t *avr = (nyausb_avrisp_t *)fn->ctx;
    if (halted) {
        if (ep == avr->ep_in) {
            avr->in_busy = 0u;
            avr->tx_off = avr->tx_len;
            avr->tx_zlp = 0u;
            avr->tx_is_zlp = 0u;
        } else if (ep == avr->ep_out) {
            avr->out_busy = 0u;
            avr->rx_len = 0u;
            avr->rx_expected = 0u;
            avr->drop_zlp = 0u;
            avr->discarding = 0u;
        }
        return;
    }
    if (ep == avr->ep_out) {
        avr_arm_out(avr);
    }
}

static const nyausb_function_ops_t avr_ops = {
    avr_declare, avr_describe, NULL, NULL, avr_configured, NULL,
    avr_ep_complete, avr_ep_halt, NULL, NULL, NULL
};

void nyausb_avrisp_config_defaults(nyausb_avrisp_config_t *config)
{
    if (config == NULL) {
        return;
    }
    memset(config, 0, sizeof(*config));
    config->sw_major = 1u;
    config->sw_minor = 0u;
    config->vtarget = 33u;
    config->sck_duration = 6u;
    config->reset_polarity = 1u;
    config->poll_limit = NYAUSB_AVRISP_DEFAULT_POLL_LIMIT;
}

void nyausb_avrisp_init(nyausb_avrisp_t *avr, void *user,
                        const nyausb_avrisp_config_t *config,
                        const nyausb_avrisp_callbacks_t *callbacks)
{
    if (avr == NULL) {
        return;
    }
    memset(avr, 0, sizeof(*avr));
    avr->function.ops = &avr_ops;
    avr->function.ctx = avr;
    avr->user = user;
    if (config != NULL) {
        avr->config = *config;
    } else {
        nyausb_avrisp_config_defaults(&avr->config);
    }
    if (callbacks != NULL) {
        avr->callbacks = *callbacks;
    }
    avr->poll_limit = (avr->config.poll_limit != 0u) ?
                      avr->config.poll_limit : NYAUSB_AVRISP_DEFAULT_POLL_LIMIT;
    avr->params[NYAUSB_AVRISP_PARAM_BUILD_LOW] = avr->config.build_number_low;
    avr->params[NYAUSB_AVRISP_PARAM_BUILD_HIGH] = avr->config.build_number_high;
    avr->params[NYAUSB_AVRISP_PARAM_HW_VERSION] = avr->config.hw_version;
    avr->params[NYAUSB_AVRISP_PARAM_SW_MAJOR] = avr->config.sw_major;
    avr->params[NYAUSB_AVRISP_PARAM_SW_MINOR] = avr->config.sw_minor;
    avr->params[NYAUSB_AVRISP_PARAM_VTARGET] = avr->config.vtarget;
    avr->params[NYAUSB_AVRISP_PARAM_SCK_DURATION] = avr->config.sck_duration;
    avr->params[NYAUSB_AVRISP_PARAM_RESET_POLARITY] = avr->config.reset_polarity;
    avr->params[NYAUSB_AVRISP_PARAM_STATUS_TGT_CONN] = ST_OK;
    avr->params[NYAUSB_AVRISP_PARAM_DISCHARGE_DELAY] = avr->config.discharge_delay;
}

bool nyausb_avrisp_is_configured(const nyausb_avrisp_t *avr)
{
    return avr != NULL && avr->active != 0u;
}
