/*
 * nyausb - portable USB Mass Storage Class (Bulk-Only Transport) function.
 *
 * Portable function: uses only the public nyausb core API.
 */
#include <stddef.h>
#include <string.h>

#include "nyausb/msc.h"

/* BOT states. */
#define MSC_STATE_WAIT_CBW 0u
#define MSC_STATE_DATA_IN 1u
#define MSC_STATE_DATA_IN_ZLP 2u
#define MSC_STATE_DATA_OUT 3u
#define MSC_STATE_SEND_CSW 4u
#define MSC_STATE_STALLED 5u

#define MSC_DIR_NONE 0u
#define MSC_DIR_IN 1u
#define MSC_DIR_OUT 2u

#define CSW_STATUS_PASSED 0u
#define CSW_STATUS_FAILED 1u
#define CSW_STATUS_PHASE_ERROR 2u

/* SCSI opcodes implemented. */
#define SCSI_TEST_UNIT_READY 0x00u
#define SCSI_REQUEST_SENSE 0x03u
#define SCSI_INQUIRY 0x12u
#define SCSI_MODE_SENSE_6 0x1Au
#define SCSI_START_STOP_UNIT 0x1Bu
#define SCSI_PREVENT_ALLOW 0x1Eu
#define SCSI_READ_FORMAT_CAPACITIES 0x23u
#define SCSI_READ_CAPACITY_10 0x25u
#define SCSI_READ_10 0x28u
#define SCSI_WRITE_10 0x2Au
#define SCSI_VERIFY_10 0x2Fu
#define SCSI_SYNCHRONIZE_CACHE_10 0x35u
#define SCSI_MODE_SENSE_10 0x5Au
#define SCSI_REPORT_LUNS 0xA0u

/* SCSI sense codes. */
#define SENSE_NO_SENSE 0x00u
#define SENSE_NOT_READY 0x02u
#define SENSE_MEDIUM_ERROR 0x03u
#define SENSE_ILLEGAL_REQUEST 0x05u
#define SENSE_DATA_PROTECT 0x07u

#define ASC_INVALID_COMMAND 0x20u
#define ASC_LBA_OUT_OF_RANGE 0x21u
#define ASC_INVALID_FIELD_IN_CDB 0x24u
#define ASC_LUN_NOT_SUPPORTED 0x25u
#define ASC_WRITE_PROTECTED 0x27u
#define ASC_MEDIUM_NOT_PRESENT 0x3Au
#define ASC_UNRECOVERED_READ 0x11u
#define ASC_WRITE_ERROR 0x0Cu

#define MSC_CSW_SIGNATURE 0x53425355u /* "USBS" little-endian */
#define MSC_CBW_SIGNATURE 0x43425355u /* "USBC" little-endian */

/* ------------------------------------------------------------------------- */
/* Byte order helpers                                                        */
/* ------------------------------------------------------------------------- */

static uint16_t get_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* ------------------------------------------------------------------------- */
/* SCSI helpers                                                              */
/* ------------------------------------------------------------------------- */

static void msc_clear_sense(nyausb_msc_t *msc)
{
    msc->sense_key = SENSE_NO_SENSE;
    msc->asc = 0u;
    msc->ascq = 0u;
}

static void msc_fail(nyausb_msc_t *msc, uint8_t key, uint8_t asc,
                     uint8_t ascq)
{
    msc->csw_status = CSW_STATUS_FAILED;
    msc->sense_key = key;
    msc->asc = asc;
    msc->ascq = ascq;
}

static void msc_fail_simple(nyausb_msc_t *msc, uint8_t key, uint8_t asc)
{
    msc_fail(msc, key, asc, 0u);
}

static bool msc_media_ready(nyausb_msc_t *msc)
{
    if (msc->callbacks.ready != NULL) {
        return msc->callbacks.ready(msc->user);
    }
    return true;
}

