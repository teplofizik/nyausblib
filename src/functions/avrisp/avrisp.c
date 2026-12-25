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
#define CMD_XPROG 0x50u
#define CMD_XPROG_SETMODE 0x51u

/* XPROG subcommands / parameters (AVRISP mkII XPROG protocol). */
#define XPROG_CMD_ENTER_PROGMODE 0x01u
#define XPROG_CMD_LEAVE_PROGMODE 0x02u
#define XPROG_CMD_ERASE 0x03u
#define XPROG_CMD_WRITE_MEM 0x04u
#define XPROG_CMD_READ_MEM 0x05u
#define XPROG_CMD_CRC 0x06u
#define XPROG_CMD_SET_PARAM 0x07u

#define XPROG_MODE_PDI 0x00u
#define XPROG_MODE_JTAG 0x01u
#define XPROG_MODE_TPI 0x02u

#define XPROG_MEM_TYPE_APPL 1u
#define XPROG_MEM_TYPE_BOOT 2u
#define XPROG_MEM_TYPE_EEPROM 3u
#define XPROG_MEM_TYPE_FUSE 4u
#define XPROG_MEM_TYPE_LOCKBITS 5u
#define XPROG_MEM_TYPE_USERSIG 6u
#define XPROG_MEM_TYPE_FACTORY_CALIBRATION 7u

#define XPROG_ERASE_CHIP 1u
#define XPROG_ERASE_APP 2u
#define XPROG_ERASE_BOOT 3u
#define XPROG_ERASE_EEPROM 4u
#define XPROG_ERASE_APP_PAGE 5u
#define XPROG_ERASE_BOOT_PAGE 6u
#define XPROG_ERASE_EEPROM_PAGE 7u
#define XPROG_ERASE_USERSIG 8u

#define XPROG_PAGEMODE_WRITE (1u << 1)
#define XPROG_PAGEMODE_ERASE (1u << 0)

#define XPROG_ERR_OK 0u
#define XPROG_ERR_FAILED 1u
#define XPROG_ERR_COLLISION 2u
#define XPROG_ERR_TIMEOUT 3u

#define XPROG_PARAM_NVMBASE 0x01u
#define XPROG_PARAM_EEPPAGESIZE 0x02u
#define XPROG_PARAM_NVMCMD_REG 0x03u
#define XPROG_PARAM_NVMCSR_REG 0x04u
#define XPROG_PARAM_UNKNOWN_1 0x05u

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

/* PDI wire commands / registers (XMEGA). */
#define PDI_CMD_LDS(asz, dsz) \
    (uint8_t)(0x00u | ((asz) << 2) | (dsz))
#define PDI_CMD_LD(pa, dsz) \
    (uint8_t)(0x20u | ((pa) << 2) | (dsz))
#define PDI_CMD_STS(asz, dsz) \
    (uint8_t)(0x40u | ((asz) << 2) | (dsz))
#define PDI_CMD_ST(pa, dsz) \
    (uint8_t)(0x60u | ((pa) << 2) | (dsz))
#define PDI_CMD_LDCS(reg) (uint8_t)(0x80u | ((reg) & 0x0Fu))
#define PDI_CMD_REPEAT(dsz) (uint8_t)(0xA0u | ((dsz) & 0x03u))
#define PDI_CMD_STCS(reg) (uint8_t)(0xC0u | ((reg) & 0x0Fu))
#define PDI_CMD_KEY 0xE0u

#define PDI_REG_STATUS 0x00u
#define PDI_REG_RESET 0x01u
#define PDI_REG_CTRL 0x02u
#define PDI_STATUS_NVM 0x02u
#define PDI_RESET_KEY 0x59u

#define PDI_DATASIZE_1BYTE 0u
#define PDI_DATASIZE_2BYTES 1u
#define PDI_DATASIZE_3BYTES 2u
#define PDI_DATASIZE_4BYTES 3u
#define PDI_POINTER_INDIRECT 0u
#define PDI_POINTER_INDIRECT_PI 1u
#define PDI_POINTER_DIRECT 2u

/* XMEGA NVM controller registers / commands. */
#define XMEGA_NVM_REG_ADDR0 0x00u
#define XMEGA_NVM_REG_DAT0 0x04u
#define XMEGA_NVM_REG_CMD 0x0Au
#define XMEGA_NVM_REG_CTRLA 0x0Bu
#define XMEGA_NVM_REG_STATUS 0x0Fu
#define XMEGA_NVM_BIT_CTRLA_CMDEX 0x01u

