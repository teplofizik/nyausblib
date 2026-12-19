/*
 * Virtual USB host for host tests.
 */
#include <string.h>

#include "vhost.h"

static bool push_event(mock_backend_t *mock, const nyausb_event_t *event)
{
    return mock_event_push(mock, event);
}

void vhost_reset(nyausb_device_t *dev, mock_backend_t *mock)
{
    nyausb_event_t event;
    uint8_t i;

    mock_events_clear(mock);
    mock->address = 0u;
    mock->ep0_mode = MOCK_EP0_IDLE;
    mock->ep0_tx_len = 0u;
    mock->ep0_rx_buf = NULL;
    mock->ep0_rx_max = 0u;
    for (i = 0u; i < MOCK_EP_SLOTS; i++) {
        if (mock->eps[i].reserved != 0u) {
            mock->eps[i].enabled = 0u;
            mock->eps[i].busy = 0u;
            mock->eps[i].stalled = 0u;
        }
    }
    memset(&event, 0, sizeof(event));
    event.type = NYAUSB_EVENT_RESET;
    (void)push_event(mock, &event);
    nyausb_task(dev);
}

nyausb_status_t vhost_control(nyausb_device_t *dev, mock_backend_t *mock,
                              uint8_t bmRequestType, uint8_t bRequest,
                              uint16_t wValue, uint16_t wIndex, uint16_t wLength,
                              const void *out_data, uint16_t out_len,
                              vhost_result_t *result)
{
    nyausb_event_t event;
    uint8_t raw[8];
    uint16_t host_total;
    uint16_t host_sent = 0u;
    uint16_t i;

    if (result == NULL || dev == NULL || mock == NULL) {
        return NYAUSB_ERR_INVALID;
    }
    memset(result, 0, sizeof(*result));
    result->status = NYAUSB_ERR_IO;

    if (mock->ep0_mode != MOCK_EP0_IDLE &&
        mock->ep0_mode != MOCK_EP0_STALLED) {
        return NYAUSB_ERR_STATE;
    }
    mock->ep0_mode = MOCK_EP0_IDLE;
    mock->ep0_rx_buf = NULL;
    mock->ep0_rx_max = 0u;

    raw[0] = bmRequestType;
    raw[1] = bRequest;
    raw[2] = (uint8_t)(wValue & 0xFFu);
    raw[3] = (uint8_t)(wValue >> 8);
    raw[4] = (uint8_t)(wIndex & 0xFFu);
    raw[5] = (uint8_t)(wIndex >> 8);
    raw[6] = (uint8_t)(wLength & 0xFFu);
    raw[7] = (uint8_t)(wLength >> 8);

    memset(&event, 0, sizeof(event));
    event.type = NYAUSB_EVENT_SETUP;
    memcpy(event.u.setup.setup, raw, 8u);
    if (!push_event(mock, &event)) {
        return NYAUSB_ERR_NO_MEMORY;
    }
    nyausb_task(dev);

    host_total = out_len;
    if (host_total > wLength) {
        host_total = wLength;
    }

    for (i = 0u; i < 128u; i++) {
        switch (mock->ep0_mode) {
        case MOCK_EP0_STALLED:
            mock->ep0_mode = MOCK_EP0_IDLE;
            result->status = NYAUSB_ERR_STALL;
            return NYAUSB_ERR_STALL;
        case MOCK_EP0_TX_PACKET: {
            uint8_t n = mock->ep0_tx_len;
            if ((uint16_t)result->length + (uint16_t)n >
                (uint16_t)VHOST_DATA_MAX) {
                return NYAUSB_ERR_FULL;
            }
            if (n > 0u) {
                memcpy(result->data + result->length, mock->ep0_tx_buf, n);
            }
            if (result->packet_count >= VHOST_PACKET_MAX) {
                return NYAUSB_ERR_FULL;
            }
            result->packet_lengths[result->packet_count++] = n;
            result->length = (uint16_t)(result->length + n);
            mock->ep0_mode = MOCK_EP0_IDLE;
            memset(&event, 0, sizeof(event));
            event.type = NYAUSB_EVENT_EP0_TX_DONE;
            (void)push_event(mock, &event);
            nyausb_task(dev);
            break;
        }
        case MOCK_EP0_RX_PACKET: {
            uint8_t *dst = mock->ep0_rx_buf;
            uint8_t max_len = mock->ep0_rx_max;
            uint16_t remaining = (uint16_t)(host_total - host_sent);
            uint16_t chunk = remaining;
            if (chunk > max_len) {
                chunk = max_len;
            }
            if (dst == NULL || chunk > max_len) {
                return NYAUSB_ERR_IO;
            }
            if (chunk > 0u) {
                memcpy(dst, ((const uint8_t *)out_data) + host_sent, chunk);
            }
            host_sent = (uint16_t)(host_sent + chunk);
            mock->ep0_mode = MOCK_EP0_IDLE;
            mock->ep0_rx_buf = NULL;
            mock->ep0_rx_max = 0u;
            memset(&event, 0, sizeof(event));
            event.type = NYAUSB_EVENT_EP0_RX_DONE;
            event.u.ep0_rx.len = chunk;
            (void)push_event(mock, &event);
            nyausb_task(dev);
            break;
        }
        case MOCK_EP0_STATUS_IN:
        case MOCK_EP0_STATUS_OUT:
            mock->ep0_mode = MOCK_EP0_IDLE;
            memset(&event, 0, sizeof(event));
            event.type = NYAUSB_EVENT_EP0_STATUS_DONE;
            (void)push_event(mock, &event);
            nyausb_task(dev);
            result->status = NYAUSB_OK;
            return NYAUSB_OK;
        case MOCK_EP0_IDLE:
        default:
            return NYAUSB_ERR_IO;
        }
    }
    return NYAUSB_ERR_IO;
}

