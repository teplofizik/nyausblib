/* nyausb - USBasp / TPI AVR programmer function (vendor control requests). */
#include <stddef.h>
#include <string.h>

#include "nyausb/usbasp.h"

/* USBasp function identifiers (bRequest). */
#define USBASP_FUNC_CONNECT 1u
#define USBASP_FUNC_DISCONNECT 2u
#define USBASP_FUNC_TRANSMIT 3u
#define USBASP_FUNC_READFLASH 4u
#define USBASP_FUNC_ENABLEPROG 5u
#define USBASP_FUNC_WRITEFLASH 6u
#define USBASP_FUNC_READEEPROM 7u
#define USBASP_FUNC_WRITEEEPROM 8u
#define USBASP_FUNC_SETLONGADDRESS 9u
#define USBASP_FUNC_SETISPSCK 10u
#define USBASP_FUNC_TPI_CONNECT 11u
#define USBASP_FUNC_TPI_DISCONNECT 12u
#define USBASP_FUNC_TPI_RAWREAD 13u
#define USBASP_FUNC_TPI_RAWWRITE 14u
#define USBASP_FUNC_TPI_READBLOCK 15u
#define USBASP_FUNC_TPI_WRITEBLOCK 16u
#define USBASP_FUNC_GETCAPABILITIES 127u

#define USBASP_BLOCKFLAG_FIRST 1u
#define USBASP_BLOCKFLAG_LAST 2u

/* AVR ISP low-level commands. */
#define ISP_CMD_READ_FLASH_LOW 0x20u
#define ISP_CMD_LOAD_PAGE_LOW 0x40u
#define ISP_CMD_WRITE_PAGE 0x4Cu
#define ISP_CMD_LOAD_EXT_ADDR 0x4Du
#define ISP_CMD_READ_EEPROM 0xA0u
#define ISP_CMD_WRITE_EEPROM 0xC0u
#define ISP_CMD_PROG_ENABLE_1 0xACu
#define ISP_CMD_PROG_ENABLE_2 0x53u
#define ISP_HIGH_BYTE_MASK 0x08u

/* TPI instructions / registers (ATtiny TPI). */
#define TPI_OP_SLD 0x20u
#define TPI_OP_SLD_INC 0x24u
#define TPI_OP_SST 0x60u
#define TPI_OP_SST_INC 0x64u
#define TPI_OP_SSTPR(a) (uint8_t)(0x68u | ((a) & 0x01u))
#define TPI_OP_SIN(a) \
    (uint8_t)(0x10u | (((a) << 1) & 0x60u) | ((a) & 0x0Fu))
#define TPI_OP_SOUT(a) \
    (uint8_t)(0x90u | (((a) << 1) & 0x60u) | ((a) & 0x0Fu))
#define TPI_OP_SLDCS(a) (uint8_t)(0x80u | ((a) & 0x0Fu))
#define TPI_OP_SSTCS(a) (uint8_t)(0xC0u | ((a) & 0x0Fu))
#define TPISR 0x00u
#define NVMCSR 0x32u
#define NVMCMD 0x33u
#define NVMCSR_BSY 0x80u
#define NVMCMD_WORD_WRITE 0x1Du

/* Microsoft OS 1.0 (WCID) descriptors: WinUSB compatible ID. */
#define USBASP_MS_OS_VENDOR_CODE 0x5Du

static const uint8_t usbasp_os_string[] = {
    18u, 0x03u,
    'M', 0u, 'S', 0u, 'F', 0u, 'T', 0u, '1', 0u, '0', 0u, '0', 0u,
    USBASP_MS_OS_VENDOR_CODE, 0x00u
};

static const uint8_t usbasp_os_compat_id[] = {
    0x28u, 0x00u, 0x00u, 0x00u, /* dwLength = 40 */
    0x00u, 0x01u,               /* bcdVersion 1.00 */
    0x04u, 0x00u,               /* wIndex */
    0x01u,                      /* bCount */
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u,                      /* bFirstInterfaceNumber */
    0x01u,                      /* bReserved1 */
    'W', 'I', 'N', 'U', 'S', 'B', 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u
};

