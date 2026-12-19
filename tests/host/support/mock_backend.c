/*
 * Virtual USB controller backend for host tests.
 *
 * The backend never advances a transfer by itself. The virtual host (vhost.c)
 * consumes posted EP0 packets/status or fills/reads endpoint buffers and then
 * pushes the corresponding completion event.
 */
#include <string.h>

#include "mock_backend.h"

static mock_ep_state_t *ep_slot(mock_backend_t *mock, uint8_t addr)
{
    uint8_t num = NYAUSB_EP_ADDR_NUM(addr);
    uint8_t index;

    if (num == 0u) {
        return NULL;
    }
    index = (uint8_t)(num + (NYAUSB_EP_ADDR_IS_IN(addr) ? 16u : 0u));
    return &mock->eps[index];
}

mock_ep_state_t *mock_ep(mock_backend_t *mock, uint8_t addr)
{
    return ep_slot(mock, addr);
}

static void runtime_clear(mock_backend_t *mock)
{
    mock_events_clear(mock);
    memset(mock->eps, 0, sizeof(mock->eps));
    mock->connected = 0u;
    mock->address = 0u;
    mock->event_overflow = 0u;
    mock->ep0_mode = MOCK_EP0_IDLE;
    mock->ep0_tx_len = 0u;
    mock->ep0_rx_buf = NULL;
    mock->ep0_rx_max = 0u;
    mock->ep0_stall_count = 0u;
    mock->set_address_count = 0u;
}

static nyausb_status_t mock_init(void *ctx)
{
    mock_backend_t *mock = (mock_backend_t *)ctx;

    runtime_clear(mock);
    mock->init_count++;
    return NYAUSB_OK;
}

static void mock_deinit(void *ctx)
{
    mock_backend_t *mock = (mock_backend_t *)ctx;

    runtime_clear(mock);
    mock->deinit_count++;
}