#define XMEGA_NVM_CMD_READUSERSIG 0x01u
#define XMEGA_NVM_CMD_READCALIB 0x02u
#define XMEGA_NVM_CMD_READFUSES 0x07u
#define XMEGA_NVM_CMD_CHIPERASE 0x40u
#define XMEGA_NVM_CMD_READNVM 0x43u
#define XMEGA_NVM_CMD_LOADFLASHPAGEBUFF 0x23u
#define XMEGA_NVM_CMD_ERASEFLASHPAGEBUFF 0x26u
#define XMEGA_NVM_CMD_WRITEFLASHPAGE 0x2Eu
#define XMEGA_NVM_CMD_FLASHCRC 0x78u
#define XMEGA_NVM_CMD_ERASEAPPSEC 0x20u
#define XMEGA_NVM_CMD_ERASEAPPSECPAGE 0x22u
#define XMEGA_NVM_CMD_WRITEAPPSECPAGE 0x24u
#define XMEGA_NVM_CMD_APPCRC 0x38u
#define XMEGA_NVM_CMD_ERASEBOOTSEC 0x68u
#define XMEGA_NVM_CMD_ERASEBOOTSECPAGE 0x2Au
#define XMEGA_NVM_CMD_WRITEBOOTSECPAGE 0x2Cu
#define XMEGA_NVM_CMD_BOOTCRC 0x39u
#define XMEGA_NVM_CMD_WRITEUSERSIG 0x1Au
#define XMEGA_NVM_CMD_ERASEUSERSIG 0x18u
#define XMEGA_NVM_CMD_WRITEFUSE 0x4Cu
#define XMEGA_NVM_CMD_WRITELOCK 0x08u
#define XMEGA_NVM_CMD_LOADEEPROMPAGEBUFF 0x33u
#define XMEGA_NVM_CMD_ERASEEEPROMPAGEBUFF 0x36u
#define XMEGA_NVM_CMD_ERASEEEPROM 0x30u
#define XMEGA_NVM_CMD_ERASEEEPROMPAGE 0x32u
#define XMEGA_NVM_CMD_ERASEWRITEEEPROMPAGE 0x35u

static const uint8_t avr_pdi_nvmenable_key[8] = {
    0x12u, 0x89u, 0xABu, 0x45u, 0xCDu, 0xD8u, 0x88u, 0xFFu
};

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

/* ------------------------------------------------------------------------- */
/* XPROG / PDI (XMEGA)                                                       */
/* ------------------------------------------------------------------------- */

static bool avr_pdi_send(nyausb_avrisp_t *avr, uint8_t byte)
{
    if (avr->callbacks.pdi_send == NULL) {
        return false;
    }
    return avr->callbacks.pdi_send(avr->user, byte);
}

static bool avr_pdi_recv(nyausb_avrisp_t *avr, uint8_t *byte)
{
    if (avr->callbacks.pdi_recv == NULL) {
        return false;
    }
    return avr->callbacks.pdi_recv(avr->user, byte);
}

static void avr_pdi_lock(nyausb_avrisp_t *avr)
{
    if (avr->callbacks.pdi_lock != NULL) {
        avr->callbacks.pdi_lock(avr->user);
    }
}

static void avr_pdi_unlock(nyausb_avrisp_t *avr)
{
    if (avr->callbacks.pdi_unlock != NULL) {
        avr->callbacks.pdi_unlock(avr->user);
    }
}

static bool avr_pdi_send_bytes(nyausb_avrisp_t *avr, const uint8_t *data,
                               uint16_t len)
{
    uint16_t i;

    for (i = 0u; i < len; i++) {
        if (!avr_pdi_send(avr, data[i])) {
            return false;
        }
    }
    return true;
}

static bool avr_pdi_send_addr(nyausb_avrisp_t *avr, uint32_t addr)
{
    uint8_t b[4];

    b[0] = (uint8_t)(addr & 0xFFu);
    b[1] = (uint8_t)((addr >> 8) & 0xFFu);
    b[2] = (uint8_t)((addr >> 16) & 0xFFu);
    b[3] = (uint8_t)((addr >> 24) & 0xFFu);
    return avr_pdi_send_bytes(avr, b, 4u);
}

static bool avr_pdi_send_nvm_reg_addr(nyausb_avrisp_t *avr, uint8_t reg)
{
    return avr_pdi_send_addr(avr, avr->xprog_nvm_base | (uint32_t)reg);
}

/* Atmel-ICE uses REPEAT with a 2-byte count (0xA1 lo hi). */
static bool avr_pdi_send_repeat(nyausb_avrisp_t *avr, uint16_t count)
{
    return avr_pdi_send(avr, PDI_CMD_REPEAT(PDI_DATASIZE_2BYTES)) &&
           avr_pdi_send(avr, (uint8_t)(count & 0xFFu)) &&
           avr_pdi_send(avr, (uint8_t)((count >> 8) & 0xFFu));
}

static bool avr_xmega_wait_nvm_busy(nyausb_avrisp_t *avr)
{
    uint32_t i;

    for (i = 0u; i < avr->poll_limit; i++) {
        uint8_t status = 0u;

        if (!avr_pdi_send(avr, PDI_CMD_LDCS(PDI_REG_STATUS)) ||
            !avr_pdi_recv(avr, &status)) {
            return false;
        }
        if ((status & PDI_STATUS_NVM) != 0u) {
            return true;
        }
    }
    return false;
}