static bool usbasp_in(const nyausb_control_t *ctl)
{
    return (ctl->setup.bmRequestType & NYAUSB_REQ_DIR_MASK) != 0u;
}

static void usbasp_delay_ms(nyausb_usbasp_t *u, uint16_t ms)
{
    if (ms > 0u && u->callbacks.delay_ms != NULL) {
        u->callbacks.delay_ms(u->user, ms);
    }
}

static uint8_t usbasp_isp_xfer(nyausb_usbasp_t *u, uint8_t out)
{
    if (u->callbacks.isp_transfer == NULL) {
        return 0xFFu;
    }
    return u->callbacks.isp_transfer(u->user, out);
}

static void usbasp_isp_send(nyausb_usbasp_t *u, uint8_t out)
{
    (void)usbasp_isp_xfer(u, out);
}

static void usbasp_isp_enable(nyausb_usbasp_t *u, bool enabled)
{
    if (u->callbacks.isp_enable != NULL) {
        u->callbacks.isp_enable(u->user, enabled);
    }
}

static void usbasp_isp_reset(nyausb_usbasp_t *u, bool asserted)
{
    if (u->callbacks.isp_set_reset != NULL) {
        u->callbacks.isp_set_reset(u->user, asserted);
    }
}

static void usbasp_isp_set_sck(nyausb_usbasp_t *u, uint8_t option)
{
    if (u->callbacks.isp_set_sck != NULL) {
        u->callbacks.isp_set_sck(u->user, option);
    }
}

/* ------------------------------------------------------------------------- */
/* AVR ISP target operations                                                 */
/* ------------------------------------------------------------------------- */

static void usbasp_isp_update_extended(nyausb_usbasp_t *u, uint32_t address)
{
    uint8_t hi = (uint8_t)(address >> 17);

    if (u->hiaddr != hi) {
        u->hiaddr = hi;
        usbasp_isp_send(u, ISP_CMD_LOAD_EXT_ADDR);
        usbasp_isp_send(u, 0x00u);
        usbasp_isp_send(u, hi);
        usbasp_isp_send(u, 0x00u);
    }
}

static uint8_t usbasp_isp_read_flash(nyausb_usbasp_t *u, uint32_t address)
{
    uint8_t cmd = (uint8_t)(ISP_CMD_READ_FLASH_LOW |
                            ((address & 1u) ? ISP_HIGH_BYTE_MASK : 0u));

    usbasp_isp_update_extended(u, address);
    usbasp_isp_send(u, cmd);
    usbasp_isp_send(u, (uint8_t)(address >> 9));
    usbasp_isp_send(u, (uint8_t)(address >> 1));
    return usbasp_isp_xfer(u, 0x00u);
}

static void usbasp_isp_load_flash(nyausb_usbasp_t *u, uint32_t address,
                                  uint8_t value)
{
    uint8_t cmd = (uint8_t)(ISP_CMD_LOAD_PAGE_LOW |
                            ((address & 1u) ? ISP_HIGH_BYTE_MASK : 0u));

    usbasp_isp_update_extended(u, address);
    usbasp_isp_send(u, cmd);
    usbasp_isp_send(u, (uint8_t)(address >> 9));
    usbasp_isp_send(u, (uint8_t)(address >> 1));
    usbasp_isp_send(u, value);
}

static void usbasp_isp_commit_page(nyausb_usbasp_t *u, uint32_t address)
{
    usbasp_isp_update_extended(u, address);
    usbasp_isp_send(u, ISP_CMD_WRITE_PAGE);
    usbasp_isp_send(u, (uint8_t)(address >> 9));
    usbasp_isp_send(u, (uint8_t)(address >> 1));
    usbasp_isp_send(u, 0x00u);
    usbasp_delay_ms(u, 5u);
}