static void msc_reply_static(nyausb_msc_t *msc, const uint8_t *data,
                             uint16_t len, uint32_t host_len)
{
    uint16_t copy = len;

    if (copy > (uint16_t)sizeof(msc->resp)) {
        copy = (uint16_t)sizeof(msc->resp);
    }
    if (copy > 0u) {
        memcpy(msc->resp, data, copy);
    }
    msc->cmd_dir = MSC_DIR_IN;
    msc->data_total = (host_len < copy) ? host_len : (uint32_t)copy;
}

static void msc_fill_ascii(uint8_t *dst, uint16_t max_len,
                           const nyausb_rom_t *src)
{
    uint16_t n = 0u;

    memset(dst, ' ', max_len);
    if (src != NULL && src->size > 0u && src->read != NULL) {
        n = src->size;
        if (n > max_len) {
            n = max_len;
        }
        (void)nyausb_rom_read(src, 0u, dst, n);
    }
}

static bool msc_range_valid(const nyausb_msc_t *msc, uint32_t lba,
                            uint32_t blocks)
{
    uint32_t count = msc->config.block_count;

    if (lba >= count) {
        return false;
    }
    if (blocks > (count - lba)) {
        return false;
    }
    return true;
}

/*
 * Decode a SCSI CDB into a command description. Sets cmd_dir, data_total,
 * csw_status and sense fields. Returns cmd_dir.
 */