bool vhost_ep_out(nyausb_device_t *dev, mock_backend_t *mock, uint8_t addr,
                  const uint8_t *data, uint16_t len, uint8_t status,
                  uint16_t *transferred)
{
    mock_ep_state_t *slot = mock_ep(mock, addr);
    uint16_t actual = len;

    if (slot == NULL || slot->reserved == 0u || slot->enabled == 0u ||
        slot->busy == 0u || slot->stalled != 0u ||
        NYAUSB_EP_ADDR_IS_IN(addr)) {
        return false;
    }
    if (status == NYAUSB_XFER_OK) {
        if (actual > slot->len) {
            actual = slot->len;
        }
        if (actual > 0u && data == NULL) {
            return false;
        }
        if (actual > 0u) {
            memcpy(slot->buf, data, actual);
        }
    } else {
        actual = 0u;
    }
    if (!mock_ep_complete(mock, addr, status, actual)) {
        return false;
    }
    nyausb_task(dev);
    if (transferred != NULL) {
        *transferred = actual;
    }
    return true;
}

bool vhost_ep_in(nyausb_device_t *dev, mock_backend_t *mock, uint8_t addr,
                 uint8_t *out, uint16_t out_cap, uint8_t status,
                 uint16_t *transferred)
{
    mock_ep_state_t *slot = mock_ep(mock, addr);
    uint16_t actual = 0u;

    if (slot == NULL || slot->reserved == 0u || slot->enabled == 0u ||
        slot->busy == 0u || slot->stalled != 0u ||
        !NYAUSB_EP_ADDR_IS_IN(addr)) {
        return false;
    }
    if (status == NYAUSB_XFER_OK) {
        actual = slot->len;
        if (actual > out_cap || (actual > 0u && out == NULL)) {
            return false;
        }
        if (actual > 0u) {
            memcpy(out, slot->buf, actual);
        }
    }
    if (!mock_ep_complete(mock, addr, status, actual)) {
        return false;
    }
    nyausb_task(dev);
    if (transferred != NULL) {
        *transferred = actual;
    }
    return true;
}

bool vhost_sof(nyausb_device_t *dev, mock_backend_t *mock, uint16_t frame)
{
    nyausb_event_t event;

    memset(&event, 0, sizeof(event));
    event.type = NYAUSB_EVENT_SOF;
    event.u.sof.frame = frame;
    if (!push_event(mock, &event)) {
        return false;
    }
    nyausb_task(dev);
    return true;
}
