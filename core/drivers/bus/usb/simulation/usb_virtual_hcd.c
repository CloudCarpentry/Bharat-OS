// SPDX-License-Identifier: MIT
#include "usb_virtual_hcd.h"

static void zero_mem(void *ptr, size_t len)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < len; i++) {
        p[i] = 0u;
    }
}

static uint64_t vhcd_now_ns(void *ctx)
{
    const bh_usb_vhcd_t *hcd = (const bh_usb_vhcd_t *)ctx;
    return hcd->now_ns;
}

static void check_duplicate_addresses(bh_usb_vhcd_t *hcd)
{
    for (uint32_t i = 0u; i < BH_USB_VHCD_MAX_PORTS; i++) {
        if (!hcd->ports[i].connected || !hcd->ports[i].device) {
            continue;
        }
        uint8_t addr_i = hcd->ports[i].device->current_address;
        if (addr_i == 0u) {
            continue;
        }
        for (uint32_t j = i + 1u; j < BH_USB_VHCD_MAX_PORTS; j++) {
            if (!hcd->ports[j].connected || !hcd->ports[j].device) {
                continue;
            }
            if (hcd->ports[j].device->current_address == addr_i) {
                hcd->duplicate_addr_detected = true;
            }
        }
    }
}

static bh_usb_status_t vhcd_reset_port(void *ctx, uint32_t port, bool assert_reset)
{
    bh_usb_vhcd_t *hcd = (bh_usb_vhcd_t *)ctx;
    if (port >= BH_USB_VHCD_MAX_PORTS) {
        return BH_USB_ERR_INVALID_ARG;
    }
    bh_usb_vhcd_port_t *p = &hcd->ports[port];
    if (!p->connected || !p->device) {
        return BH_USB_ERR_DISCONNECTED;
    }
    if (p->device->fail_reset) {
        return BH_USB_ERR_IO;
    }
    hcd->resets++;
    p->reset_active = assert_reset;
    if (assert_reset) {
        bh_usb_vdev_reset(p->device);
    }
    return BH_USB_OK;
}

static bh_usb_status_t vhcd_port_status(void *ctx, uint32_t port,
                                        bh_usb_port_status_t *out_status)
{
    bh_usb_vhcd_t *hcd = (bh_usb_vhcd_t *)ctx;
    if (!out_status || port >= BH_USB_VHCD_MAX_PORTS) {
        return BH_USB_ERR_INVALID_ARG;
    }
    const bh_usb_vhcd_port_t *p = &hcd->ports[port];
    zero_mem(out_status, sizeof(*out_status));
    out_status->connected = p->connected;
    out_status->enabled = p->connected && !p->reset_active;
    out_status->reset_active = p->reset_active;
    out_status->connect_changed = p->connect_changed;
    out_status->speed = (p->connected && p->device) ? p->device->speed : BH_USB_SPEED_UNKNOWN;
    return BH_USB_OK;
}

static bh_usb_vhcd_tx_t *alloc_tx(bh_usb_vhcd_t *hcd)
{
    for (uint32_t i = 0u; i < BH_USB_VHCD_MAX_PENDING; i++) {
        if (!hcd->pending[i].in_use) {
            zero_mem(&hcd->pending[i], sizeof(hcd->pending[i]));
            hcd->pending[i].in_use = true;
            return &hcd->pending[i];
        }
    }
    return NULL;
}

static bh_usb_status_t vhcd_submit_control(void *ctx,
                                           const bh_usb_control_request_t *req,
                                           uint64_t transaction_id)
{
    bh_usb_vhcd_t *hcd = (bh_usb_vhcd_t *)ctx;
    if (!req || req->port >= BH_USB_VHCD_MAX_PORTS || transaction_id == 0u) {
        return BH_USB_ERR_INVALID_ARG;
    }
    bh_usb_vhcd_port_t *p = &hcd->ports[req->port];
    if (!p->connected || !p->device) {
        return BH_USB_ERR_DISCONNECTED;
    }

    bh_usb_vhcd_tx_t *tx = alloc_tx(hcd);
    if (!tx) {
        return BH_USB_ERR_NO_SPACE;
    }

    hcd->submits++;
    hcd->last_tx_id = transaction_id;

    bh_usb_vdev_t *vdev = p->device;
    vdev->tx_seen_count++;

    bool drop = vdev->drop_all_completions;
    if (vdev->drop_next_completion) {
        drop = true;
        vdev->drop_next_completion = false;
    }

    uint16_t transferred = 0u;
    bh_usb_status_t st = BH_USB_OK;
    if (!drop) {
        st = bh_usb_vdev_handle_control(vdev, req, &transferred);
        check_duplicate_addresses(hcd);
    }

    tx->transaction_id = transaction_id;
    tx->port = req->port;
    tx->device_address = req->device_address;
    tx->ready_ns = hcd->now_ns + vdev->transfer_delay_ns;
    tx->status = st;
    tx->bytes_transferred = transferred;
    tx->async_cancel = vdev->async_cancel;
    tx->dropped = drop;
    tx->duplicate_after = vdev->duplicate_completion;
    return BH_USB_IN_PROGRESS;
}