static uint8_t usbasp_isp_read_eeprom(nyausb_usbasp_t *u, uint16_t address)
{
    usbasp_isp_send(u, ISP_CMD_READ_EEPROM);
    usbasp_isp_send(u, (uint8_t)(address >> 8));
    usbasp_isp_send(u, (uint8_t)address);
    return usbasp_isp_xfer(u, 0x00u);
}

static void usbasp_isp_write_eeprom(nyausb_usbasp_t *u, uint16_t address,
                                    uint8_t value)
{
    usbasp_isp_send(u, ISP_CMD_WRITE_EEPROM);
    usbasp_isp_send(u, (uint8_t)(address >> 8));
    usbasp_isp_send(u, (uint8_t)address);
    usbasp_isp_send(u, value);
    usbasp_delay_ms(u, 10u);
}

static uint8_t usbasp_isp_enter_progmode(nyausb_usbasp_t *u)
{
    uint8_t option = (u->sck_option == NYAUSB_USBASP_SCK_AUTO)
                         ? NYAUSB_USBASP_SCK_1500K : u->sck_option;

    u->sck_option = option;
    while (option >= NYAUSB_USBASP_SCK_500) {
        uint8_t tries = 3u;
        do {
            uint8_t check;

            usbasp_isp_reset(u, false);
            usbasp_delay_ms(u, 1u);
            usbasp_isp_reset(u, true);
            usbasp_delay_ms(u, 20u);
            (void)usbasp_isp_xfer(u, ISP_CMD_PROG_ENABLE_1);
            (void)usbasp_isp_xfer(u, ISP_CMD_PROG_ENABLE_2);
            check = usbasp_isp_xfer(u, 0x00u);
            (void)usbasp_isp_xfer(u, 0x00u);
            if (check == ISP_CMD_PROG_ENABLE_2) {
                return 0u;
            }
        } while (--tries != 0u);
        if (option <= NYAUSB_USBASP_SCK_500) {
            break;
        }
        option--;
        u->sck_option = option;
        usbasp_isp_set_sck(u, option);
    }
    return 1u;
}

/* ------------------------------------------------------------------------- */
/* TPI target operations                                                     */
/* ------------------------------------------------------------------------- */

static void usbasp_tpi_send(nyausb_usbasp_t *u, uint8_t byte)
{
    if (u->callbacks.tpi_send != NULL) {
        u->callbacks.tpi_send(u->user, byte);
    }
}

static uint8_t usbasp_tpi_recv(nyausb_usbasp_t *u)
{
    if (u->callbacks.tpi_recv == NULL) {
        return 0xFFu;
    }
    return u->callbacks.tpi_recv(u->user);
}

static void usbasp_tpi_pr_update(nyausb_usbasp_t *u, uint16_t pr)
{
    usbasp_tpi_send(u, TPI_OP_SSTPR(0u));
    usbasp_tpi_send(u, (uint8_t)(pr & 0xFFu));
    usbasp_tpi_send(u, TPI_OP_SSTPR(1u));
    usbasp_tpi_send(u, (uint8_t)(pr >> 8));
}

static bool usbasp_tpi_wait_busy(nyausb_usbasp_t *u)
{
    uint32_t i;

    for (i = 0u; i < u->poll_limit; i++) {
        usbasp_tpi_send(u, TPI_OP_SIN(NVMCSR));
        if ((usbasp_tpi_recv(u) & NVMCSR_BSY) == 0u) {
            return true;
        }
    }
    return false;
}

static void usbasp_tpi_read_block(nyausb_usbasp_t *u, uint16_t address,
                                  uint8_t *dst, uint16_t len)
{
    uint16_t i;

    usbasp_tpi_pr_update(u, address);
    for (i = 0u; i < len; i++) {
        usbasp_tpi_send(u, TPI_OP_SLD_INC);
        dst[i] = usbasp_tpi_recv(u);
    }
}