static bool avr_xmega_wait_ctrl_busy(nyausb_avrisp_t *avr)
{
    uint32_t i;

    for (i = 0u; i < avr->poll_limit; i++) {
        uint8_t status = 0u;

        if (!avr_pdi_send(avr, PDI_CMD_LDS(PDI_DATASIZE_4BYTES,
                                           PDI_DATASIZE_1BYTE)) ||
            !avr_pdi_send_nvm_reg_addr(avr, XMEGA_NVM_REG_STATUS) ||
            !avr_pdi_recv(avr, &status)) {
            return false;
        }
        if ((status & 0x80u) == 0u) {
            return true;
        }
    }
    return false;
}

static bool avr_xmega_sts_nvm(nyausb_avrisp_t *avr, uint8_t reg,
                              uint8_t value)
{
    if (!avr_pdi_send(avr, PDI_CMD_STS(PDI_DATASIZE_4BYTES,
                                       PDI_DATASIZE_1BYTE)) ||
        !avr_pdi_send_nvm_reg_addr(avr, reg)) {
        return false;
    }
    return avr_pdi_send(avr, value);
}

/* Atmel-ICE prelude before signature/fuse reads: clear NVM.CMD, set
 * NVM.DATA0=0xFF and read both back. */
static bool avr_xmega_prep_nvm(nyausb_avrisp_t *avr)
{
    uint8_t dummy = 0u;

    if (!avr_xmega_sts_nvm(avr, XMEGA_NVM_REG_CMD, 0x00u) ||
        !avr_xmega_sts_nvm(avr, XMEGA_NVM_REG_DAT0, 0xFFu) ||
        !avr_pdi_send(avr, PDI_CMD_LDS(PDI_DATASIZE_4BYTES,
                                       PDI_DATASIZE_1BYTE)) ||
        !avr_pdi_send_nvm_reg_addr(avr, XMEGA_NVM_REG_CMD) ||
        !avr_pdi_recv(avr, &dummy) ||
        !avr_pdi_send(avr, PDI_CMD_LDS(PDI_DATASIZE_4BYTES,
                                       PDI_DATASIZE_1BYTE)) ||
        !avr_pdi_send_nvm_reg_addr(avr, XMEGA_NVM_REG_DAT0) ||
        !avr_pdi_recv(avr, &dummy)) {
        return false;
    }
    return true;
}

static bool avr_xmega_read_ptr(nyausb_avrisp_t *avr, uint32_t addr,
                               uint8_t *buf, uint16_t len)
{
    uint16_t i;

    if (!avr_pdi_send(avr, PDI_CMD_ST(PDI_POINTER_DIRECT,
                                      PDI_DATASIZE_4BYTES)) ||
        !avr_pdi_send_addr(avr, addr)) {
        return false;
    }
    if (len > 1u) {
        if (!avr_pdi_send_repeat(avr, (uint16_t)(len - 1u))) {
            return false;
        }
    }
    if (!avr_pdi_send(avr, PDI_CMD_LD(PDI_POINTER_INDIRECT_PI,
                                      PDI_DATASIZE_1BYTE))) {
        return false;
    }
    for (i = 0u; i < len; i++) {
        if (!avr_pdi_recv(avr, &buf[i])) {
            return false;
        }
    }
    return true;
}

static bool avr_xmega_enable_pdi(nyausb_avrisp_t *avr)
{
    uint8_t i;
    uint8_t tmp = 0u;
    bool ok;

    if (avr->callbacks.pdi_connect == NULL ||
        avr->callbacks.pdi_send == NULL ||
        avr->callbacks.pdi_recv == NULL) {
        return false;
    }
    avr_pdi_lock(avr);
    avr->callbacks.pdi_connect(avr->user);
    /* Match Atmel-ICE initialization: CTRL=0xC6, STATUS=0xFD, RESET key,
     * NVM activation key. */
    ok = avr_pdi_send(avr, PDI_CMD_STCS(PDI_REG_CTRL)) &&
         avr_pdi_send(avr, 0xC6u) &&
         avr_pdi_send(avr, PDI_CMD_LDCS(PDI_REG_CTRL)) &&
         avr_pdi_recv(avr, &tmp) &&
         avr_pdi_send(avr, PDI_CMD_STCS(PDI_REG_STATUS)) &&
         avr_pdi_send(avr, 0xFDu) &&
         avr_pdi_send(avr, PDI_CMD_LDCS(PDI_REG_STATUS)) &&
         avr_pdi_recv(avr, &tmp) &&
         avr_pdi_send(avr, PDI_CMD_STCS(PDI_REG_RESET)) &&
         avr_pdi_send(avr, PDI_RESET_KEY) &&
         avr_pdi_send(avr, PDI_CMD_KEY);
    if (ok) {
        for (i = 8u; i > 0u; i--) {
            if (!avr_pdi_send(avr, avr_pdi_nvmenable_key[i - 1u])) {
                ok = false;
                break;
            }
        }
    }
    if (ok) {
        ok = avr_xmega_wait_nvm_busy(avr);
    }
    avr_pdi_unlock(avr);
    return ok;
}

