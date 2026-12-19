/*
 * nyausb - portable USB device logic
 *
 * Status codes. nyausb_status_t is deliberately a byte-sized type: enums in
 * C may be int-sized on some targets and are not used for stored values.
 */
#ifndef NYAUSB_ERROR_H
#define NYAUSB_ERROR_H

#include <stdint.h>

typedef uint8_t nyausb_status_t;

enum {
    NYAUSB_OK = 0,
    NYAUSB_ERR_INVALID = 1,     /* malformed argument or configuration */
    NYAUSB_ERR_BUSY = 2,        /* endpoint already has a transfer in flight */
    NYAUSB_ERR_UNSUPPORTED = 3, /* backend/device does not support this */
    NYAUSB_ERR_NO_MEMORY = 4,   /* a static limit or buffer is exhausted */
    NYAUSB_ERR_STATE = 5,       /* operation is not allowed in current state */
    NYAUSB_ERR_IO = 6,          /* backend or data source failed */
    NYAUSB_ERR_FULL = 7,        /* descriptor buffer is full */
    NYAUSB_ERR_NOT_FOUND = 8,   /* endpoint/function/interface not found */
    NYAUSB_ERR_STALL = 9        /* function requests a protocol STALL */
};

/* Completion status delivered by a backend for a transfer. */
enum {
    NYAUSB_XFER_OK = 0,
    NYAUSB_XFER_STALL = 1,
    NYAUSB_XFER_ERROR = 2
};

#endif /* NYAUSB_ERROR_H */