static bh_usb_status_t vhcd_cancel_transfer(void *ctx, uint64_t transaction_id)
{
    bh_usb_vhcd_t *hcd = (bh_usb_vhcd_t *)ctx;
    hcd->cancels++;
    for (uint32_t i = 0u; i < BH_USB_VHCD_MAX_PENDING; i++) {
        bh_usb_vhcd_tx_t *tx = &hcd->pending[i];
        if (tx->in_use && tx->transaction_id == transaction_id) {
            if (tx->async_cancel) {
                tx->cancelled = true;
                tx->status = BH_USB_ERR_CANCELLED;
                tx->bytes_transferred = 0u;
                tx->dropped = false;
                return BH_USB_IN_PROGRESS;
            }
            tx->in_use = false;
            return BH_USB_OK;
        }
    }
    return BH_USB_OK;
}

void bh_usb_vhcd_init(bh_usb_vhcd_t *hcd)
{
    if (!hcd) {
        return;
    }
    zero_mem(hcd, sizeof(*hcd));
    hcd->transport_ops.reset_port = vhcd_reset_port;
    hcd->transport_ops.port_status = vhcd_port_status;
    hcd->transport_ops.submit_control = vhcd_submit_control;
    hcd->transport_ops.cancel_transfer = vhcd_cancel_transfer;
    hcd->clock_ops.now_ns = vhcd_now_ns;
}