static void avr_xmega_disable_pdi(nyausb_avrisp_t *avr)
{
    uint8_t timeout = 20u;

    avr_pdi_lock(avr);
    (void)avr_xmega_wait_nvm_busy(avr);
    do {
        uint8_t value = 1u;

        if (!avr_pdi_send(avr, PDI_CMD_STCS(PDI_REG_RESET)) ||
            !avr_pdi_send(avr, 0x00u) ||
            !avr_pdi_send(avr, PDI_CMD_LDCS(PDI_REG_RESET)) ||
            !avr_pdi_recv(avr, &value)) {
            break;
        }
        if (value == 0x00u) {
            break;
        }
    } while (--timeout != 0u);
    if (avr->callbacks.pdi_disconnect != NULL) {
        avr->callbacks.pdi_disconnect(avr->user);
    }
    avr_pdi_unlock(avr);
}

static bool avr_xmega_read_memory(nyausb_avrisp_t *avr, uint8_t memtype,
                                  uint32_t addr, uint8_t *buf, uint16_t len)
{
    uint8_t nvm_cmd = 0u;
    bool use_cmd = false;
    bool ok;

    if (memtype == XPROG_MEM_TYPE_FUSE) {
        nvm_cmd = XMEGA_NVM_CMD_READFUSES;
        use_cmd = true;
        if (addr < 0x00800000u) {
            addr = 0x008F0020u + (addr & 0xFFu);
        }
    } else if (memtype == XPROG_MEM_TYPE_LOCKBITS) {
        nvm_cmd = XMEGA_NVM_CMD_READFUSES;
        use_cmd = true;
        if (addr < 0x00800000u) {
            addr = 0x008F0027u + (addr & 0xFFu);
        }
    } else if (memtype == XPROG_MEM_TYPE_USERSIG) {
        nvm_cmd = XMEGA_NVM_CMD_READUSERSIG;
        use_cmd = true;
        if (addr < 0x00800000u) {
            addr = 0x00850000u + addr;
        }
    } else if (memtype == XPROG_MEM_TYPE_FACTORY_CALIBRATION) {
        nvm_cmd = XMEGA_NVM_CMD_READCALIB;
        use_cmd = true;
        if (addr < 0x01000000u) {
            addr = 0x01000000u + addr;
        }
    } else if (addr >= 0x008F0020u && addr < 0x008F0028u) {
        nvm_cmd = XMEGA_NVM_CMD_READFUSES;
        use_cmd = true;
    } else if ((memtype == XPROG_MEM_TYPE_APPL ||
                memtype == XPROG_MEM_TYPE_BOOT ||
                memtype == XPROG_MEM_TYPE_EEPROM) &&
               addr < 0x01000000u) {
        /* Flash/EEPROM are read through the NVM READ_NVM command; the
         * signature row (0x01000090) is read directly without a command. */
        nvm_cmd = XMEGA_NVM_CMD_READNVM;
        use_cmd = true;
    }
    avr_pdi_lock(avr);
    ok = avr_xmega_prep_nvm(avr);
    if (ok && use_cmd) {
        ok = avr_xmega_sts_nvm(avr, XMEGA_NVM_REG_CMD, nvm_cmd);
    }
    if (ok) {
        ok = avr_xmega_read_ptr(avr, addr, buf, len);
    }
    avr_pdi_unlock(avr);
    return ok;
}

static bool avr_xmega_write_byte(nyausb_avrisp_t *avr, uint8_t cmd,
                                 uint32_t addr, uint8_t value)
{
    if (!avr_xmega_wait_ctrl_busy(avr) ||
        !avr_xmega_sts_nvm(avr, XMEGA_NVM_REG_CMD, cmd) ||
        !avr_pdi_send(avr, PDI_CMD_STS(PDI_DATASIZE_4BYTES,
                                       PDI_DATASIZE_1BYTE)) ||
        !avr_pdi_send_addr(avr, addr)) {
        return false;
    }
    return avr_pdi_send(avr, value);
}