static void usbasp_tpi_write_block(nyausb_usbasp_t *u, uint16_t address,
                                   const uint8_t *src, uint16_t len)
{
    uint16_t i;

    usbasp_tpi_pr_update(u, address);
    for (i = 0u; i < len; i++) {
        usbasp_tpi_send(u, TPI_OP_SOUT(NVMCMD));
        usbasp_tpi_send(u, NVMCMD_WORD_WRITE);
        usbasp_tpi_send(u, TPI_OP_SST_INC);
        usbasp_tpi_send(u, src[i]);
        (void)usbasp_tpi_wait_busy(u);
    }
}

/* ------------------------------------------------------------------------- */
/* Descriptors                                                               */
/* ------------------------------------------------------------------------- */

static nyausb_status_t usbasp_declare(nyausb_function_t *fn,
                                      nyausb_desc_builder_t *builder)
{
    nyausb_usbasp_t *u = (nyausb_usbasp_t *)fn->ctx;
    nyausb_status_t status = nyausb_desc_declare(builder, 1u, NULL);

    if (status != NYAUSB_OK) {
        return status;
    }
    if (u->config.interface_string.size > 0u) {
        return nyausb_desc_add_string(builder, &u->config.interface_string,
                                      &u->interface_string_index);
    }
    u->interface_string_index = 0u;
    return NYAUSB_OK;
}

static nyausb_status_t usbasp_describe(nyausb_function_t *fn,
                                       nyausb_desc_builder_t *builder)
{
    nyausb_usbasp_t *u = (nyausb_usbasp_t *)fn->ctx;
    uint8_t iface = nyausb_function_interface(fn, 0u);

    if (iface == 0xFFu) {
        return NYAUSB_ERR_INVALID;
    }
    u->interface = iface;
    /* Vendor-specific interface, control endpoint only (0 endpoints). */
    return nyausb_desc_interface(builder, iface, 0u, 0xFFu, 0x00u, 0x00u,
                                 u->interface_string_index);
}

/* ------------------------------------------------------------------------- */
/* Control request handling                                                  */
/* ------------------------------------------------------------------------- */

static nyausb_status_t usbasp_reply(nyausb_usbasp_t *u,
                                    nyausb_control_t *ctl, uint16_t len)
{
    if (ctl->setup.wLength == 0u) {
        return NYAUSB_OK;
    }
    return nyausb_ctl_reply_ram(ctl, u->buf, len);
}