bh_usb_status_t bh_usb_vhcd_attach(bh_usb_vhcd_t *hcd, bh_usb_enumerator_t *e,
                                   uint32_t port, bh_usb_vdev_t *vdev)
{
    if (!hcd || !e || !vdev || port >= BH_USB_VHCD_MAX_PORTS) {
        return BH_USB_ERR_INVALID_ARG;
    }
    bh_usb_status_t st = bh_usb_enum_on_port_attach(e, port, vdev->speed);
    if (st != BH_USB_OK) {
        return st;
    }
    bh_usb_vhcd_port_t *p = &hcd->ports[port];
    p->device = vdev;
    p->connected = true;
    p->reset_active = false;
    p->connect_changed = true;
    vdev->tx_seen_count = 0u;
    bh_usb_vdev_reset(vdev);
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_vhcd_detach(bh_usb_vhcd_t *hcd, bh_usb_enumerator_t *e,
                                   uint32_t port)
{
    if (!hcd || !e || port >= BH_USB_VHCD_MAX_PORTS) {
        return BH_USB_ERR_INVALID_ARG;
    }
    bh_usb_vhcd_port_t *p = &hcd->ports[port];
    p->connected = false;
    p->reset_active = false;
    p->connect_changed = true;
    p->device = NULL;
    return bh_usb_enum_on_port_detach(e, port);
}

static void deliver_due_completions(bh_usb_vhcd_t *hcd, bh_usb_enumerator_t *e)
{
    for (uint32_t i = 0u; i < BH_USB_VHCD_MAX_PENDING; i++) {
        bh_usb_vhcd_tx_t *tx = &hcd->pending[i];
        if (!tx->in_use || tx->dropped || tx->cancelled) {
            continue;
        }
        if (hcd->now_ns < tx->ready_ns) {
            continue;
        }

        bh_usb_vdev_t *vdev = hcd->ports[tx->port].device;
        if (vdev && vdev->auto_disconnect_enabled &&
            vdev->tx_seen_count >= vdev->auto_disconnect_after_tx) {
            vdev->auto_disconnect_enabled = false;
            (void)bh_usb_vhcd_detach(hcd, e, tx->port);
            /* If async cancel left it pending, flush later; otherwise drop here. */
            if (!tx->cancelled) {
                tx->in_use = false;
            }
            continue;
        }

        bh_usb_completion_t comp;
        zero_mem(&comp, sizeof(comp));
        comp.transaction_id = tx->transaction_id;
        comp.port = tx->port;
        comp.device_address = tx->device_address;
        comp.status = tx->status;
        comp.bytes_transferred = tx->bytes_transferred;
        bool dup = tx->duplicate_after;
        tx->in_use = false;

        hcd->last_completed = comp;
        hcd->has_last_completed = true;
        hcd->completions_delivered++;
        (void)bh_usb_enum_on_completion(e, &comp);
        if (dup) {
            hcd->completions_delivered++;
            (void)bh_usb_enum_on_completion(e, &comp);
        }
    }
}

void bh_usb_vhcd_advance_ns(bh_usb_vhcd_t *hcd, bh_usb_enumerator_t *e,
                            uint64_t delta_ns)
{
    if (!hcd || !e) {
        return;
    }
    if (UINT64_MAX - hcd->now_ns < delta_ns) {
        hcd->now_ns = UINT64_MAX;
    } else {
        hcd->now_ns += delta_ns;
    }
    deliver_due_completions(hcd, e);
    (void)bh_usb_enum_tick(e);
}

uint32_t bh_usb_vhcd_run_until_settled(bh_usb_vhcd_t *hcd,
                                       bh_usb_enumerator_t *e,
                                       uint64_t step_ns,
                                       uint32_t max_steps)
{
    if (!hcd || !e || step_ns == 0u) {
        return 0u;
    }
    uint32_t steps = 0u;
    for (; steps < max_steps; steps++) {
        bh_usb_vhcd_advance_ns(hcd, e, step_ns);
        bool any_active = false;
        for (uint32_t i = 0u; i < BH_USB_ENUM_MAX_DEVICES; i++) {
            const bh_usb_device_t *d = &e->devices[i];
            if (!d->in_use) {
                continue;
            }
            if (d->state != BH_USB_DEV_CONFIGURED &&
                d->state != BH_USB_DEV_FAILED &&
                d->state != BH_USB_DEV_DISCONNECTED &&
                d->state != BH_USB_DEV_CLEANUP_WAIT) {
                any_active = true;
                break;
            }
        }
        if (!any_active) {
            break;
        }
    }
    return steps;
}

bh_usb_status_t bh_usb_vhcd_inject_completion(bh_usb_vhcd_t *hcd,
                                              bh_usb_enumerator_t *e,
                                              const bh_usb_completion_t *comp)
{
    if (!hcd || !e || !comp) {
        return BH_USB_ERR_INVALID_ARG;
    }
    hcd->completions_delivered++;
    return bh_usb_enum_on_completion(e, comp);
}

void bh_usb_vhcd_flush_cancelled(bh_usb_vhcd_t *hcd, bh_usb_enumerator_t *e)
{
    if (!hcd || !e) {
        return;
    }
    for (uint32_t i = 0u; i < BH_USB_VHCD_MAX_PENDING; i++) {
        bh_usb_vhcd_tx_t *tx = &hcd->pending[i];
        if (tx->in_use && tx->cancelled) {
            bh_usb_completion_t comp;
            zero_mem(&comp, sizeof(comp));
            comp.transaction_id = tx->transaction_id;
            comp.port = tx->port;
            comp.device_address = tx->device_address;
            comp.status = BH_USB_ERR_CANCELLED;
            comp.bytes_transferred = 0u;
            tx->in_use = false;
            hcd->completions_delivered++;
            (void)bh_usb_enum_on_completion(e, &comp);
        }
    }
}

uint32_t bh_usb_vhcd_pending_count(const bh_usb_vhcd_t *hcd)
{
    if (!hcd) {
        return 0u;
    }
    uint32_t count = 0u;
    for (uint32_t i = 0u; i < BH_USB_VHCD_MAX_PENDING; i++) {
        if (hcd->pending[i].in_use) {
            count++;
        }
    }
    return count;
}