static bool avr_xmega_write_page(nyausb_avrisp_t *avr, uint8_t write_buff,
                                 uint8_t erase_buff, uint8_t write_page,
                                 uint8_t page_mode, uint32_t addr,
                                 const uint8_t *data, uint16_t len)
{
    uint16_t i;

    if ((page_mode & XPROG_PAGEMODE_ERASE) != 0u) {
        if (!avr_xmega_wait_ctrl_busy(avr) ||
            !avr_xmega_sts_nvm(avr, XMEGA_NVM_REG_CMD, erase_buff) ||
            !avr_xmega_sts_nvm(avr, XMEGA_NVM_REG_CTRLA,
                               XMEGA_NVM_BIT_CTRLA_CMDEX)) {
            return false;
        }
    }
    if (len > 0u) {
        if (!avr_xmega_wait_ctrl_busy(avr) ||
            !avr_xmega_sts_nvm(avr, XMEGA_NVM_REG_CMD, write_buff) ||
            !avr_pdi_send(avr, PDI_CMD_ST(PDI_POINTER_DIRECT,
                                          PDI_DATASIZE_4BYTES)) ||
            !avr_pdi_send_addr(avr, addr) ||
            !avr_pdi_send_repeat(avr, (uint16_t)(len - 1u)) ||
            !avr_pdi_send(avr, PDI_CMD_ST(PDI_POINTER_INDIRECT_PI,
                                          PDI_DATASIZE_1BYTE))) {
            return false;
        }
        for (i = 0u; i < len; i++) {
            if (!avr_pdi_send(avr, data[i])) {
                return false;
            }
        }
    }
    if ((page_mode & XPROG_PAGEMODE_WRITE) != 0u) {
        if (!avr_xmega_wait_ctrl_busy(avr) ||
            !avr_xmega_sts_nvm(avr, XMEGA_NVM_REG_CMD, write_page) ||
            !avr_pdi_send(avr, PDI_CMD_STS(PDI_DATASIZE_4BYTES,
                                           PDI_DATASIZE_1BYTE)) ||
            !avr_pdi_send_addr(avr, addr) ||
            !avr_pdi_send(avr, 0x00u)) {
            return false;
        }
    }
    return true;
}

static bool avr_xmega_erase(nyausb_avrisp_t *avr, uint8_t cmd,
                            uint32_t addr)
{
    uint16_t i;

    if (!avr_xmega_wait_ctrl_busy(avr)) {
        return false;
    }
    if (cmd == XMEGA_NVM_CMD_CHIPERASE) {
        if (!avr_xmega_sts_nvm(avr, XMEGA_NVM_REG_CMD, cmd) ||
            !avr_xmega_sts_nvm(avr, XMEGA_NVM_REG_CTRLA,
                               XMEGA_NVM_BIT_CTRLA_CMDEX)) {
            return false;
        }
    } else if (cmd == XMEGA_NVM_CMD_ERASEEEPROM) {
        if (avr->xprog_eeprom_page_size == 0u) {
            return false;
        }
        if (!avr_xmega_sts_nvm(avr, XMEGA_NVM_REG_CMD,
                               XMEGA_NVM_CMD_ERASEEEPROMPAGEBUFF) ||
            !avr_xmega_sts_nvm(avr, XMEGA_NVM_REG_CTRLA,
                               XMEGA_NVM_BIT_CTRLA_CMDEX) ||
            !avr_xmega_wait_ctrl_busy(avr) ||
            !avr_xmega_sts_nvm(avr, XMEGA_NVM_REG_CMD,
                               XMEGA_NVM_CMD_LOADEEPROMPAGEBUFF) ||
            !avr_pdi_send(avr, PDI_CMD_ST(PDI_POINTER_DIRECT,
                                          PDI_DATASIZE_4BYTES)) ||
            !avr_pdi_send_addr(avr, addr) ||
            !avr_pdi_send_repeat(avr,
                                 (uint16_t)(avr->xprog_eeprom_page_size - 1u)) ||
            !avr_pdi_send(avr, PDI_CMD_ST(PDI_POINTER_INDIRECT_PI,
                                          PDI_DATASIZE_1BYTE))) {
            return false;
        }
        for (i = 0u; i < avr->xprog_eeprom_page_size; i++) {
            if (!avr_pdi_send(avr, 0x00u)) {
                return false;
            }
        }
        if (!avr_xmega_sts_nvm(avr, XMEGA_NVM_REG_CMD, cmd) ||
            !avr_xmega_sts_nvm(avr, XMEGA_NVM_REG_CTRLA,
                               XMEGA_NVM_BIT_CTRLA_CMDEX)) {
            return false;
        }
    } else {
        if (!avr_xmega_sts_nvm(avr, XMEGA_NVM_REG_CMD, cmd) ||
            !avr_pdi_send(avr, PDI_CMD_STS(PDI_DATASIZE_4BYTES,
                                           PDI_DATASIZE_1BYTE)) ||
            !avr_pdi_send_addr(avr, addr) ||
            !avr_pdi_send(avr, 0x00u)) {
            return false;
        }
    }
    return avr_xmega_wait_nvm_busy(avr);
}

