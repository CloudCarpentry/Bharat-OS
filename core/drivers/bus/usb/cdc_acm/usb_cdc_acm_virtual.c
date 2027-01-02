#include "usb_cdc_acm_virtual.h"

#include <string.h>

static void zero_bytes(void *p, size_t n)
{
    uint8_t *b = (uint8_t *)p;
    for (size_t i = 0u; i < n; i++) b[i] = 0u;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_virtual_init(
    bh_usb_cdc_acm_virtual_t *vdev,
    const bh_usb_cdc_acm_virtual_config_t *config)
{
    if (vdev == NULL || config == NULL || config->echo_buf == NULL || config->echo_cap == 0u) {
        return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    }
    zero_bytes(vdev, sizeof(*vdev));
    vdev->echo_buf = config->echo_buf;
    vdev->echo_cap = config->echo_cap;
    vdev->connected = true;
    vdev->async_delay_ns = config->async_delay_ns;
    vdev->async_cancel_in_progress = config->async_cancel_in_progress;
    return BH_USB_CDC_ACM_STATUS_OK;
}

void bh_usb_cdc_acm_virtual_disconnect(bh_usb_cdc_acm_virtual_t *vdev)
{
    if (vdev == NULL) return;
    vdev->connected = false;
    vdev->disconnects++;
    vdev->pending_valid = false;
    vdev->pending_cancelled = false;
    vdev->echo_count = 0u;
    vdev->echo_head = 0u;
    vdev->echo_tail = 0u;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_virtual_reconnect(bh_usb_cdc_acm_virtual_t *vdev)
{
    if (vdev == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    vdev->connected = true;
    vdev->pending_valid = false;
    vdev->pending_cancelled = false;
    return BH_USB_CDC_ACM_STATUS_OK;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_virtual_reset(bh_usb_cdc_acm_virtual_t *vdev)
{
    if (vdev == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    vdev->echo_count = 0u;
    vdev->echo_head = 0u;
    vdev->echo_tail = 0u;
    vdev->pending_valid = false;
    vdev->pending_cancelled = false;
    vdev->resets++;
    return BH_USB_CDC_ACM_STATUS_OK;
}

void bh_usb_cdc_acm_virtual_advance_ns(bh_usb_cdc_acm_virtual_t *vdev, uint64_t delta_ns)
{
    if (vdev == NULL) return;
    if (UINT64_MAX - vdev->now_ns < delta_ns) {
        vdev->now_ns = UINT64_MAX;
    } else {
        vdev->now_ns += delta_ns;
    }
}

static uint64_t vdev_now(void *ctx)
{
    bh_usb_cdc_acm_virtual_t *vdev = (bh_usb_cdc_acm_virtual_t *)ctx;
    return vdev->now_ns;
}

static bh_usb_cdc_acm_status_t vdev_submit_bulk(void *ctx,
    const bh_usb_cdc_acm_bulk_request_t *req,
    uint64_t transaction_id, size_t *out_transferred)
{
    bh_usb_cdc_acm_virtual_t *vdev = (bh_usb_cdc_acm_virtual_t *)ctx;
    if (vdev == NULL || req == NULL || out_transferred == NULL) {
        return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    }
    *out_transferred = 0u;
    if (!vdev->connected) {
        return BH_USB_CDC_ACM_ERR_DISCONNECTED;
    }
    if (req->length == 0u) {
        return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    }
    if (vdev->inject_transport_status_next != BH_USB_CDC_ACM_STATUS_OK) {
        bh_usb_cdc_acm_status_t st = vdev->inject_transport_status_next;
        vdev->inject_transport_status_next = BH_USB_CDC_ACM_STATUS_OK;
        return st;
    }
    if (vdev->inject_stall_next) {
        vdev->inject_stall_next = false;
        vdev->stalls++;
        return BH_USB_CDC_ACM_ERR_STALLED;
    }
    if (vdev->inject_disconnect_next) {
        vdev->inject_disconnect_next = false;
        bh_usb_cdc_acm_virtual_disconnect(vdev);
        return BH_USB_CDC_ACM_ERR_DISCONNECTED;
    }
    if (vdev->inject_reset_next) {
        vdev->inject_reset_next = false;
        (void)bh_usb_cdc_acm_virtual_reset(vdev);
        return BH_USB_CDC_ACM_ERR_RESET;
    }

    size_t actual = 0u;
    if (req->direction == BH_USB_DIR_OUT) {
        /* Receive bytes into echo buffer (loopback). */
        if (req->out_data == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
        size_t free = vdev->echo_cap - vdev->echo_count;
        size_t to = (req->length < free) ? req->length : free;
        for (size_t i = 0u; i < to; i++) {
            vdev->echo_buf[vdev->echo_head] = req->out_data[i];
            vdev->echo_head = (vdev->echo_head + 1u) % vdev->echo_cap;
            vdev->echo_count++;
        }
        actual = to;
        vdev->commands++;
    } else {
        /* IN: send bytes from echo buffer. */
        if (req->in_data == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
        size_t avail = vdev->echo_count;
        size_t to = (req->length < avail) ? req->length : avail;
        for (size_t i = 0u; i < to; i++) {
            req->in_data[i] = vdev->echo_buf[vdev->echo_tail];
            vdev->echo_tail = (vdev->echo_tail + 1u) % vdev->echo_cap;
            vdev->echo_count--;
        }
        actual = to;
    }

    if (vdev->inject_short_transfer) {
        vdev->inject_short_transfer = false;
        if (actual > vdev->short_transfer_bytes) {
            actual = vdev->short_transfer_bytes;
        }
    }

    if (vdev->async_delay_ns > 0u) {
        if (UINT64_MAX - vdev->now_ns < vdev->async_delay_ns) {
            vdev->pending_ready_ns = UINT64_MAX;
        } else {
            vdev->pending_ready_ns = vdev->now_ns + vdev->async_delay_ns;
        }
        vdev->pending_comp.transaction_id = transaction_id;
        vdev->pending_comp.endpoint_address = req->endpoint_address;
        vdev->pending_comp.direction = req->direction;
        vdev->pending_comp.status = BH_USB_CDC_ACM_STATUS_OK;
        vdev->pending_comp.bytes_transferred = actual;
        vdev->pending_comp.generation = 0u;
        vdev->pending_valid = true;
        vdev->pending_cancelled = false;
        return BH_USB_CDC_ACM_STATUS_IN_PROGRESS;
    }

    *out_transferred = actual;
    return BH_USB_CDC_ACM_STATUS_OK;
}

static bh_usb_cdc_acm_status_t vdev_cancel(void *ctx, uint64_t transaction_id)
{
    bh_usb_cdc_acm_virtual_t *vdev = (bh_usb_cdc_acm_virtual_t *)ctx;
    if (vdev == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    if (!vdev->pending_valid || vdev->pending_comp.transaction_id != transaction_id) {
        return BH_USB_CDC_ACM_STATUS_OK;
    }
    if (vdev->async_cancel_in_progress) {
        vdev->pending_cancelled = true;
        vdev->pending_ready_ns = vdev->now_ns;
        return BH_USB_CDC_ACM_STATUS_IN_PROGRESS;
    }
    vdev->pending_valid = false;
    vdev->pending_cancelled = false;
    return BH_USB_CDC_ACM_STATUS_OK;
}

static bh_usb_cdc_acm_status_t vdev_reset_endpoint(void *ctx, uint8_t ep)
{
    (void)ctx; (void)ep;
    return BH_USB_CDC_ACM_STATUS_OK;
}

static const bh_usb_cdc_acm_transport_ops_t g_vops = {
    .submit_bulk = vdev_submit_bulk,
    .cancel = vdev_cancel,
    .reset_endpoint = vdev_reset_endpoint,
    .now_ns = vdev_now
};

const bh_usb_cdc_acm_transport_ops_t *bh_usb_cdc_acm_virtual_transport_ops(void)
{
    return &g_vops;
}

bool bh_usb_cdc_acm_virtual_take_completion(
    bh_usb_cdc_acm_virtual_t *vdev, uint64_t now_ns,
    bh_usb_cdc_acm_completion_t *out)
{
    if (vdev == NULL || out == NULL) return false;
    if (!vdev->pending_valid || now_ns < vdev->pending_ready_ns) {
        return false;
    }
    *out = vdev->pending_comp;
    if (vdev->pending_cancelled) {
        out->status = BH_USB_CDC_ACM_ERR_CANCELLED;
        out->bytes_transferred = 0u;
    }
    vdev->pending_valid = false;
    vdev->pending_cancelled = false;
    return true;
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_virtual_step(
    bh_usb_cdc_acm_virtual_t *vdev, bh_usb_cdc_acm_device_t *dev)
{
    if (vdev == NULL || dev == NULL) return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    bh_usb_cdc_acm_completion_t comp;
    if (bh_usb_cdc_acm_virtual_take_completion(vdev, vdev->now_ns, &comp)) {
        bh_usb_cdc_acm_status_t st = bh_usb_cdc_acm_on_completion(dev, &comp);
        if (st == BH_USB_CDC_ACM_STATUS_IN_PROGRESS) {
            return st;
        }
    }
    return bh_usb_cdc_acm_tick(dev, vdev->now_ns);
}

bh_usb_cdc_acm_status_t bh_usb_cdc_acm_virtual_inject_completion(
    bh_usb_cdc_acm_virtual_t *vdev, bh_usb_cdc_acm_device_t *dev,
    const bh_usb_cdc_acm_completion_t *comp)
{
    if (vdev == NULL || dev == NULL || comp == NULL) {
        return BH_USB_CDC_ACM_ERR_INVALID_ARG;
    }
    (void)vdev;
    return bh_usb_cdc_acm_on_completion(dev, comp);
}