static uint8_t msc_scsi_dispatch(nyausb_msc_t *msc, const uint8_t *cb,
                                 uint8_t cb_len, uint32_t host_len)
{
    uint8_t opcode = cb[0];
    uint8_t resp[36];

    msc->opcode = opcode;
    msc->cmd_dir = MSC_DIR_NONE;
    msc->data_total = 0u;
    msc->csw_status = CSW_STATUS_PASSED;

    if (opcode != SCSI_REQUEST_SENSE) {
        msc_clear_sense(msc);
    }
    if (cb_len == 0u) {
        msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST, ASC_INVALID_COMMAND);
        return msc->cmd_dir;
    }
    if (opcode == SCSI_REQUEST_SENSE) {
        memset(resp, 0, 18u);
        resp[0] = 0x70u; /* current error, fixed format */
        resp[2] = msc->sense_key;
        resp[7] = 10u;
        resp[12] = msc->asc;
        resp[13] = msc->ascq;
        msc_reply_static(msc, resp, 18u, host_len);
        msc_clear_sense(msc);
        return msc->cmd_dir;
    }

    switch (opcode) {
    case SCSI_TEST_UNIT_READY:
        if (cb_len < 6u) {
            msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST,
                            ASC_INVALID_FIELD_IN_CDB);
        } else if (!msc_media_ready(msc)) {
            msc_fail_simple(msc, SENSE_NOT_READY, ASC_MEDIUM_NOT_PRESENT);
        }
        break;

    case SCSI_INQUIRY: {
        bool evpd;
        uint8_t page;

        if (cb_len < 6u) {
            msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST,
                            ASC_INVALID_FIELD_IN_CDB);
            break;
        }
        evpd = (cb[1] & 0x01u) != 0u;
        page = cb[2];
        if (evpd) {
            if (page != 0x00u) {
                msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST,
                                ASC_INVALID_FIELD_IN_CDB);
                break;
            }
            memset(resp, 0, 5u);
            resp[1] = 0x00u;
            resp[3] = 0x01u; /* one supported page: 0x00 */
            resp[4] = 0x00u;
            msc_reply_static(msc, resp, 5u, host_len);
        } else {
            memset(resp, 0, 36u);
            resp[0] = 0x00u; /* direct-access block device */
            resp[1] = 0x00u; /* not removable */
            resp[2] = 0x04u; /* SPC-2 */
            resp[3] = 0x02u; /* response data format */
            resp[4] = 31u;   /* additional length */
            msc_fill_ascii(&resp[8], 8u, &msc->config.vendor);
            msc_fill_ascii(&resp[16], 16u, &msc->config.product);
            msc_fill_ascii(&resp[32], 4u, &msc->config.revision);
            msc_reply_static(msc, resp, 36u, host_len);
        }
        break;
    }

    case SCSI_MODE_SENSE_6:
        if (cb_len < 6u) {
            msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST,
                            ASC_INVALID_FIELD_IN_CDB);
            break;
        }
        memset(resp, 0, 4u);
        resp[0] = 3u; /* mode data length (3 bytes follow) */
        msc_reply_static(msc, resp, 4u, host_len);
        break;

    case SCSI_MODE_SENSE_10:
        if (cb_len < 10u) {
            msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST,
                            ASC_INVALID_FIELD_IN_CDB);
            break;
        }
        memset(resp, 0, 8u);
        resp[1] = 6u; /* mode data length (6 bytes follow) */
        msc_reply_static(msc, resp, 8u, host_len);
        break;

    case SCSI_READ_CAPACITY_10:
        if (cb_len < 10u) {
            msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST,
                            ASC_INVALID_FIELD_IN_CDB);
            break;
        }
        if (!msc_media_ready(msc)) {
            msc_fail_simple(msc, SENSE_NOT_READY, ASC_MEDIUM_NOT_PRESENT);
            break;
        }
        put_be32(&resp[0], msc->config.block_count - 1u);
        put_be32(&resp[4], (uint32_t)msc->config.block_size);
        msc_reply_static(msc, resp, 8u, host_len);
        break;

    case SCSI_READ_FORMAT_CAPACITIES:
        if (cb_len < 10u) {
            msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST,
                            ASC_INVALID_FIELD_IN_CDB);
            break;
        }
        if (!msc_media_ready(msc)) {
            msc_fail_simple(msc, SENSE_NOT_READY, ASC_MEDIUM_NOT_PRESENT);
            break;
        }
        memset(resp, 0, 12u);
        resp[2] = 8u; /* capacity list length = 8 */
        put_be32(&resp[4], msc->config.block_count);
        resp[8] = 2u; /* formatted media */
        msc_reply_static(msc, resp, 12u, host_len);
        break;

    case SCSI_REPORT_LUNS:
        if (cb_len < 12u) {
            msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST,
                            ASC_INVALID_FIELD_IN_CDB);
            break;
        }
        memset(resp, 0, 16u);
        put_be32(&resp[0], 8u); /* LUN list length */
        msc_reply_static(msc, resp, 16u, host_len);
        break;

    case SCSI_READ_10: {
        uint32_t lba;
        uint16_t blocks;
        uint32_t bytes;

        msc->cmd_dir = MSC_DIR_IN;
        if (cb_len < 10u) {
            msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST,
                            ASC_INVALID_FIELD_IN_CDB);
            break;
        }
        if (!msc_media_ready(msc)) {
            msc_fail_simple(msc, SENSE_NOT_READY, ASC_MEDIUM_NOT_PRESENT);
            break;
        }
        lba = get_be32(&cb[2]);
        blocks = get_be16(&cb[7]);
        if (blocks == 0u) {
            break;
        }
        if (!msc_range_valid(msc, lba, (uint32_t)blocks)) {
            msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST, ASC_LBA_OUT_OF_RANGE);
            break;
        }
        bytes = (uint32_t)blocks * (uint32_t)msc->config.block_size;
        msc->cur_lba = lba;
        msc->cur_off = 0u;
        msc->data_total = (host_len < bytes) ? host_len : bytes;
        break;
    }

    case SCSI_WRITE_10: {
        uint32_t lba;
        uint16_t blocks;
        uint32_t bytes;

        msc->cmd_dir = MSC_DIR_OUT;
        if (cb_len < 10u) {
            msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST,
                            ASC_INVALID_FIELD_IN_CDB);
            break;
        }
        lba = get_be32(&cb[2]);
        blocks = get_be16(&cb[7]);
        if (blocks == 0u) {
            break;
        }
        if (!msc_range_valid(msc, lba, (uint32_t)blocks)) {
            msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST, ASC_LBA_OUT_OF_RANGE);
            break;
        }
        bytes = (uint32_t)blocks * (uint32_t)msc->config.block_size;
        msc->data_total = bytes;
        if (msc->callbacks.write == NULL) {
            msc_fail_simple(msc, SENSE_DATA_PROTECT, ASC_WRITE_PROTECTED);
            break;
        }
        if (host_len != bytes) {
            msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST,
                            ASC_INVALID_FIELD_IN_CDB);
            break;
        }
        if (!msc_media_ready(msc)) {
            msc_fail_simple(msc, SENSE_NOT_READY, ASC_MEDIUM_NOT_PRESENT);
            break;
        }
        msc->cur_lba = lba;
        msc->cur_off = 0u;
        break;
    }

    case SCSI_PREVENT_ALLOW:
    case SCSI_START_STOP_UNIT:
        if (cb_len < 6u) {
            msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST,
                            ASC_INVALID_FIELD_IN_CDB);
        }
        break;

    case SCSI_VERIFY_10:
        if (cb_len < 10u) {
            msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST,
                            ASC_INVALID_FIELD_IN_CDB);
        } else if (!msc_media_ready(msc)) {
            msc_fail_simple(msc, SENSE_NOT_READY, ASC_MEDIUM_NOT_PRESENT);
        }
        break;

    case SCSI_SYNCHRONIZE_CACHE_10:
        if (cb_len < 10u) {
            msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST,
                            ASC_INVALID_FIELD_IN_CDB);
        } else {
            if (msc->callbacks.flush != NULL) {
                msc->callbacks.flush(msc->user);
            }
        }
        break;

    default:
        msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST, ASC_INVALID_COMMAND);
        break;
    }
    return msc->cmd_dir;
}