static bool avr_xmega_get_crc(nyausb_avrisp_t *avr, uint8_t cmd,
                              uint8_t crc[3])
{
    uint8_t i;

    if (!avr_xmega_wait_ctrl_busy(avr) ||
        !avr_xmega_sts_nvm(avr, XMEGA_NVM_REG_CMD, cmd) ||
        !avr_xmega_sts_nvm(avr, XMEGA_NVM_REG_CTRLA,
                           XMEGA_NVM_BIT_CTRLA_CMDEX) ||
        !avr_xmega_wait_nvm_busy(avr) ||
        !avr_xmega_wait_ctrl_busy(avr) ||
        !avr_pdi_send(avr, PDI_CMD_ST(PDI_POINTER_DIRECT,
                                      PDI_DATASIZE_4BYTES)) ||
        !avr_pdi_send_nvm_reg_addr(avr, XMEGA_NVM_REG_DAT0) ||
        !avr_pdi_send_repeat(avr, 2u) ||
        !avr_pdi_send(avr, PDI_CMD_LD(PDI_POINTER_INDIRECT_PI,
                                      PDI_DATASIZE_1BYTE))) {
        return false;
    }
    for (i = 0u; i < 3u; i++) {
        if (!avr_pdi_recv(avr, &crc[i])) {
            return false;
        }
    }
    return true;
}

static void avr_proc_xprog_setmode(nyausb_avrisp_t *avr,
                                   const uint8_t *data, uint16_t len)
{
    uint8_t status = ST_CMD_FAILED;

    if (len >= 2u && data[1] != XPROG_MODE_JTAG) {
        avr->xprog_mode = data[1];
        status = ST_OK;
    }
    avr_reply2(avr, CMD_XPROG_SETMODE, status);
}

