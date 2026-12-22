/*
 * nyausb - STM32 USB FS device controller backend (PMA + BTABLE).
 *
 * Portable controller layer for the STM32F1/F0-style "USB FS device"
 * peripheral: 8 endpoint registers (EP0..EP7), a 512-byte Packet Memory Area
 * (PMA) and a buffer descriptor table (BTABLE).
 *
 * EP0 is control-only 64 bytes. Endpoints 1..7 are bulk/interrupt IN or OUT
 * (one direction per endpoint number) using single-buffer PMA slots.
 * Interrupts only record events; FIFO/PMA copies and control data stages are
 * processed in task context through poll_event().
 */
#ifndef NYAUSB_STM32_USB_FS_H
#define NYAUSB_STM32_USB_FS_H

#include <stdint.h>
#include <stdbool.h>

#include "nyausb/nyausb.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NYAUSB_STM32_USB_FS_MAX_EPS 7u
#define NYAUSB_STM32_USB_FS_MAX_PACKET 64u
#define NYAUSB_STM32_USB_FS_PMA_SIZE 512u
#define NYAUSB_STM32_USB_FS_EVENT_QUEUE_SIZE 32u

typedef struct nyausb_stm32_usb_fs_port {
    void *ctx;

    uintptr_t base;        /* USB register block base (0x40005C00) */
    uint16_t pma_size;     /* PMA capacity in port address units (512/1024) */
    /* 0 or 2: STM32F1-style PMA (2-byte units, 16-bit words at 4-byte
     * stride); 1: STM32WB/L4-style byte-addressed packed 16-bit PMA.
     * Also selects 16-bit (1) or 32-bit (2) USB register access. */
    uint8_t pma_access;

    nyausb_status_t (*hw_init)(void *ctx);
    void (*hw_deinit)(void *ctx);
    void (*hw_connect)(void *ctx, bool connected);

    /* Save/restore PRIMASK and disable/enable interrupts. */
    void (*enter_critical)(void *ctx);
    void (*exit_critical)(void *ctx);
} nyausb_stm32_usb_fs_port_t;

typedef struct nyausb_stm32_usb_fs_ep_slot {
    nyausb_ep_spec_t spec;
    uint8_t used;
    uint8_t enabled;
    uint8_t stalled;
    uint8_t zlp_stage;
    uint8_t addr;
    uint8_t busy;
    volatile uint8_t ctr_rx;
    volatile uint8_t ctr_tx;
    uint16_t buf_addr;     /* PMA address in 2-byte units */
    uint16_t xfer_len;
    uint16_t actual;
    uint8_t *out_buf;
} nyausb_stm32_usb_fs_ep_slot_t;

typedef struct nyausb_stm32_usb_fs {
    nyausb_stm32_usb_fs_port_t port;
    uint8_t initialized;
    uint8_t connected;
    uint8_t suspended;
    uint8_t ep0_max_packet;
    uint16_t pma_next;

    /* EP0 state: kinds are 0 none, 1 data, 2 status. */
    uint8_t ep0_in_kind;
    uint8_t ep0_out_kind;
    uint8_t ep0_out_max;
    uint8_t *ep0_out_buf;
    volatile uint8_t ep0_tx_pending;
    volatile uint8_t ep0_out_pending;

    nyausb_stm32_usb_fs_ep_slot_t eps[NYAUSB_STM32_USB_FS_MAX_EPS];
    nyausb_event_t events[NYAUSB_STM32_USB_FS_EVENT_QUEUE_SIZE];
    uint8_t event_head;
    uint8_t event_tail;
    uint8_t event_count;
    uint16_t event_overflow;
} nyausb_stm32_usb_fs_t;

nyausb_backend_t nyausb_stm32_usb_fs_backend(nyausb_stm32_usb_fs_t *usb);

/* Called from the USB low-priority (and optionally high-priority) IRQ. */
void nyausb_stm32_usb_fs_isr(nyausb_stm32_usb_fs_t *usb);

#ifdef __cplusplus
}
#endif

#endif /* NYAUSB_STM32_USB_FS_H */