/* ------------------------------------------------------------------------- */
/* BOT state machine                                                         */
/* ------------------------------------------------------------------------- */

static void msc_arm_cbw(nyausb_msc_t *msc);
static void msc_start_csw(nyausb_msc_t *msc);

static void msc_stall(nyausb_msc_t *msc)
{
    msc->state = MSC_STATE_STALLED;
    msc->in_busy = 0u;
    msc->out_busy = 0u;
    if (msc->ep_in != NULL) {
        (void)nyausb_ep_set_stall(msc->ep_in, true);
    }
    if (msc->ep_out != NULL) {
        (void)nyausb_ep_set_stall(msc->ep_out, true);
    }
}

static void msc_session_reset(nyausb_msc_t *msc)
{
    msc->state = MSC_STATE_WAIT_CBW;
    msc->out_busy = 0u;
    msc->in_busy = 0u;
    msc->discard_out = 0u;
    msc->tx_len_pending = 0u;
    msc->cmd_dir = MSC_DIR_NONE;
    msc->host_dir_in = 0u;
    msc->host_len = 0u;
    msc->data_total = 0u;
    msc->data_left = 0u;
    msc->transferred = 0u;
    msc->tag = 0u;
    msc->opcode = 0u;
    msc->cur_lba = 0u;
    msc->cur_off = 0u;
    msc_clear_sense(msc);
}

static void msc_arm_cbw(nyausb_msc_t *msc)
{
    if (msc->active == 0u || msc->ep_out == NULL) {
        return;
    }
    if (nyausb_ep_read(msc->ep_out, msc->buf,
                       (uint16_t)sizeof(msc->buf), 0u) == NYAUSB_OK) {
        msc->out_busy = 1u;
    } else {
        msc->out_busy = 0u;
    }
}

static nyausb_status_t msc_clear_and_rearm(nyausb_msc_t *msc)
{
    msc_session_reset(msc);
    if (msc->active == 0u) {
        return NYAUSB_OK;
    }
    if (msc->ep_in != NULL) {
        (void)nyausb_ep_set_stall(msc->ep_in, false);
    }
    if (msc->ep_out != NULL) {
        (void)nyausb_ep_set_stall(msc->ep_out, false);
    }
    msc_arm_cbw(msc);
    return NYAUSB_OK;
}

