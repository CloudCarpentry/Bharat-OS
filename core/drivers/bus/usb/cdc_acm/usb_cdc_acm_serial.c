#include "usb_cdc_acm_serial.h"

#include <string.h>

static uint64_t next_txn_id = 1u;

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_device_init(
    bh_usb_cdc_acm_device_t *dev,
    const bh_usb_cdc_acm_device_config_t *cfg,
    const bh_usb_cdc_acm_transport_ops_t *transport,
    void *transport_ctx)
{
    if (dev == NULL || cfg == NULL || transport == NULL) {
        return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    }
    if (cfg->tx_buf == NULL || cfg->rx_buf == NULL ||
        cfg->tx_stage == NULL || cfg->rx_stage == NULL) {
        return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    }
    if (cfg->tx_cap == 0u || cfg->rx_cap == 0u ||
        cfg->tx_stage_cap == 0u || cfg->rx_stage_cap == 0u) {
        return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    }

    memset(dev, 0, sizeof(*dev));
    dev->control_iface = cfg->control_iface;
    dev->data_iface = cfg->data_iface;
    dev->bulk_in = cfg->bulk_in;
    dev->bulk_out = cfg->bulk_out;
    dev->tx_buf = cfg->tx_buf;
    dev->tx_cap = cfg->tx_cap;
    dev->rx_buf = cfg->rx_buf;
    dev->rx_cap = cfg->rx_cap;
    dev->tx_stage = cfg->tx_stage;
    dev->tx_stage_cap = cfg->tx_stage_cap;
    dev->rx_stage = cfg->rx_stage;
    dev->rx_stage_cap = cfg->rx_stage_cap;
    dev->timeout_ns = cfg->timeout_ns;
    dev->transport = transport;
    dev->transport_ctx = transport_ctx;
    dev->connected = false;
    dev->generation = 1u;
    dev->line_coding.dwDTERate = 115200u;
    dev->line_coding.bCharFormat = BH_USB_CDC_ACM_STOP_1;
    dev->line_coding.bParityType = BH_USB_CDC_ACM_PARITY_NONE;
    dev->line_coding.bDataBits = 8u;
    dev->line_coding_valid = true;
    return BH_USB_CDC_ACM_STATUS_OK;
}

void bh_usb_cdc_acm_device_connect(bh_usb_cdc_acm_device_t *dev)
{
    if (dev == NULL) return;
    dev->connected = true;
    dev->generation++;
    if (dev->generation == 0u) dev->generation = 1u;
}