static nyausb_status_t mock_info(const void *ctx, nyausb_backend_info_t *info)
{
    const mock_backend_t *mock = (const mock_backend_t *)ctx;

    if (info == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    info->caps = mock->caps;
    info->ep0_max_packet = mock->ep0_max_packet;
    return NYAUSB_OK;
}

static nyausb_status_t mock_set_connected(void *ctx, bool connected)
{
    mock_backend_t *mock = (mock_backend_t *)ctx;

    mock->connected = connected ? 1u : 0u;
    return NYAUSB_OK;
}

static bool mock_poll_event(void *ctx, nyausb_event_t *event)
{
    mock_backend_t *mock = (mock_backend_t *)ctx;

    if (mock->event_count == 0u) {
        return false;
    }
    *event = mock->events[mock->event_head];
    mock->event_head = (uint8_t)((mock->event_head + 1u) % MOCK_EVENT_QUEUE_CAP);
    mock->event_count--;
    return true;
}

static nyausb_status_t mock_ep_reserve(void *ctx, const nyausb_ep_spec_t *spec,
                                       uint8_t *addr)
{
    mock_backend_t *mock = (mock_backend_t *)ctx;
    uint8_t is_in;
    uint8_t limit;
    uint8_t used = 0u;
    uint8_t num;
    uint8_t base;

    if (spec == NULL || addr == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    if (spec->direction != NYAUSB_EP_DIR_OUT &&
        spec->direction != NYAUSB_EP_DIR_IN) {
        return NYAUSB_ERR_INVALID;
    }
    if (spec->type == NYAUSB_EP_TYPE_ISO &&
        (mock->caps & NYAUSB_BACKEND_CAP_ISO) == 0u) {
        return NYAUSB_ERR_UNSUPPORTED;
    }
    is_in = (spec->direction == NYAUSB_EP_DIR_IN) ? 1u : 0u;
    limit = is_in ? mock->max_in : mock->max_out;
    base = is_in ? 16u : 0u;
    for (num = 1u; num <= 15u; num++) {
        if (mock->eps[base + num].reserved != 0u) {
            used++;
        }
    }
    if (used >= limit) {
        return NYAUSB_ERR_NO_MEMORY;
    }
    for (num = 1u; num <= 15u; num++) {
        mock_ep_state_t *slot = &mock->eps[base + num];
        if (slot->reserved == 0u) {
            memset(slot, 0, sizeof(*slot));
            slot->reserved = 1u;
            slot->spec = *spec;
            *addr = is_in ? (uint8_t)(0x80u | num) : num;
            return NYAUSB_OK;
        }
    }
    return NYAUSB_ERR_NO_MEMORY;
}

static void mock_ep_release(void *ctx, uint8_t addr)
{
    mock_backend_t *mock = (mock_backend_t *)ctx;
    mock_ep_state_t *slot = ep_slot(mock, addr);

    if (slot != NULL) {
        memset(slot, 0, sizeof(*slot));
    }
}

static nyausb_status_t mock_ep_enable(void *ctx, uint8_t addr)
{
    mock_backend_t *mock = (mock_backend_t *)ctx;
    mock_ep_state_t *slot = ep_slot(mock, addr);

    if (slot == NULL || slot->reserved == 0u) {
        return NYAUSB_ERR_NOT_FOUND;
    }
    slot->enabled = 1u;
    slot->busy = 0u;
    slot->stalled = 0u;
    return NYAUSB_OK;
}

static void mock_ep_disable(void *ctx, uint8_t addr)
{
    mock_backend_t *mock = (mock_backend_t *)ctx;
    mock_ep_state_t *slot = ep_slot(mock, addr);

    if (slot != NULL && slot->reserved != 0u) {
        slot->enabled = 0u;
        slot->busy = 0u;
        slot->stalled = 0u;
    }
}

static nyausb_status_t mock_ep_set_stall(void *ctx, uint8_t addr, bool stall)
{
    mock_backend_t *mock = (mock_backend_t *)ctx;
    mock_ep_state_t *slot = ep_slot(mock, addr);

    if (slot == NULL || slot->reserved == 0u) {
        return NYAUSB_ERR_NOT_FOUND;
    }
    slot->stalled = stall ? 1u : 0u;
    if (stall) {
        slot->busy = 0u; /* cancel a pending transfer, no completion event */
    }
    return NYAUSB_OK;
}

static nyausb_status_t mock_ep_start_xfer(void *ctx, uint8_t addr, void *buf,
                                          uint16_t len, uint32_t flags)
{
    mock_backend_t *mock = (mock_backend_t *)ctx;
    mock_ep_state_t *slot = ep_slot(mock, addr);

    if (slot == NULL || slot->reserved == 0u || slot->enabled == 0u) {
        return NYAUSB_ERR_STATE;
    }
    if (slot->stalled != 0u) {
        return NYAUSB_ERR_STATE;
    }
    if (slot->busy != 0u) {
        return NYAUSB_ERR_BUSY;
    }
    if (len > 0u && buf == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    slot->buf = buf;
    slot->len = len;
    slot->flags = flags;
    slot->busy = 1u;
    return NYAUSB_OK;
}

static nyausb_status_t mock_ep0_send_packet(void *ctx, const void *data,
                                            uint8_t len)
{
    mock_backend_t *mock = (mock_backend_t *)ctx;

    if (len > mock->ep0_max_packet || len > NYAUSB_EP0_PACKET_MAX ||
        (len > 0u && data == NULL)) {
        return NYAUSB_ERR_INVALID;
    }
    if (len > 0u) {
        memcpy(mock->ep0_tx_buf, data, len);
    }
    mock->ep0_tx_len = len;
    mock->ep0_mode = MOCK_EP0_TX_PACKET;
    return NYAUSB_OK;
}

static nyausb_status_t mock_ep0_recv_packet(void *ctx, void *buf,
                                            uint8_t max_len)
{
    mock_backend_t *mock = (mock_backend_t *)ctx;

    if (buf == NULL || max_len == 0u || max_len > mock->ep0_max_packet) {
        return NYAUSB_ERR_INVALID;
    }
    mock->ep0_rx_buf = (uint8_t *)buf;
    mock->ep0_rx_max = max_len;
    mock->ep0_mode = MOCK_EP0_RX_PACKET;
    return NYAUSB_OK;
}

static nyausb_status_t mock_ep0_status_in(void *ctx)
{
    mock_backend_t *mock = (mock_backend_t *)ctx;
    mock->ep0_mode = MOCK_EP0_STATUS_IN;
    return NYAUSB_OK;
}

static nyausb_status_t mock_ep0_status_out(void *ctx)
{
    mock_backend_t *mock = (mock_backend_t *)ctx;
    mock->ep0_mode = MOCK_EP0_STATUS_OUT;
    return NYAUSB_OK;
}

static void mock_ep0_stall(void *ctx)
{
    mock_backend_t *mock = (mock_backend_t *)ctx;
    mock->ep0_mode = MOCK_EP0_STALLED;
    mock->ep0_stall_count++;
}

static void mock_set_address(void *ctx, uint8_t addr)
{
    mock_backend_t *mock = (mock_backend_t *)ctx;
    mock->address = addr;
    mock->set_address_count++;
}

static const nyausb_backend_ops_t mock_ops = {
    mock_init,
    mock_deinit,
    mock_info,
    mock_set_connected,
    mock_poll_event,
    mock_ep_reserve,
    mock_ep_release,
    mock_ep_enable,
    mock_ep_disable,
    mock_ep_set_stall,
    mock_ep_start_xfer,
    mock_ep0_send_packet,
    mock_ep0_recv_packet,
    mock_ep0_status_in,
    mock_ep0_status_out,
    mock_ep0_stall,
    mock_set_address,
    NULL /* set_address_prepare */
};

nyausb_backend_t *mock_backend_init(mock_backend_t *mock)
{
    memset(mock, 0, sizeof(*mock));
    mock->backend.ops = &mock_ops;
    mock->backend.ctx = mock;
    mock->caps = NYAUSB_BACKEND_CAP_FULL_SPEED |
                 NYAUSB_BACKEND_CAP_REMOTE_WAKEUP;
    mock->ep0_max_packet = 64u;
    mock->max_in = 4u;
    mock->max_out = 4u;
    return &mock->backend;
}

bool mock_event_push(mock_backend_t *mock, const nyausb_event_t *event)
{
    if (mock->event_count >= MOCK_EVENT_QUEUE_CAP) {
        mock->event_overflow++;
        return false;
    }
    mock->events[mock->event_tail] = *event;
    mock->event_tail = (uint8_t)((mock->event_tail + 1u) % MOCK_EVENT_QUEUE_CAP);
    mock->event_count++;
    return true;
}

void mock_events_clear(mock_backend_t *mock)
{
    mock->event_head = 0u;
    mock->event_tail = 0u;
    mock->event_count = 0u;
}

bool mock_ep_complete(mock_backend_t *mock, uint8_t addr, uint8_t status,
                      uint16_t transferred)
{
    mock_ep_state_t *slot = ep_slot(mock, addr);
    nyausb_event_t event;

    if (slot == NULL || slot->busy == 0u) {
        return false;
    }
    slot->busy = 0u;
    memset(&event, 0, sizeof(event));
    event.type = NYAUSB_EVENT_EP_COMPLETE;
    event.u.ep_complete.addr = addr;
    event.u.ep_complete.status = status;
    event.u.ep_complete.transferred = transferred;
    return mock_event_push(mock, &event);
}