static void msc_start_zlp(nyausb_msc_t *msc)
{
    msc->state = MSC_STATE_DATA_IN_ZLP;
    msc->tx_len_pending = 0u;
    if (nyausb_ep_write(msc->ep_in, msc->buf, 0u, 0u) == NYAUSB_OK) {
        msc->in_busy = 1u;
    } else {
        msc->in_busy = 0u;
        msc_stall(msc);
    }
}

static void msc_start_csw(nyausb_msc_t *msc)
{
    uint32_t residue = (msc->transferred < msc->host_len)
                           ? (msc->host_len - msc->transferred)
                           : 0u;
    uint8_t *b = msc->buf;

    put_le32(&b[0], MSC_CSW_SIGNATURE);
    put_le32(&b[4], msc->tag);
    put_le32(&b[8], residue);
    b[12] = msc->csw_status;
    msc->state = MSC_STATE_SEND_CSW;
    msc->tx_len_pending = (uint8_t)NYAUSB_MSC_CSW_SIZE;
    if (nyausb_ep_write(msc->ep_in, b, (uint16_t)NYAUSB_MSC_CSW_SIZE,
                        0u) == NYAUSB_OK) {
        msc->in_busy = 1u;
    } else {
        msc->in_busy = 0u;
        msc_stall(msc);
    }
}

static void msc_finish_in_stage(nyausb_msc_t *msc)
{
    if (msc->transferred < msc->host_len &&
        (msc->transferred % (uint32_t)NYAUSB_MSC_BULK_PACKET_SIZE) == 0u) {
        msc_start_zlp(msc);
    } else {
        msc_start_csw(msc);
    }
}

static void msc_in_read_failed(nyausb_msc_t *msc)
{
    msc_fail_simple(msc, SENSE_MEDIUM_ERROR, ASC_UNRECOVERED_READ);
    msc->data_left = 0u;
    msc_finish_in_stage(msc);
}

static void msc_schedule_in(nyausb_msc_t *msc)
{
    uint32_t want;
    uint16_t n = 0u;

    if (msc->data_left == 0u) {
        msc_finish_in_stage(msc);
        return;
    }
    want = (msc->data_left > NYAUSB_MSC_BULK_PACKET_SIZE)
               ? (uint32_t)NYAUSB_MSC_BULK_PACKET_SIZE
               : msc->data_left;

    if (msc->opcode == SCSI_READ_10) {
        uint16_t filled = 0u;
        uint16_t block_size = msc->config.block_size;

        while (filled < (uint16_t)want) {
            uint16_t space = (uint16_t)(block_size - msc->cur_off);
            uint16_t seg = (uint16_t)((uint16_t)want - filled);
            if (seg > space) {
                seg = space;
            }
            if (!msc->callbacks.read(msc->user, msc->cur_lba,
                                      msc->cur_off, &msc->buf[filled], seg)) {
                msc_in_read_failed(msc);
                return;
            }
            filled = (uint16_t)(filled + seg);
            msc->cur_off = (uint16_t)(msc->cur_off + seg);
            if (msc->cur_off >= block_size) {
                msc->cur_off = 0u;
                msc->cur_lba++;
            }
        }
        n = filled;
    } else {
        memcpy(msc->buf, &msc->resp[msc->transferred], want);
        n = (uint16_t)want;
    }

    msc->data_left -= n;
    msc->tx_len_pending = (uint8_t)n;
    msc->state = MSC_STATE_DATA_IN;
    if (nyausb_ep_write(msc->ep_in, msc->buf, n, 0u) == NYAUSB_OK) {
        msc->in_busy = 1u;
    } else {
        msc->in_busy = 0u;
        msc_stall(msc);
    }
}

static void msc_arm_out_data(nyausb_msc_t *msc)
{
    if (nyausb_ep_read(msc->ep_out, msc->buf,
                       (uint16_t)sizeof(msc->buf), 0u) == NYAUSB_OK) {
        msc->out_busy = 1u;
    } else {
        msc->out_busy = 0u;
        msc_stall(msc);
    }
}