static void avr_proc_xprog(nyausb_avrisp_t *avr, const uint8_t *data,
                           uint16_t len)
{
    uint8_t xcmd;
    uint8_t status = XPROG_ERR_FAILED;

    if (len < 2u) {
        avr_tx_begin(avr);
        avr_tx_put(avr, CMD_XPROG);
        avr_tx_put(avr, XPROG_ERR_FAILED);
        avr_tx_put(avr, XPROG_ERR_FAILED);
        avr_tx_send(avr);
        return;
    }
    xcmd = data[1];

    switch (xcmd) {
    case XPROG_CMD_ENTER_PROGMODE:
        status = XPROG_ERR_FAILED;
        if (avr->xprog_mode == XPROG_MODE_PDI) {
            if (avr_xmega_enable_pdi(avr)) {
                avr->xprog_active = 1u;
                status = XPROG_ERR_OK;
            }
        }
        avr_tx_begin(avr);
        avr_tx_put(avr, CMD_XPROG);
        avr_tx_put(avr, xcmd);
        avr_tx_put(avr, status);
        avr_tx_send(avr);
        break;

    case XPROG_CMD_LEAVE_PROGMODE:
        status = XPROG_ERR_OK;
        if (avr->xprog_mode == XPROG_MODE_PDI) {
            avr_xmega_disable_pdi(avr);
            avr->xprog_active = 0u;
        } else {
            status = XPROG_ERR_FAILED;
        }
        avr_tx_begin(avr);
        avr_tx_put(avr, CMD_XPROG);
        avr_tx_put(avr, xcmd);
        avr_tx_put(avr, status);
        avr_tx_send(avr);
        break;

    case XPROG_CMD_ERASE:
        if (len >= 7u && avr->xprog_mode == XPROG_MODE_PDI) {
            uint8_t memtype = data[2];
            uint32_t addr = avr_be32(&data[3]);
            uint8_t erase_cmd;

            switch (memtype) {
            case XPROG_ERASE_CHIP:
                erase_cmd = XMEGA_NVM_CMD_CHIPERASE;
                break;
            case XPROG_ERASE_APP:
                erase_cmd = XMEGA_NVM_CMD_ERASEAPPSEC;
                break;
            case XPROG_ERASE_BOOT:
                erase_cmd = XMEGA_NVM_CMD_ERASEBOOTSEC;
                break;
            case XPROG_ERASE_EEPROM:
                erase_cmd = XMEGA_NVM_CMD_ERASEEEPROM;
                break;
            case XPROG_ERASE_APP_PAGE:
                erase_cmd = XMEGA_NVM_CMD_ERASEAPPSECPAGE;
                break;
            case XPROG_ERASE_BOOT_PAGE:
                erase_cmd = XMEGA_NVM_CMD_ERASEBOOTSECPAGE;
                break;
            case XPROG_ERASE_EEPROM_PAGE:
                erase_cmd = XMEGA_NVM_CMD_ERASEEEPROMPAGE;
                break;
            case XPROG_ERASE_USERSIG:
                erase_cmd = XMEGA_NVM_CMD_ERASEUSERSIG;
                break;
            default:
                erase_cmd = 0x00u;
                break;
            }
            status = avr_xmega_erase(avr, erase_cmd, addr) ?
                     XPROG_ERR_OK : XPROG_ERR_TIMEOUT;
        }
        avr_tx_begin(avr);
        avr_tx_put(avr, CMD_XPROG);
        avr_tx_put(avr, xcmd);
        avr_tx_put(avr, status);
        avr_tx_send(avr);
        break;

    case XPROG_CMD_WRITE_MEM:
        if (len >= 10u && avr->xprog_mode == XPROG_MODE_PDI) {
            uint8_t memtype = data[2];
            uint8_t page_mode = data[3];
            uint32_t addr = avr_be32(&data[4]);
            uint16_t size = avr_be16(&data[8]);
            uint8_t write_cmd = XMEGA_NVM_CMD_WRITEFLASHPAGE;
            uint8_t buff_cmd = XMEGA_NVM_CMD_LOADFLASHPAGEBUFF;
            uint8_t erase_cmd = XMEGA_NVM_CMD_ERASEFLASHPAGEBUFF;
            bool paged = true;
            bool ok;

            if ((uint32_t)size > 256u || (uint32_t)len < 10u + size) {
                status = XPROG_ERR_FAILED;
            } else {
                switch (memtype) {
                case XPROG_MEM_TYPE_APPL:
                    write_cmd = XMEGA_NVM_CMD_WRITEAPPSECPAGE;
                    break;
                case XPROG_MEM_TYPE_BOOT:
                    write_cmd = XMEGA_NVM_CMD_WRITEBOOTSECPAGE;
                    break;
                case XPROG_MEM_TYPE_EEPROM:
                    write_cmd = XMEGA_NVM_CMD_ERASEWRITEEEPROMPAGE;
                    buff_cmd = XMEGA_NVM_CMD_LOADEEPROMPAGEBUFF;
                    erase_cmd = XMEGA_NVM_CMD_ERASEEEPROMPAGEBUFF;
                    break;
                case XPROG_MEM_TYPE_USERSIG:
                    write_cmd = XMEGA_NVM_CMD_WRITEUSERSIG;
                    break;
                case XPROG_MEM_TYPE_FUSE:
                    write_cmd = XMEGA_NVM_CMD_WRITEFUSE;
                    paged = false;
                    break;
                case XPROG_MEM_TYPE_LOCKBITS:
                    write_cmd = XMEGA_NVM_CMD_WRITELOCK;
                    paged = false;
                    break;
                default:
                    break;
                }
                if (paged) {
                    ok = avr_xmega_write_page(avr, buff_cmd, erase_cmd,
                                              write_cmd, page_mode, addr,
                                              &data[10], size);
                } else if (size > 0u) {
                    ok = avr_xmega_write_byte(avr, write_cmd, addr, data[10]);
                } else {
                    ok = false;
                }
                status = ok ? XPROG_ERR_OK : XPROG_ERR_TIMEOUT;
            }
        }
        avr_tx_begin(avr);
        avr_tx_put(avr, CMD_XPROG);
        avr_tx_put(avr, xcmd);
        avr_tx_put(avr, status);
        avr_tx_send(avr);
        break;

    case XPROG_CMD_READ_MEM:
        if (len >= 9u && avr->xprog_mode == XPROG_MODE_PDI) {
            uint8_t memtype = data[2];
            uint32_t addr = avr_be32(&data[3]);
            uint16_t size = avr_be16(&data[7]);

            if (size <= 256u) {
                avr_tx_begin(avr);
                avr_tx_put(avr, CMD_XPROG);
                avr_tx_put(avr, xcmd);
                avr_tx_put(avr, XPROG_ERR_OK);
                if (avr_xmega_read_memory(avr, memtype, addr,
                                          &avr->tx_buf[avr->tx_len], size)) {
                    avr->tx_len = (uint16_t)(avr->tx_len + size);
                } else {
                    avr->tx_buf[2] = XPROG_ERR_TIMEOUT;
                }
                avr_tx_send(avr);
                return;
            }
        }
        avr_tx_begin(avr);
        avr_tx_put(avr, CMD_XPROG);
        avr_tx_put(avr, xcmd);
        avr_tx_put(avr, XPROG_ERR_FAILED);
        avr_tx_send(avr);
        break;

    case XPROG_CMD_CRC:
        if (len >= 3u && avr->xprog_mode == XPROG_MODE_PDI) {
            uint8_t crc_cmd;
            uint8_t crc[3] = { 0u, 0u, 0u };

            switch (data[2]) {
            case 1u: /* APP CRC */
                crc_cmd = XMEGA_NVM_CMD_APPCRC;
                break;
            case 2u: /* BOOT CRC */
                crc_cmd = XMEGA_NVM_CMD_BOOTCRC;
                break;
            default:
                crc_cmd = XMEGA_NVM_CMD_FLASHCRC;
                break;
            }
            avr_tx_begin(avr);
            avr_tx_put(avr, CMD_XPROG);
            avr_tx_put(avr, xcmd);
            if (avr_xmega_get_crc(avr, crc_cmd, crc)) {
                avr_tx_put(avr, XPROG_ERR_OK);
                avr_tx_put(avr, crc[2]);
                avr_tx_put(avr, crc[0]);
                avr_tx_put(avr, crc[1]);
            } else {
                avr_tx_put(avr, XPROG_ERR_TIMEOUT);
            }
            avr_tx_send(avr);
            return;
        }
        status = XPROG_ERR_FAILED;
        avr_tx_begin(avr);
        avr_tx_put(avr, CMD_XPROG);
        avr_tx_put(avr, xcmd);
        avr_tx_put(avr, status);
        avr_tx_send(avr);
        break;

    case XPROG_CMD_SET_PARAM:
        status = XPROG_ERR_FAILED;
        if (len >= 3u) {
            switch (data[2]) {
            case XPROG_PARAM_NVMBASE:
                if (len >= 7u) {
                    avr->xprog_nvm_base = avr_be32(&data[3]);
                    status = XPROG_ERR_OK;
                }
                break;
            case XPROG_PARAM_EEPPAGESIZE:
                if (len >= 5u) {
                    avr->xprog_eeprom_page_size = avr_be16(&data[3]);
                    status = XPROG_ERR_OK;
                }
                break;
            case XPROG_PARAM_NVMCMD_REG:
                if (len >= 4u) {
                    avr->xprog_nvmcmd_reg = data[3];
                    status = XPROG_ERR_OK;
                }
                break;
            case XPROG_PARAM_NVMCSR_REG:
                if (len >= 4u) {
                    avr->xprog_nvmcsr_reg = data[3];
                    status = XPROG_ERR_OK;
                }
                break;
            case XPROG_PARAM_UNKNOWN_1:
                if (len >= 5u) {
                    status = XPROG_ERR_OK;
                }
                break;
            default:
                break;
            }
        }
        avr_tx_begin(avr);
        avr_tx_put(avr, CMD_XPROG);
        avr_tx_put(avr, xcmd);
        avr_tx_put(avr, status);
        avr_tx_send(avr);
        break;

    default:
        avr_tx_begin(avr);
        avr_tx_put(avr, CMD_XPROG);
        avr_tx_put(avr, xcmd);
        avr_tx_put(avr, XPROG_ERR_FAILED);
        avr_tx_send(avr);
        break;
    }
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
    case CMD_XPROG_SETMODE:
        avr_proc_xprog_setmode(avr, data, len);
        break;
    case CMD_XPROG:
        avr_proc_xprog(avr, data, len);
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
    case CMD_XPROG:
    case CMD_XPROG_SETMODE:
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
    case CMD_XPROG_SETMODE:
        return 2u;
    case CMD_XPROG:
        if (have < 2u) {
            return 0u;
        }
        switch (p[1]) {
        case XPROG_CMD_ENTER_PROGMODE:
        case XPROG_CMD_LEAVE_PROGMODE:
            return 2u;
        case XPROG_CMD_ERASE:
            return 7u;
        case XPROG_CMD_WRITE_MEM:
            if (have < 10u) {
                return 0u;
            } else {
                uint16_t size = avr_be16(&p[8]);
                return (size <= 256u) ? (uint16_t)(10u + size) : 10u;
            }
        case XPROG_CMD_READ_MEM:
            return 9u;
        case XPROG_CMD_CRC:
            return 3u;
        case XPROG_CMD_SET_PARAM:
            if (have < 3u) {
                return 0u;
            }
            switch (p[2]) {
            case XPROG_PARAM_NVMBASE:
                return 7u;
            case XPROG_PARAM_EEPPAGESIZE:
                return 5u;
            case XPROG_PARAM_NVMCMD_REG:
            case XPROG_PARAM_NVMCSR_REG:
                return 4u;
            case XPROG_PARAM_UNKNOWN_1:
                return 5u;
            default:
                return 3u;
            }
        default:
            return 2u;
        }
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
        if (avr->xprog_active != 0u) {
            if (avr->callbacks.pdi_disconnect != NULL) {
                avr->callbacks.pdi_disconnect(avr->user);
            }
            avr->xprog_active = 0u;
        }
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
    avr->xprog_mode = XPROG_MODE_PDI;
    avr->xprog_active = 0u;
    avr->xprog_nvm_base = 0x010001C0u;
    avr->xprog_eeprom_page_size = 32u;
    avr->xprog_nvmcmd_reg = 0x33u;
    avr->xprog_nvmcsr_reg = 0x32u;
}

bool nyausb_avrisp_is_configured(const nyausb_avrisp_t *avr)
{
    return avr != NULL && avr->active != 0u;
}