void bh_usb_cdc_acm_device_disconnect(bh_usb_cdc_acm_device_t *dev)
{
    if (dev == NULL) return;
    dev->connected = false;
    dev->generation++;
    if (dev->generation == 0u) dev->generation = 1u;
    /* Fail in-flight transfers. */
    dev->tx_busy = false;
    dev->rx_busy = false;
    dev->tx_has_deadline = false;
    dev->rx_has_deadline = false;
    dev->tx_count = 0u;
    dev->tx_head = 0u;
    dev->tx_tail = 0u;
    dev->rx_count = 0u;
    dev->rx_head = 0u;
    dev->rx_tail = 0u;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_device_reset(bh_usb_cdc_acm_device_t *dev)
{
    if (dev == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    dev->generation++;
    if (dev->generation == 0u) dev->generation = 1u;
    dev->tx_busy = false;
    dev->rx_busy = false;
    dev->tx_has_deadline = false;
    dev->rx_has_deadline = false;
    dev->tx_count = 0u;
    dev->tx_head = 0u;
    dev->tx_tail = 0u;
    dev->rx_count = 0u;
    dev->rx_head = 0u;
    dev->rx_tail = 0u;
    return BH_USB_CDC_ACM_STATUS_OK;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_set_line_coding(
    bh_usb_cdc_acm_device_t *dev, const bh_usb_cdc_acm_line_coding_t *lc)
{
    if (dev == NULL || lc == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    if (bh_usb_cdc_acm_line_coding_validate(lc) != BH_USB_CDC_ACM_STATUS_OK) {
        return BH_USB_CDC_ACM_ERR_LINE_CODING;
    }
    dev->line_coding = *lc;
    dev->line_coding_valid = true;
    return BH_USB_CDC_ACM_STATUS_OK;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_get_line_coding(
    bh_usb_cdc_acm_device_t *dev, bh_usb_cdc_acm_line_coding_t *out)
{
    if (dev == NULL || out == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    if (!dev->line_coding_valid) return BH_USB_CDC_ACM_ERR_BAD_STATE;
    *out = dev->line_coding;
    return BH_USB_CDC_ACM_STATUS_OK;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_set_control_line_state(
    bh_usb_cdc_acm_device_t *dev, uint16_t state)
{
    if (dev == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    dev->control_line_state = state;
    return BH_USB_CDC_ACM_STATUS_OK;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_send_break(
    bh_usb_cdc_acm_device_t *dev, uint16_t duration_ms)
{
    if (dev == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    dev->break_duration_ms = duration_ms;
    return BH_USB_CDC_ACM_STATUS_OK;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_update_serial_state(
    bh_usb_cdc_acm_device_t *dev, uint16_t state)
{
    if (dev == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    dev->serial_state = state;
    return BH_USB_CDC_ACM_STATUS_OK;
}

size_t bh_usb_cdc_acm_tx_free(const bh_usb_cdc_acm_device_t *dev)
{
    if (dev == NULL) return 0u;
    return dev->tx_cap - dev->tx_count;
}

size_t bh_usb_cdc_acm_rx_available(const bh_usb_cdc_acm_device_t *dev)
{
    if (dev == NULL) return 0u;
    return dev->rx_count;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_tx_enqueue(
    bh_usb_cdc_acm_device_t *dev, const uint8_t *data, size_t len, size_t *out_enqueued)
{
    if (dev == NULL || data == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    if (out_enqueued) *out_enqueued = 0u;
    if (len == 0u) return BH_USB_CDC_ACM_STATUS_OK;
    size_t free = dev->tx_cap - dev->tx_count;
    size_t to = (len < free) ? len : free;
    if (to == 0u) return BH_USB_CDC_ACM_ERR_NO_SPACE;
    for (size_t i = 0u; i < to; i++) {
        dev->tx_buf[dev->tx_head] = data[i];
        dev->tx_head = (dev->tx_head + 1u) % dev->tx_cap;
        dev->tx_count++;
    }
    if (out_enqueued) *out_enqueued = to;
    return (to == len) ? BH_USB_CDC_ACM_STATUS_OK : BH_USB_CDC_ACM_ERR_NO_SPACE;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_rx_dequeue(
    bh_usb_cdc_acm_device_t *dev, uint8_t *buf, size_t len, size_t *out_dequeued)
{
    if (dev == NULL || buf == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    if (out_dequeued) *out_dequeued = 0u;
    if (len == 0u) return BH_USB_CDC_ACM_STATUS_OK;
    size_t avail = dev->rx_count;
    size_t to = (len < avail) ? len : avail;
    if (to == 0u) return BH_USB_CDC_ACM_STATUS_OK;
    for (size_t i = 0u; i < to; i++) {
        buf[i] = dev->rx_buf[dev->rx_tail];
        dev->rx_tail = (dev->rx_tail + 1u) % dev->rx_cap;
        dev->rx_count--;
    }
    if (out_dequeued) *out_dequeued = to;
    return BH_USB_CDC_ACM_STATUS_OK;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_tx_flush(
    bh_usb_cdc_acm_device_t *dev, uint64_t *out_txn_id)
{
    if (dev == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    if (!dev->connected) return BH_USB_CDC_ACM_ERR_DISCONNECTED;
    if (dev->tx_busy) return BH_USB_CDC_ACM_ERR_BUSY;
    if (dev->tx_count == 0u) {
        if (out_txn_id) *out_txn_id = 0u;
        return BH_USB_CDC_ACM_STATUS_OK;
    }
    size_t chunk = dev->tx_count;
    if (chunk > dev->tx_stage_cap) chunk = dev->tx_stage_cap;
    if (chunk > (size_t)BH_USB_CDC_ACM_MAX_TRANSFER_BYTES) chunk = BH_USB_CDC_ACM_MAX_TRANSFER_BYTES;
    /* Copy from ring to stage. */
    size_t idx = dev->tx_tail;
    for (size_t i = 0u; i < chunk; i++) {
        dev->tx_stage[i] = dev->tx_buf[idx];
        idx = (idx + 1u) % dev->tx_cap;
    }
    dev->tx_stage_len = chunk;

    uint64_t txn = next_txn_id++;
    if (next_txn_id == 0u) next_txn_id = 1u;
    bh_usb_cdc_acm_bulk_request_t req;
    req.endpoint_address = dev->bulk_out.bEndpointAddress;
    req.direction = BH_USB_DIR_OUT;
    req.out_data = dev->tx_stage;
    req.in_data = NULL;
    req.length = chunk;

    size_t transferred = 0u;
    bh_usb_cdc_acm_status_t st = dev->transport->submit_bulk(dev->transport_ctx, &req, txn, &transferred);
    if (st == BH_USB_CDC_ACM_STATUS_OK) {
        /* Synchronous completion. */
        for (size_t i = 0u; i < transferred; i++) {
            dev->tx_tail = (dev->tx_tail + 1u) % dev->tx_cap;
            dev->tx_count--;
        }
        dev->bytes_tx += transferred;
        dev->tx_transfers++;
        if (out_txn_id) *out_txn_id = 0u;
        return BH_USB_CDC_ACM_STATUS_OK;
    }
    if (st == BH_USB_CDC_ACM_STATUS_IN_PROGRESS) {
        dev->tx_busy = true;
        dev->tx_txn = txn;
        dev->tx_gen = dev->generation;
        if (dev->timeout_ns > 0u && dev->transport->now_ns != NULL) {
            uint64_t now = dev->transport->now_ns(dev->transport_ctx);
            dev->tx_deadline = now + dev->timeout_ns;
            dev->tx_has_deadline = true;
        } else {
            dev->tx_has_deadline = false;
        }
        if (out_txn_id) *out_txn_id = txn;
        return BH_USB_CDC_ACM_STATUS_IN_PROGRESS;
    }
    return st;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_rx_request(
    bh_usb_cdc_acm_device_t *dev, size_t len, uint64_t *out_txn_id)
{
    if (dev == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    if (!dev->connected) return BH_USB_CDC_ACM_ERR_DISCONNECTED;
    if (dev->rx_busy) return BH_USB_CDC_ACM_ERR_BUSY;
    if (len == 0u) {
        if (out_txn_id) *out_txn_id = 0u;
        return BH_USB_CDC_ACM_STATUS_OK;
    }
    size_t cap = len;
    if (cap > dev->rx_stage_cap) cap = dev->rx_stage_cap;
    if (cap > (size_t)BH_USB_CDC_ACM_MAX_TRANSFER_BYTES) cap = BH_USB_CDC_ACM_MAX_TRANSFER_BYTES;
    if (cap == 0u) return BH_USB_CDC_ACM_ERR_INVALID_ARG;

    uint64_t txn = next_txn_id++;
    if (next_txn_id == 0u) next_txn_id = 1u;
    bh_usb_cdc_acm_bulk_request_t req;
    req.endpoint_address = dev->bulk_in.bEndpointAddress;
    req.direction = BH_USB_DIR_IN;
    req.out_data = NULL;
    req.in_data = dev->rx_stage;
    req.length = cap;

    dev->rx_req_len = cap;
    size_t transferred = 0u;
    bh_usb_cdc_acm_status_t st = dev->transport->submit_bulk(dev->transport_ctx, &req, txn, &transferred);
    if (st == BH_USB_CDC_ACM_STATUS_OK) {
        /* Append received bytes to rx ring. */
        size_t free = dev->rx_cap - dev->rx_count;
        size_t to = (transferred < free) ? transferred : free;
        for (size_t i = 0u; i < to; i++) {
            dev->rx_buf[dev->rx_head] = dev->rx_stage[i];
            dev->rx_head = (dev->rx_head + 1u) % dev->rx_cap;
            dev->rx_count++;
        }
        dev->bytes_rx += transferred;
        dev->rx_transfers++;
        if (out_txn_id) *out_txn_id = 0u;
        return BH_USB_CDC_ACM_STATUS_OK;
    }
    if (st == BH_USB_CDC_ACM_STATUS_IN_PROGRESS) {
        dev->rx_busy = true;
        dev->rx_txn = txn;
        dev->rx_gen = dev->generation;
        if (dev->timeout_ns > 0u && dev->transport->now_ns != NULL) {
            uint64_t now = dev->transport->now_ns(dev->transport_ctx);
            dev->rx_deadline = now + dev->timeout_ns;
            dev->rx_has_deadline = true;
        } else {
            dev->rx_has_deadline = false;
        }
        if (out_txn_id) *out_txn_id = txn;
        return BH_USB_CDC_ACM_STATUS_IN_PROGRESS;
    }
    return st;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_on_completion(
    bh_usb_cdc_acm_device_t *dev, const bh_usb_cdc_acm_completion_t *comp)
{
    if (dev == NULL || comp == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    if (comp->transaction_id == 0u) return BH_USB_CDC_ACM_ERR_INVALID_ARG;

    if (dev->tx_busy && comp->transaction_id == dev->tx_txn) {
        if (comp->generation != 0u && comp->generation != dev->tx_gen) {
            return BH_USB_CDC_ACM_ERR_STALE;
        }
        if (dev->generation != dev->tx_gen) {
            dev->tx_busy = false;
            dev->tx_has_deadline = false;
            return BH_USB_CDC_ACM_ERR_STALE;
        }
        dev->tx_busy = false;
        dev->tx_has_deadline = false;
        if (comp->status == BH_USB_CDC_ACM_STATUS_OK) {
            size_t t = comp->bytes_transferred;
            if (t > dev->tx_stage_len) t = dev->tx_stage_len;
            for (size_t i = 0u; i < t; i++) {
                dev->tx_tail = (dev->tx_tail + 1u) % dev->tx_cap;
                dev->tx_count--;
            }
            dev->bytes_tx += t;
            dev->tx_transfers++;
        }
        return comp->status;
    }

    if (dev->rx_busy && comp->transaction_id == dev->rx_txn) {
        if (comp->generation != 0u && comp->generation != dev->rx_gen) {
            return BH_USB_CDC_ACM_ERR_STALE;
        }
        if (dev->generation != dev->rx_gen) {
            dev->rx_busy = false;
            dev->rx_has_deadline = false;
            return BH_USB_CDC_ACM_ERR_STALE;
        }
        dev->rx_busy = false;
        dev->rx_has_deadline = false;
        if (comp->status == BH_USB_CDC_ACM_STATUS_OK) {
            size_t t = comp->bytes_transferred;
            size_t free = dev->rx_cap - dev->rx_count;
            size_t to = (t < free) ? t : free;
            for (size_t i = 0u; i < to; i++) {
                dev->rx_buf[dev->rx_head] = dev->rx_stage[i];
                dev->rx_head = (dev->rx_head + 1u) % dev->rx_cap;
                dev->rx_count++;
            }
            dev->bytes_rx += to;
            dev->rx_transfers++;
        }
        return comp->status;
    }

    return BH_USB_CDC_ACM_ERR_STALE;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_tick(
    bh_usb_cdc_acm_device_t *dev, uint64_t now_ns)
{
    if (dev == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    bh_usb_cdc_acm_status_t r = BH_USB_CDC_ACM_STATUS_OK;

    if (dev->tx_busy && dev->tx_has_deadline && now_ns >= dev->tx_deadline) {
        if (dev->transport->cancel != NULL) {
            bh_usb_cdc_acm_status_t cs = dev->transport->cancel(dev->transport_ctx, dev->tx_txn);
            if (cs == BH_USB_CDC_ACM_STATUS_OK) {
                dev->tx_busy = false;
                dev->tx_has_deadline = false;
                r = BH_USB_CDC_ACM_ERR_TIMEOUT;
            } else if (cs == BH_USB_CDC_ACM_STATUS_IN_PROGRESS) {
                r = BH_USB_CDC_ACM_STATUS_IN_PROGRESS;
            }
        }
    }
    if (dev->rx_busy && dev->rx_has_deadline && now_ns >= dev->rx_deadline) {
        if (dev->transport->cancel != NULL) {
            bh_usb_cdc_acm_status_t cs = dev->transport->cancel(dev->transport_ctx, dev->rx_txn);
            if (cs == BH_USB_CDC_ACM_STATUS_OK) {
                dev->rx_busy = false;
                dev->rx_has_deadline = false;
                if (r == BH_USB_CDC_ACM_STATUS_OK) r = BH_USB_CDC_ACM_ERR_TIMEOUT;
            } else if (cs == BH_USB_CDC_ACM_STATUS_IN_PROGRESS) {
                if (r == BH_USB_CDC_ACM_STATUS_OK) r = BH_USB_CDC_ACM_STATUS_IN_PROGRESS;
            }
        }
    }
    return r;
}

/* Manager. */
bh_usb_cdc_acm_status_t bh_usb_cdc_acm_manager_init(bh_usb_cdc_acm_manager_t *mgr)
{
    if (mgr == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    memset(mgr, 0, sizeof(*mgr));
    return BH_USB_CDC_ACM_STATUS_OK;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_manager_add(bh_usb_cdc_acm_manager_t *mgr,
                                                   bh_usb_cdc_acm_device_t *dev)
{
    if (mgr == NULL || dev == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    if (mgr->count >= BH_USB_CDC_ACM_MAX_DEVICES) return BH_USB_CDC_ACM_ERR_NO_SPACE;
    for (uint8_t i = 0u; i < mgr->count; i++) {
        if (mgr->devices[i] == dev) return BH_USB_CDC_ACM_ERR_BAD_STATE;
    }
    mgr->devices[mgr->count++] = dev;
    return BH_USB_CDC_ACM_STATUS_OK;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_manager_remove(bh_usb_cdc_acm_manager_t *mgr,
                                                      bh_usb_cdc_acm_device_t *dev)
{
    if (mgr == NULL || dev == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    for (uint8_t i = 0u; i < mgr->count; i++) {
        if (mgr->devices[i] == dev) {
            for (uint8_t j = i; j + 1u < mgr->count; j++) {
                mgr->devices[j] = mgr->devices[j + 1u];
            }
            mgr->devices[--mgr->count] = NULL;
            return BH_USB_CDC_ACM_STATUS_OK;
        }
    }
    return BH_USB_CDC_ACM_ERR_NO_DEVICE;
}
