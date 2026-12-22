/*
 * nyausb - portable USB Mass Storage Class function (Bulk-Only Transport).
 *
 * The function implements one MSC interface (class 0x08, subclass 0x06 SCSI
 * transparent, protocol 0x50 Bulk-Only Transport) with one bulk IN and one
 * bulk OUT endpoint. It handles the BOT CBW/Data/CSW protocol and a compact
 * SCSI transparent command set sufficient for a generic block device, using
 * a caller-provided block-device callback interface.
 */
#ifndef NYAUSB_MSC_H
#define NYAUSB_MSC_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/config.h"
#include "nyausb/device.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NYAUSB_MSC_CLASS 0x08u
#define NYAUSB_MSC_SUBCLASS_SCSI 0x06u
#define NYAUSB_MSC_PROTOCOL_BOT 0x50u

#define NYAUSB_MSC_REQ_GET_MAX_LUN 0xFEu
#define NYAUSB_MSC_REQ_BULK_ONLY_RESET 0xFFu

#define NYAUSB_MSC_BULK_PACKET_SIZE 64u
#define NYAUSB_MSC_CBW_SIZE 31u
#define NYAUSB_MSC_CSW_SIZE 13u

/*
 * Block device callbacks. read/write work on byte ranges inside one logical
 * block (offset + len <= block_size); the MSC function splits endpoint
 * packets (up to 64 bytes) into block requests, so no 512-byte staging buffer
 * is needed in the function itself.
 *
 * read is required. write == NULL means read-only media (WRITE(10) fails
 * with DATA PROTECT sense). ready/flush are optional.
 */
typedef struct nyausb_msc_callbacks {
    bool (*ready)(void *user);
    bool (*read)(void *user, uint32_t lba, uint16_t offset, void *buf,
                 uint16_t len);
    bool (*write)(void *user, uint32_t lba, uint16_t offset,
                  const void *buf, uint16_t len);
    void (*flush)(void *user);
} nyausb_msc_callbacks_t;

typedef struct nyausb_msc_config {
    uint32_t block_count; /* number of logical blocks, >= 1 */
    uint16_t block_size;  /* bytes per block, 1..4096 */

    /* INQUIRY strings (ASCII, truncated/padded with spaces; optional). */
    nyausb_rom_t vendor;   /* up to 8 chars */
    nyausb_rom_t product;  /* up to 16 chars */
    nyausb_rom_t revision; /* up to 4 chars */

    /* Optional UTF-8 interface string (size == 0 means no string). */
    nyausb_rom_t interface_string;
} nyausb_msc_config_t;

typedef struct nyausb_msc nyausb_msc_t;

struct nyausb_msc {
    /* Function instance passed to nyausb_init(): &msc->function. */
    nyausb_function_t function;

    void *user;
    nyausb_msc_config_t config;
    nyausb_msc_callbacks_t callbacks;

    /* internal */
    uint8_t interface_string_index;
    uint8_t interface;
    uint8_t active;
    uint8_t state;
    uint8_t csw_status;
    uint8_t sense_key;
    uint8_t asc;
    uint8_t ascq;
    uint8_t host_dir_in;
    uint8_t cmd_dir;
    uint8_t discard_out;
    uint8_t opcode;
    uint8_t out_busy;
    uint8_t in_busy;
    uint8_t tx_len_pending;
    uint8_t cmd[16];
    uint8_t buf[64];
    uint8_t resp[40];
    uint32_t tag;
    uint32_t host_len;
    uint32_t data_total;
    uint32_t data_left;
    uint32_t transferred;
    uint32_t cur_lba;
    uint16_t cur_off;
    nyausb_ep_t *ep_in;
    nyausb_ep_t *ep_out;
};

void nyausb_msc_init(nyausb_msc_t *msc, void *user,
                     const nyausb_msc_config_t *config,
                     const nyausb_msc_callbacks_t *callbacks);

bool nyausb_msc_is_configured(const nyausb_msc_t *msc);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_MSC_H */