static nyausb_status_t usbasp_control(nyausb_function_t *fn,
                                      nyausb_control_t *ctl)
{
    nyausb_usbasp_t *u = (nyausb_usbasp_t *)fn->ctx;
    const nyausb_setup_t *s = &ctl->setup;
    uint8_t cmd = s->bRequest;
    uint16_t wval = s->wValue;
    uint16_t widx = s->wIndex;
    uint16_t wlen = s->wLength;
    bool in = usbasp_in(ctl);
    uint16_t i;

    u->pending_cmd = 0u;

    if (!in && wlen > NYAUSB_USBASP_MAX_TRANSFER &&
        cmd != USBASP_FUNC_WRITEFLASH && cmd != USBASP_FUNC_WRITEEEPROM &&
        cmd != USBASP_FUNC_TPI_WRITEBLOCK) {
        return NYAUSB_ERR_INVALID;
    }

    switch (cmd) {
    case USBASP_FUNC_CONNECT:
        u->address_newmode = 0u;
        u->address = 0u;
        u->hiaddr = 0xFFu;
        u->page_size = 0u;
        u->page_counter = 0u;
        u->block_flags = 0u;
        usbasp_isp_set_sck(u, (u->sck_option == NYAUSB_USBASP_SCK_AUTO)
                                  ? NYAUSB_USBASP_SCK_1500K : u->sck_option);
        usbasp_isp_enable(u, true);
        usbasp_isp_reset(u, false);
        usbasp_delay_ms(u, 1u);
        usbasp_isp_reset(u, true);
        u->isp_connected = 1u;
        return usbasp_reply(u, ctl, 0u);

    case USBASP_FUNC_DISCONNECT:
        usbasp_isp_enable(u, false);
        u->isp_connected = 0u;
        u->sck_option = NYAUSB_USBASP_SCK_AUTO;
        u->address_newmode = 0u;
        return usbasp_reply(u, ctl, 0u);

    case USBASP_FUNC_TRANSMIT:
        u->buf[0] = usbasp_isp_xfer(u, (uint8_t)(wval & 0xFFu));
        u->buf[1] = usbasp_isp_xfer(u, (uint8_t)(wval >> 8));
        u->buf[2] = usbasp_isp_xfer(u, (uint8_t)(widx & 0xFFu));
        u->buf[3] = usbasp_isp_xfer(u, (uint8_t)(widx >> 8));
        return usbasp_reply(u, ctl, 4u);

    case USBASP_FUNC_READFLASH:
    case USBASP_FUNC_READEEPROM:
        if (wlen > NYAUSB_USBASP_MAX_TRANSFER) {
            return NYAUSB_ERR_INVALID;
        }
        if (u->address_newmode == 0u) {
            u->address = (uint32_t)wval;
        }
        for (i = 0u; i < wlen; i++) {
            if (cmd == USBASP_FUNC_READFLASH) {
                u->buf[i] = usbasp_isp_read_flash(u, u->address);
            } else {
                u->buf[i] = usbasp_isp_read_eeprom(u,
                                                   (uint16_t)u->address);
            }
            u->address++;
        }
        return usbasp_reply(u, ctl, wlen);

    case USBASP_FUNC_ENABLEPROG:
        u->buf[0] = usbasp_isp_enter_progmode(u);
        return usbasp_reply(u, ctl, 1u);

    case USBASP_FUNC_WRITEFLASH:
    case USBASP_FUNC_WRITEEEPROM:
        if (wlen > NYAUSB_USBASP_MAX_TRANSFER) {
            return NYAUSB_ERR_INVALID;
        }
        if (u->address_newmode == 0u) {
            u->address = (uint32_t)wval;
        }
        if (cmd == USBASP_FUNC_WRITEFLASH) {
            u->page_size = (uint16_t)((widx & 0x00FFu) |
                                      ((widx & 0xF000u) >> 4));
            u->block_flags = (uint8_t)((widx >> 8) & 0x0Fu);
            if ((u->block_flags & USBASP_BLOCKFLAG_FIRST) != 0u) {
                u->page_counter = u->page_size;
            }
        } else {
            u->page_size = 0u;
            u->page_counter = 0u;
            u->block_flags = 0u;
        }
        if (wlen == 0u) {
            return NYAUSB_OK;
        }
        u->pending_cmd = cmd;
        return nyausb_ctl_receive(ctl, u->buf, wlen);

    case USBASP_FUNC_SETLONGADDRESS:
        u->address_newmode = 1u;
        u->address = (uint32_t)wval | ((uint32_t)widx << 16);
        return usbasp_reply(u, ctl, 0u);

    case USBASP_FUNC_SETISPSCK:
        u->sck_option = (uint8_t)(wval & 0xFFu);
        if (u->isp_connected != 0u) {
            usbasp_isp_set_sck(u,
                (u->sck_option == NYAUSB_USBASP_SCK_AUTO)
                    ? NYAUSB_USBASP_SCK_1500K : u->sck_option);
        }
        u->buf[0] = 0u;
        return usbasp_reply(u, ctl, 1u);

    case USBASP_FUNC_TPI_CONNECT:
        u->tpi_delay = wval;
        if (u->callbacks.tpi_connect != NULL) {
            u->callbacks.tpi_connect(u->user, wval);
        }
        return usbasp_reply(u, ctl, 0u);

    case USBASP_FUNC_TPI_DISCONNECT:
        usbasp_tpi_send(u, TPI_OP_SSTCS(TPISR));
        usbasp_tpi_send(u, 0x00u);
        if (u->callbacks.tpi_disconnect != NULL) {
            u->callbacks.tpi_disconnect(u->user);
        }
        return usbasp_reply(u, ctl, 0u);

    case USBASP_FUNC_TPI_RAWREAD:
        u->buf[0] = usbasp_tpi_recv(u);
        return usbasp_reply(u, ctl, 1u);

    case USBASP_FUNC_TPI_RAWWRITE:
        usbasp_tpi_send(u, (uint8_t)(wval & 0xFFu));
        return usbasp_reply(u, ctl, 0u);

    case USBASP_FUNC_TPI_READBLOCK:
        if (wlen > NYAUSB_USBASP_MAX_TRANSFER) {
            return NYAUSB_ERR_INVALID;
        }
        usbasp_tpi_read_block(u, wval, u->buf, wlen);
        return usbasp_reply(u, ctl, wlen);

    case USBASP_FUNC_TPI_WRITEBLOCK:
        if (wlen > NYAUSB_USBASP_MAX_TRANSFER) {
            return NYAUSB_ERR_INVALID;
        }
        u->address = (uint32_t)wval;
        if (wlen == 0u) {
            return NYAUSB_OK;
        }
        u->pending_cmd = cmd;
        return nyausb_ctl_receive(ctl, u->buf, wlen);

    case USBASP_FUNC_GETCAPABILITIES:
        u->buf[0] = (uint8_t)(u->config.capabilities & 0xFFu);
        u->buf[1] = (uint8_t)((u->config.capabilities >> 8) & 0xFFu);
        u->buf[2] = (uint8_t)((u->config.capabilities >> 16) & 0xFFu);
        u->buf[3] = (uint8_t)((u->config.capabilities >> 24) & 0xFFu);
        return usbasp_reply(u, ctl, 4u);

    default:
        if (!in && wlen > 0u) {
            u->pending_cmd = 0u;
            return nyausb_ctl_receive(ctl, u->buf, wlen);
        }
        return usbasp_reply(u, ctl, 0u);
    }
}