static void msc_process_cbw(nyausb_msc_t *msc)
{
    const uint8_t *b = msc->buf;
    uint32_t sig = get_le32(&b[0]);
    uint8_t flags = b[12];
    uint8_t lun = (uint8_t)(b[13] & 0x0Fu);
    uint8_t cb_len = (uint8_t)(b[14] & 0x1Fu);
    uint8_t cmd_dir;

    if (sig != MSC_CBW_SIGNATURE || cb_len == 0u || cb_len > 16u) {
        msc_stall(msc);
        return;
    }
    msc->tag = get_le32(&b[4]);
    msc->host_len = get_le32(&b[8]);
    msc->host_dir_in = ((flags & 0x80u) != 0u) ? 1u : 0u;
    memset(msc->cmd, 0, sizeof(msc->cmd));
    memcpy(msc->cmd, &b[15], cb_len);
    msc->transferred = 0u;
    msc->data_left = 0u;
    msc->discard_out = 0u;
    msc->csw_status = CSW_STATUS_PASSED;

    if (lun != 0u) {
        msc->cmd_dir = MSC_DIR_NONE;
        msc->data_total = 0u;
        msc_clear_sense(msc);
        msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST, ASC_LUN_NOT_SUPPORTED);
        cmd_dir = msc->cmd_dir;
    } else {
        cmd_dir = msc_scsi_dispatch(msc, msc->cmd, cb_len, msc->host_len);
    }

    if (msc->host_len == 0u) {
        if (msc->csw_status == CSW_STATUS_PASSED &&
            ((cmd_dir == MSC_DIR_IN && msc->data_total > 0u) ||
             (cmd_dir == MSC_DIR_OUT && msc->data_total > 0u))) {
            msc_fail_simple(msc, SENSE_ILLEGAL_REQUEST,
                            ASC_INVALID_FIELD_IN_CDB);
        }
        msc_start_csw(msc);
        return;
    }

    if (msc->host_dir_in != 0u) {
        if (cmd_dir == MSC_DIR_IN && msc->csw_status == CSW_STATUS_PASSED &&
            msc->data_total > 0u) {
            msc->data_left = msc->data_total;
            msc->transferred = 0u;
            msc_schedule_in(msc);
        } else {
            if (cmd_dir != MSC_DIR_IN &&
                msc->csw_status == CSW_STATUS_PASSED) {
                msc->csw_status = CSW_STATUS_PHASE_ERROR;
            }
            msc->data_total = 0u;
            msc->data_left = 0u;
            msc->transferred = 0u;
            msc_start_zlp(msc);
        }
        return;
    }

    /* Host-to-device data stage (bulk OUT). */
    if (cmd_dir == MSC_DIR_OUT && msc->csw_status == CSW_STATUS_PASSED &&
        msc->data_total == msc->host_len) {
        msc->discard_out = 0u;
    } else {
        if (cmd_dir != MSC_DIR_OUT &&
            msc->csw_status == CSW_STATUS_PASSED) {
            msc->csw_status = CSW_STATUS_PHASE_ERROR;
        }
        msc->discard_out = 1u;
    }
    msc->data_left = msc->host_len;
    msc->transferred = 0u;
    msc->state = MSC_STATE_DATA_OUT;
    msc_arm_out_data(msc);
}

