/*
 * nyausb - control request response helpers (function-facing API).
 */
#include <stddef.h>

#include "nyausb/control.h"

nyausb_status_t nyausb_ctl_reply_rom(nyausb_control_t *ctl,
                                     const nyausb_rom_t *source, uint16_t len)
{
    if (ctl == NULL || ctl->action != NYAUSB_CTL_ACTION_NONE) {
        return NYAUSB_ERR_INVALID;
    }
    if ((ctl->setup.bmRequestType & NYAUSB_REQ_DIR_MASK) == 0u ||
        ctl->setup.wLength == 0u) {
        return NYAUSB_ERR_INVALID;
    }
    if (len > 0u) {
        if (source == NULL || source->read == NULL || source->size < len) {
            return NYAUSB_ERR_INVALID;
        }
        ctl->source = *source;
    } else {
        ctl->source = nyausb_rom_empty();
    }
    ctl->source_len = len;
    ctl->action = NYAUSB_CTL_ACTION_REPLY;
    return NYAUSB_OK;
}

nyausb_status_t nyausb_ctl_reply_ram(nyausb_control_t *ctl,
                                     const void *data, uint16_t len)
{
    nyausb_rom_t rom;

    if (len > 0u && data == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    rom = nyausb_rom_ram(data, len);
    return nyausb_ctl_reply_rom(ctl, &rom, len);
}

nyausb_status_t nyausb_ctl_receive(nyausb_control_t *ctl,
                                   void *buf, uint16_t capacity)
{
    if (ctl == NULL || ctl->action != NYAUSB_CTL_ACTION_NONE) {
        return NYAUSB_ERR_INVALID;
    }
    if ((ctl->setup.bmRequestType & NYAUSB_REQ_DIR_MASK) != 0u ||
        ctl->setup.wLength == 0u) {
        return NYAUSB_ERR_INVALID;
    }
    if (buf == NULL || capacity < ctl->setup.wLength) {
        return NYAUSB_ERR_INVALID;
    }
    ctl->out_buf = (uint8_t *)buf;
    ctl->out_capacity = capacity;
    ctl->action = NYAUSB_CTL_ACTION_RECEIVE;
    return NYAUSB_OK;
}