static nyausb_status_t usbasp_control_data(nyausb_function_t *fn,
                                           nyausb_control_t *ctl,
                                           const uint8_t *data, uint16_t len)
{
    nyausb_usbasp_t *u = (nyausb_usbasp_t *)fn->ctx;
    const uint8_t *src = (data != NULL) ? data : u->buf;
    uint16_t i;

    (void)ctl;
    switch (u->pending_cmd) {
    case USBASP_FUNC_WRITEFLASH:
        for (i = 0u; i < len; i++) {
            uint32_t addr = u->address;
            uint8_t value = src[i];

            usbasp_isp_load_flash(u, addr, value);
            if (u->page_size == 0u) {
                if ((addr & 1u) != 0u) {
                    usbasp_isp_commit_page(u, addr);
                }
            } else {
                if (u->page_counter > 0u) {
                    u->page_counter--;
                }
                if (u->page_counter == 0u) {
                    usbasp_isp_commit_page(u, addr);
                    u->page_counter = u->page_size;
                }
            }
            u->address = addr + 1u;
        }
        if (u->page_size != 0u &&
            (u->block_flags & USBASP_BLOCKFLAG_LAST) != 0u &&
            u->page_counter != u->page_size && u->address != 0u) {
            usbasp_isp_commit_page(u, u->address - 1u);
            u->page_counter = u->page_size;
        }
        break;
    case USBASP_FUNC_WRITEEEPROM:
        for (i = 0u; i < len; i++) {
            usbasp_isp_write_eeprom(u, (uint16_t)u->address, src[i]);
            u->address++;
        }
        break;
    case USBASP_FUNC_TPI_WRITEBLOCK:
        usbasp_tpi_write_block(u, (uint16_t)u->address, src, len);
        break;
    default:
        break;
    }
    u->pending_cmd = 0u;
    return NYAUSB_OK;
}