static void msc_store_out_chunk(nyausb_msc_t *msc, uint16_t len)
{
    uint16_t done = 0u;
    uint16_t block_size = msc->config.block_size;

    if (msc->discard_out != 0u) {
        return;
    }
    while (done < len) {
        uint16_t seg = (uint16_t)(len - done);
        uint16_t space = (uint16_t)(block_size - msc->cur_off);

        if (seg > space) {
            seg = space;
        }
        if (!msc->callbacks.write(msc->user, msc->cur_lba,
                                   msc->cur_off, &msc->buf[done], seg)) {
            msc_fail_simple(msc, SENSE_MEDIUM_ERROR, ASC_WRITE_ERROR);
            msc->discard_out = 1u;
            return;
        }
        done = (uint16_t)(done + seg);
        msc->cur_off = (uint16_t)(msc->cur_off + seg);
        if (msc->cur_off >= block_size) {
            msc->cur_off = 0u;
            msc->cur_lba++;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Function callbacks                                                        */
/* ------------------------------------------------------------------------- */

static nyausb_status_t msc_declare(nyausb_function_t *fn,
                                   nyausb_desc_builder_t *builder)
{
    nyausb_msc_t *msc = (nyausb_msc_t *)fn->ctx;
    nyausb_status_t status;

    status = nyausb_desc_declare(builder, 1u, NULL);
    if (status != NYAUSB_OK) {
        return status;
    }
    msc->interface_string_index = 0u;
    if (msc->config.interface_string.size > 0u) {
        status = nyausb_desc_add_string(builder,
                                        &msc->config.interface_string,
                                        &msc->interface_string_index);
    }
    return status;
}

static nyausb_status_t msc_describe(nyausb_function_t *fn,
                                    nyausb_desc_builder_t *builder)
{
    nyausb_msc_t *msc = (nyausb_msc_t *)fn->ctx;
    nyausb_ep_spec_t spec;
    nyausb_status_t status;
    uint8_t interface;

    if (msc->config.block_count == 0u || msc->config.block_size == 0u ||
        msc->config.block_size > 4096u || msc->callbacks.read == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    interface = nyausb_function_interface(fn, 0u);
    if (interface == 0xFFu) {
        return NYAUSB_ERR_INVALID;
    }
    msc->interface = interface;
    msc->ep_in = NULL;
    msc->ep_out = NULL;

    status = nyausb_desc_interface(builder, interface, 0u,
                                   NYAUSB_MSC_CLASS, NYAUSB_MSC_SUBCLASS_SCSI,
                                   NYAUSB_MSC_PROTOCOL_BOT,
                                   msc->interface_string_index);
    if (status != NYAUSB_OK) {
        return status;
    }

    spec.type = NYAUSB_EP_TYPE_BULK;
    spec.direction = NYAUSB_EP_DIR_IN;
    spec.max_packet = (uint16_t)NYAUSB_MSC_BULK_PACKET_SIZE;
    spec.interval = 0u;
    status = nyausb_desc_endpoint(builder, &spec, &msc->ep_in);
    if (status != NYAUSB_OK) {
        return status;
    }
    spec.direction = NYAUSB_EP_DIR_OUT;
    return nyausb_desc_endpoint(builder, &spec, &msc->ep_out);
}

static nyausb_status_t msc_control(nyausb_function_t *fn,
                                   nyausb_control_t *ctl)
{
    nyausb_msc_t *msc = (nyausb_msc_t *)fn->ctx;

    if ((ctl->setup.bmRequestType & NYAUSB_REQ_TYPE_MASK) !=
            NYAUSB_REQ_TYPE_CLASS ||
        (ctl->setup.bmRequestType & NYAUSB_REQ_RECIP_MASK) !=
            NYAUSB_REQ_RECIP_INTERFACE ||
        (ctl->setup.wIndex & 0xFF00u) != 0u ||
        (uint8_t)(ctl->setup.wIndex & 0xFFu) != msc->interface) {
        return NYAUSB_ERR_STALL;
    }
    switch (ctl->setup.bRequest) {
    case NYAUSB_MSC_REQ_GET_MAX_LUN:
        if (!nyausb_ctl_is_in(ctl) || ctl->setup.wValue != 0u ||
            ctl->setup.wLength == 0u) {
            return NYAUSB_ERR_STALL;
        }
        msc->resp[0] = 0u; /* single LUN: LUN 0 */
        return nyausb_ctl_reply_ram(ctl, &msc->resp[0], 1u);
    case NYAUSB_MSC_REQ_BULK_ONLY_RESET:
        if (nyausb_ctl_is_in(ctl) || ctl->setup.wValue != 0u ||
            ctl->setup.wLength != 0u) {
            return NYAUSB_ERR_STALL;
        }
        return msc_clear_and_rearm(msc);
    default:
        return NYAUSB_ERR_STALL;
    }
}

static nyausb_status_t msc_configured(nyausb_function_t *fn, bool configured)
{
    nyausb_msc_t *msc = (nyausb_msc_t *)fn->ctx;

    msc_session_reset(msc);
    msc->active = 0u;
    if (!configured) {
        return NYAUSB_OK;
    }
    if (msc->ep_in == NULL || msc->ep_out == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    msc->active = 1u;
    msc_arm_cbw(msc);
    return NYAUSB_OK;
}

static void msc_ep_complete(nyausb_function_t *fn, nyausb_ep_t *ep,
                            nyausb_status_t status, uint16_t transferred)
{
    nyausb_msc_t *msc = (nyausb_msc_t *)fn->ctx;

    if (ep == msc->ep_out) {
        msc->out_busy = 0u;
        if (msc->state == MSC_STATE_WAIT_CBW) {
            if (status == NYAUSB_XFER_OK &&
                transferred == (uint16_t)NYAUSB_MSC_CBW_SIZE) {
                msc_process_cbw(msc);
            } else {
                msc_stall(msc);
            }
            return;
        }
        if (msc->state != MSC_STATE_DATA_OUT) {
            return;
        }
        if (status != NYAUSB_XFER_OK || transferred == 0u ||
            (uint32_t)transferred > msc->data_left) {
            msc_stall(msc);
            return;
        }
        msc_store_out_chunk(msc, transferred);
        msc->transferred += (uint32_t)transferred;
        msc->data_left -= (uint32_t)transferred;
        if (msc->data_left == 0u) {
            msc_start_csw(msc);
        } else {
            msc_arm_out_data(msc);
        }
        return;
    }

    if (ep == msc->ep_in) {
        msc->in_busy = 0u;
        if (status != NYAUSB_XFER_OK) {
            msc_stall(msc);
            return;
        }
        if (msc->state == MSC_STATE_DATA_IN) {
            msc->transferred += (uint32_t)msc->tx_len_pending;
            if (msc->data_left > 0u) {
                msc_schedule_in(msc);
            } else {
                msc_finish_in_stage(msc);
            }
        } else if (msc->state == MSC_STATE_DATA_IN_ZLP) {
            msc_start_csw(msc);
        } else if (msc->state == MSC_STATE_SEND_CSW) {
            msc->state = MSC_STATE_WAIT_CBW;
            msc_arm_cbw(msc);
        }
    }
}

static void msc_ep_halt(nyausb_function_t *fn, nyausb_ep_t *ep, bool halted)
{
    nyausb_msc_t *msc = (nyausb_msc_t *)fn->ctx;

    if (halted) {
        if (ep == msc->ep_in) {
            msc->in_busy = 0u;
        } else if (ep == msc->ep_out) {
            msc->out_busy = 0u;
        }
        msc_session_reset(msc);
        return;
    }
    msc_session_reset(msc);
    if (msc->active != 0u) {
        msc_arm_cbw(msc);
    }
}

static const nyausb_function_ops_t msc_ops = {
    msc_declare,
    msc_describe,
    msc_control,
    NULL, /* control_data */
    msc_configured,
    NULL, /* set_interface */
    msc_ep_complete,
    msc_ep_halt,
    NULL, /* sof */
    NULL, /* suspend */
    NULL  /* resume */
};

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

void nyausb_msc_init(nyausb_msc_t *msc, void *user,
                     const nyausb_msc_config_t *config,
                     const nyausb_msc_callbacks_t *callbacks)
{
    if (msc == NULL) {
        return;
    }
    memset(msc, 0, sizeof(*msc));
    msc->function.ops = &msc_ops;
    msc->function.ctx = msc;
    msc->user = user;
    if (config != NULL) {
        msc->config = *config;
    }
    if (callbacks != NULL) {
        msc->callbacks = *callbacks;
    }
}

bool nyausb_msc_is_configured(const nyausb_msc_t *msc)
{
    return msc != NULL && msc->active != 0u;
}