/* ------------------------------------------------------------------------- */
/* Microsoft OS 1.0 (WCID) callbacks                                         */
/* ------------------------------------------------------------------------- */

static nyausb_status_t usbasp_get_os_string(nyausb_function_t *fn,
                                            nyausb_control_t *ctl)
{
    (void)fn;
    return nyausb_ctl_reply_ram(ctl, usbasp_os_string,
                                (uint16_t)sizeof(usbasp_os_string));
}

static nyausb_status_t usbasp_os_control(nyausb_function_t *fn,
                                         nyausb_control_t *ctl)
{
    const nyausb_setup_t *s = &ctl->setup;

    (void)fn;
    if ((s->bmRequestType & NYAUSB_REQ_TYPE_MASK) !=
            NYAUSB_REQ_TYPE_VENDOR ||
        !usbasp_in(ctl) || s->bRequest != USBASP_MS_OS_VENDOR_CODE) {
        return NYAUSB_ERR_INVALID;
    }
    if (s->wIndex == 0x0004u) {
        return nyausb_ctl_reply_ram(ctl, usbasp_os_compat_id,
                                    (uint16_t)sizeof(usbasp_os_compat_id));
    }
    return NYAUSB_ERR_INVALID;
}

static nyausb_status_t usbasp_configured(nyausb_function_t *fn,
                                         bool configured)
{
    nyausb_usbasp_t *u = (nyausb_usbasp_t *)fn->ctx;

    u->active = configured ? 1u : 0u;
    u->pending_cmd = 0u;
    if (!configured) {
        if (u->isp_connected != 0u) {
            usbasp_isp_enable(u, false);
            u->isp_connected = 0u;
        }
        u->address_newmode = 0u;
        u->sck_option = NYAUSB_USBASP_SCK_AUTO;
        u->page_size = 0u;
        u->page_counter = 0u;
        u->block_flags = 0u;
    }
    return NYAUSB_OK;
}

static const nyausb_function_ops_t usbasp_ops = {
    usbasp_declare, usbasp_describe, NULL, usbasp_control_data,
    usbasp_configured, NULL, NULL, NULL, NULL, NULL, NULL,
    USBASP_MS_OS_VENDOR_CODE, usbasp_get_os_string, usbasp_os_control,
    usbasp_control
};

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

void nyausb_usbasp_config_defaults(nyausb_usbasp_config_t *config)
{
    if (config == NULL) {
        return;
    }
    memset(config, 0, sizeof(*config));
    config->capabilities = NYAUSB_USBASP_CAP_TPI;
    config->poll_limit = NYAUSB_USBASP_DEFAULT_POLL_LIMIT;
}

void nyausb_usbasp_init(nyausb_usbasp_t *usbasp, void *user,
                        const nyausb_usbasp_config_t *config,
                        const nyausb_usbasp_callbacks_t *callbacks)
{
    if (usbasp == NULL) {
        return;
    }
    memset(usbasp, 0, sizeof(*usbasp));
    usbasp->function.ops = &usbasp_ops;
    usbasp->function.ctx = usbasp;
    usbasp->user = user;
    if (config != NULL) {
        usbasp->config = *config;
    } else {
        nyausb_usbasp_config_defaults(&usbasp->config);
    }
    if (callbacks != NULL) {
        usbasp->callbacks = *callbacks;
    }
    usbasp->poll_limit = (usbasp->config.poll_limit != 0u)
                             ? usbasp->config.poll_limit
                             : NYAUSB_USBASP_DEFAULT_POLL_LIMIT;
    usbasp->hiaddr = 0xFFu;
}

bool nyausb_usbasp_is_configured(const nyausb_usbasp_t *usbasp)
{
    return usbasp != NULL && usbasp->active != 0u;
}
