// SPDX-License-Identifier: MIT
#include "usb_enum.h"
#include "usb_control.h"
#include "usb_descriptor_iterator.h"

static void zero_bytes(void *ptr, size_t len)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < len; i++) {
        p[i] = 0u;
    }
}

static bool mps0_valid_for_speed(uint8_t mps0, bh_usb_speed_t speed)
{
    switch (speed) {
    case BH_USB_SPEED_LOW:
        return mps0 == 8u;
    case BH_USB_SPEED_FULL:
        return mps0 == 8u || mps0 == 16u || mps0 == 32u || mps0 == 64u;
    case BH_USB_SPEED_HIGH:
        return mps0 == 64u;
    case BH_USB_SPEED_UNKNOWN:
        return false;
    }
    return false;
}

static uint64_t read_now_ns(const bh_usb_enumerator_t *e)
{
    return e->clock->now_ns(e->clock_ctx);
}

static uint64_t add_sat_u64(uint64_t a, uint64_t b)
{
    if (UINT64_MAX - a < b) {
        return UINT64_MAX;
    }
    return a + b;
}

bh_usb_status_t bh_usb_validate_device_for_speed(const bh_usb_device_desc_t *dev,
                                                 bh_usb_speed_t speed)
{
    if (!dev) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (speed == BH_USB_SPEED_UNKNOWN) {
        return BH_USB_ERR_UNSUPPORTED;
    }
    if (!mps0_valid_for_speed(dev->bMaxPacketSize0, speed)) {
        return BH_USB_ERR_DESCRIPTOR;
    }
    if (speed == BH_USB_SPEED_HIGH && dev->bcdUSB < BH_USB_BCD_2_0) {
        return BH_USB_ERR_DESCRIPTOR;
    }
    return BH_USB_OK;
}

static bh_usb_status_t validate_endpoint_for_speed(const bh_usb_endpoint_desc_t *ep,
                                                   bh_usb_speed_t speed)
{
    switch (speed) {
    case BH_USB_SPEED_LOW:
        /* USB 2.0 5.6.3 / 5.7.3 / 5.8.3: LS supports control and interrupt <= 8B only. */
        if (ep->transfer_type != BH_USB_TRANSFER_INTERRUPT) {
            return BH_USB_ERR_DESCRIPTOR;
        }
        if (ep->max_packet_size > 8u || ep->additional_transactions != 0u) {
            return BH_USB_ERR_DESCRIPTOR;
        }
        return BH_USB_OK;

    case BH_USB_SPEED_FULL:
        if (ep->additional_transactions != 0u) {
            return BH_USB_ERR_DESCRIPTOR;
        }
        switch (ep->transfer_type) {
        case BH_USB_TRANSFER_BULK:
            if (ep->max_packet_size != 8u && ep->max_packet_size != 16u &&
                ep->max_packet_size != 32u && ep->max_packet_size != 64u) {
                return BH_USB_ERR_DESCRIPTOR;
            }
            return BH_USB_OK;
        case BH_USB_TRANSFER_INTERRUPT:
            if (ep->max_packet_size > 64u) {
                return BH_USB_ERR_DESCRIPTOR;
            }
            return BH_USB_OK;
        case BH_USB_TRANSFER_ISOCHRONOUS:
            if (ep->max_packet_size > 1023u) {
                return BH_USB_ERR_DESCRIPTOR;
            }
            return BH_USB_OK;
        case BH_USB_TRANSFER_CONTROL:
            return BH_USB_ERR_DESCRIPTOR;
        }
        return BH_USB_ERR_DESCRIPTOR;

    case BH_USB_SPEED_HIGH:
        switch (ep->transfer_type) {
        case BH_USB_TRANSFER_BULK:
            if (ep->max_packet_size != 512u || ep->additional_transactions != 0u) {
                return BH_USB_ERR_DESCRIPTOR;
            }
            return BH_USB_OK;
        case BH_USB_TRANSFER_INTERRUPT:
        case BH_USB_TRANSFER_ISOCHRONOUS:
            if (ep->max_packet_size > 1024u || ep->additional_transactions > 2u) {
                return BH_USB_ERR_DESCRIPTOR;
            }
            if (ep->bInterval < 1u || ep->bInterval > 16u) {
                return BH_USB_ERR_DESCRIPTOR;
            }
            return BH_USB_OK;
        case BH_USB_TRANSFER_CONTROL:
            return BH_USB_ERR_DESCRIPTOR;
        }
        return BH_USB_ERR_DESCRIPTOR;

    case BH_USB_SPEED_UNKNOWN:
        return BH_USB_ERR_UNSUPPORTED;
    }
    return BH_USB_ERR_UNSUPPORTED;
}

bh_usb_status_t bh_usb_validate_config_for_speed(const uint8_t *buf, size_t len,
                                                 bh_usb_speed_t speed)
{
    if (!buf || len < BH_USB_DESC_CONFIGURATION_SIZE) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (speed == BH_USB_SPEED_UNKNOWN) {
        return BH_USB_ERR_UNSUPPORTED;
    }

    bh_usb_config_desc_t cfg;
    if (bh_usb_parse_config_desc(buf, len, &cfg) != BH_USB_DESC_OK) {
        return BH_USB_ERR_DESCRIPTOR;
    }
    if (len < cfg.wTotalLength) {
        return BH_USB_ERR_DESCRIPTOR;
    }

    bh_usb_descriptor_iter_t iter;
    if (bh_usb_descriptor_iter_init(&iter, buf, cfg.wTotalLength) != BH_USB_DESC_OK) {
        return BH_USB_ERR_DESCRIPTOR;
    }

    bh_usb_descriptor_view_t view;
    bh_usb_desc_status_t st;
    while ((st = bh_usb_descriptor_iter_next(&iter, &view)) == BH_USB_DESC_OK) {
        if (view.bDescriptorType == BH_USB_DESC_TYPE_ENDPOINT) {
            bh_usb_endpoint_desc_t ep;
            if (bh_usb_parse_endpoint_desc(view.raw, view.raw_length, &ep) != BH_USB_DESC_OK) {
                return BH_USB_ERR_DESCRIPTOR;
            }
            bh_usb_status_t ep_st = validate_endpoint_for_speed(&ep, speed);
            if (ep_st != BH_USB_OK) {
                return ep_st;
            }
        }
    }
    if (st != BH_USB_DESC_END) {
        return BH_USB_ERR_DESCRIPTOR;
    }
    return BH_USB_OK;
}

bh_usb_enum_config_t bh_usb_enum_default_config(void)
{
    bh_usb_enum_config_t cfg;
    cfg.debounce_ns = BH_USB_DEFAULT_DEBOUNCE_NS;
    cfg.reset_pulse_ns = BH_USB_DEFAULT_RESET_PULSE_NS;
    cfg.reset_recovery_ns = BH_USB_DEFAULT_RESET_RECOVERY_NS;
    cfg.set_address_settle_ns = BH_USB_DEFAULT_SET_ADDR_SETTLE_NS;
    cfg.transfer_timeout_ns = BH_USB_DEFAULT_TRANSFER_TIMEOUT_NS;
    cfg.default_addr_wait_ns = BH_USB_DEFAULT_DEFAULT_ADDR_WAIT_NS;
    cfg.cleanup_timeout_ns = BH_USB_DEFAULT_CLEANUP_TIMEOUT_NS;
    cfg.recovery_timeout_ns = BH_USB_DEFAULT_RECOVERY_TIMEOUT_NS;
    cfg.max_retries = BH_USB_DEFAULT_MAX_RETRIES;
    cfg.max_cancel_retries = BH_USB_DEFAULT_MAX_CANCEL_RETRIES;
    cfg.max_recovery_retries = BH_USB_DEFAULT_MAX_RECOVERY_RETRIES;
    cfg.max_addresses = BH_USB_MAX_DEVICE_ADDR;
    cfg.preferred_config_value = 0u;
    return cfg;
}

const char *bh_usb_dev_state_string(bh_usb_dev_state_t state)
{
    switch (state) {
    case BH_USB_DEV_DISCONNECTED:
        return "DISCONNECTED";
    case BH_USB_DEV_ATTACHED:
        return "ATTACHED";
    case BH_USB_DEV_DEBOUNCE:
        return "DEBOUNCE";
    case BH_USB_DEV_DEFAULT_ADDR_WAIT:
        return "DEFAULT_ADDR_WAIT";
    case BH_USB_DEV_RESET_ASSERT:
        return "RESET_ASSERT";
    case BH_USB_DEV_RESET_RECOVERY:
        return "RESET_RECOVERY";
    case BH_USB_DEV_DEFAULT_ADDR:
        return "DEFAULT_ADDR";
    case BH_USB_DEV_GET_DEVICE_DESC_SHORT:
        return "GET_DEVICE_DESC_SHORT";
    case BH_USB_DEV_SET_ADDRESS:
        return "SET_ADDRESS";
    case BH_USB_DEV_SET_ADDRESS_UNCERTAIN:
        return "SET_ADDRESS_UNCERTAIN";
    case BH_USB_DEV_SET_ADDRESS_SETTLE:
        return "SET_ADDRESS_SETTLE";
    case BH_USB_DEV_GET_DEVICE_DESC_FULL:
        return "GET_DEVICE_DESC_FULL";
    case BH_USB_DEV_GET_CONFIG_HEADER:
        return "GET_CONFIG_HEADER";
    case BH_USB_DEV_GET_CONFIG_FULL:
        return "GET_CONFIG_FULL";
    case BH_USB_DEV_VALIDATE_DESCRIPTORS:
        return "VALIDATE_DESCRIPTORS";
    case BH_USB_DEV_SELECT_CONFIG:
        return "SELECT_CONFIG";
    case BH_USB_DEV_SET_CONFIGURATION:
        return "SET_CONFIGURATION";
    case BH_USB_DEV_CONFIGURED:
        return "CONFIGURED";
    case BH_USB_DEV_FAILED:
        return "FAILED";
    case BH_USB_DEV_CLEANUP_WAIT:
        return "CLEANUP_WAIT";
    case BH_USB_DEV_QUARANTINED:
        return "QUARANTINED";
    }
    return "UNKNOWN";
}

const char *bh_usb_fail_reason_string(bh_usb_fail_reason_t reason)
{
    switch (reason) {
    case BH_USB_FAIL_REASON_NONE:
        return "NONE";
    case BH_USB_FAIL_REASON_DISCONNECTED:
        return "DISCONNECTED";
    case BH_USB_FAIL_REASON_DESCRIPTOR:
        return "DESCRIPTOR";
    case BH_USB_FAIL_REASON_PROTOCOL:
        return "PROTOCOL";
    case BH_USB_FAIL_REASON_NO_ADDRESS:
        return "NO_ADDRESS";
    case BH_USB_FAIL_REASON_OVER_CURRENT:
        return "OVER_CURRENT";
    case BH_USB_FAIL_REASON_PORT_STATUS:
        return "PORT_STATUS";
    case BH_USB_FAIL_REASON_RESET:
        return "RESET";
    case BH_USB_FAIL_REASON_TIMEOUT:
        return "TIMEOUT";
    case BH_USB_FAIL_REASON_CANCEL_UNCONFIRMED:
        return "CANCEL_UNCONFIRMED";
    case BH_USB_FAIL_REASON_SET_ADDRESS_AMBIGUOUS:
        return "SET_ADDRESS_AMBIGUOUS";
    case BH_USB_FAIL_REASON_RECOVERY_FAILED:
        return "RECOVERY_FAILED";
    case BH_USB_FAIL_REASON_CONTROLLER_UNRESPONSIVE:
        return "CONTROLLER_UNRESPONSIVE";
    case BH_USB_FAIL_REASON_RESOURCE_LIMIT:
        return "RESOURCE_LIMIT";
    }
    return "UNKNOWN";
}

static bh_usb_device_t *find_device_by_port(bh_usb_enumerator_t *e, uint32_t port)
{
    for (uint32_t i = 0u; i < BH_USB_ENUM_MAX_DEVICES; i++) {
        if (e->devices[i].in_use && e->devices[i].port == port) {
            return &e->devices[i];
        }
    }
    return NULL;
}

static uint64_t next_generation(bh_usb_enumerator_t *e)
{
    e->next_generation++;
    if (e->next_generation == 0u) {
        e->next_generation = 1u;
    }
    return e->next_generation;
}

static bh_usb_device_t *alloc_device_slot(bh_usb_enumerator_t *e, uint32_t port)
{
    for (uint32_t i = 0u; i < BH_USB_ENUM_MAX_DEVICES; i++) {
        if (!e->devices[i].in_use) {
            bh_usb_device_t *d = &e->devices[i];
            zero_bytes(d, sizeof(*d));
            d->in_use = true;
            d->port = port;
            d->generation = next_generation(e);
            return d;
        }
    }
    return NULL;
}

static uint64_t next_tx_id(bh_usb_enumerator_t *e)
{
    e->next_tx_id++;
    if (e->next_tx_id == 0u) {
        e->next_tx_id = 1u;
    }
    return e->next_tx_id;
}

static void clear_tx(bh_usb_device_t *dev)
{
    dev->tx_in_flight = false;
    dev->cancel_pending = false;
    dev->active_tx_id = 0u;
    dev->active_tx_generation = 0u;
    dev->active_tx_address = 0u;
    dev->active_tx_state = dev->state;
}

static bool has_resources(const bh_usb_device_t *dev)
{
    return dev->holds_default_addr || dev->address_assigned ||
           dev->address_retiring || dev->address_quarantined;
}

static void release_default_if_held(bh_usb_enumerator_t *e, bh_usb_device_t *dev)
{
    if (dev->holds_default_addr) {
        (void)bh_usb_address_pool_release_default(&e->addr_pool, dev->port);
        dev->holds_default_addr = false;
    }
}

/* Release an address only after confirmed isolation or device removal. */
static void release_address_confirmed(bh_usb_enumerator_t *e, bh_usb_device_t *dev)
{
    if (dev->address_quarantined) {
        if (bh_usb_address_pool_reclaim_quarantined(&e->addr_pool, dev->address) == BH_USB_OK ||
            !bh_usb_address_pool_is_quarantined(&e->addr_pool, dev->address)) {
            dev->address_quarantined = false;
            dev->address = 0u;
        }
        return;
    }
    if (dev->address_assigned || dev->address_retiring) {
        (void)bh_usb_address_pool_release(&e->addr_pool, dev->address);
        dev->address_assigned = false;
        dev->address_retiring = false;
        dev->address = 0u;
    }
}

/* Move a possibly-active address into quarantine. */
static void quarantine_address(bh_usb_enumerator_t *e, bh_usb_device_t *dev)
{
    if (dev->address == 0u) {
        return;
    }
    if (dev->address_quarantined) {
        return;
    }
    if (dev->address_assigned || dev->address_retiring) {
        if (bh_usb_address_pool_mark_quarantined(&e->addr_pool, dev->address) == BH_USB_OK) {
            dev->address_assigned = false;
            dev->address_retiring = false;
            dev->address_quarantined = true;
        }
    }
}

/* Move a possibly-active address into the retiring set. */
static void retire_address(bh_usb_enumerator_t *e, bh_usb_device_t *dev)
{
    if (dev->address_assigned && !dev->address_retiring && !dev->address_quarantined) {
        if (bh_usb_address_pool_mark_retiring(&e->addr_pool, dev->address) == BH_USB_OK) {
            dev->address_assigned = false;
            dev->address_retiring = true;
        }
    }
}

/* Reset the port to put a connected device back on default address 0. */
static bool try_isolate_port(bh_usb_enumerator_t *e, bh_usb_device_t *dev)
{
    bh_usb_status_t a = e->transport->reset_port(e->transport_ctx, dev->port, true);
    if (a != BH_USB_OK) {
        return false;
    }
    dev->reset_asserted = true;
    bh_usb_status_t d = e->transport->reset_port(e->transport_ctx, dev->port, false);
    dev->reset_asserted = false;
    return d == BH_USB_OK;
}

static void quarantine_device(bh_usb_enumerator_t *e, bh_usb_device_t *dev,
                              bh_usb_status_t err, bh_usb_fail_reason_t reason)
{
    dev->last_error = err;
    dev->fail_reason = reason;
    dev->configured = false;
    dev->ready_for_class_drivers = false;
    dev->degraded = true;
    dev->quarantined = true;
    quarantine_address(e, dev);
    /* Default-address ownership stays held: the device may still answer at 0. */
    dev->state = BH_USB_DEV_QUARANTINED;
    e->quarantined_devices++;
    e->failed_enumerations++;
}

static void finalize_failure(bh_usb_enumerator_t *e, bh_usb_device_t *dev,
                             bh_usb_status_t err, bh_usb_fail_reason_t reason,
                             bool detached)
{
    dev->last_error = err;
    dev->fail_reason = reason;
    dev->configured = false;
    dev->ready_for_class_drivers = false;

    if (dev->reset_asserted) {
        (void)e->transport->reset_port(e->transport_ctx, dev->port, false);
        dev->reset_asserted = false;
    }

    if (detached) {
        /*
         * Physical removal isolates the device. Quiescence of any controller
         * transfer was established before this point.
         */
        release_default_if_held(e, dev);
        release_address_confirmed(e, dev);
        clear_tx(dev);
        dev->cancel_pending = false;
        dev->cleanup_needs_recovery = false;
        dev->cleanup_set_address_uncertain = false;
        dev->degraded = false;
        dev->quarantined = false;
        dev->state = BH_USB_DEV_DISCONNECTED;
        dev->in_use = false;
        e->failed_enumerations++;
        return;
    }

    if (has_resources(dev)) {
        if (try_isolate_port(e, dev)) {
            release_default_if_held(e, dev);
            release_address_confirmed(e, dev);
            dev->configured = false;
            dev->ready_for_class_drivers = false;
            dev->degraded = false;
            dev->quarantined = false;
            dev->state = BH_USB_DEV_FAILED;
            e->failed_enumerations++;
            return;
        }
        /*
         * Isolation failed. A device with an assigned address cannot be
         * safely recycled: quarantine until recovery confirms quiescence.
         * With only default-address ownership held (for example a reset
         * failure before SET_ADDRESS), keep the ownership reserved, report a
         * degraded FAILED state, and refuse reattach on this port.
         */
        if (dev->address_assigned || dev->address_retiring || dev->address_quarantined) {
            quarantine_device(e, dev, err, reason);
            return;
        }
        dev->degraded = true;
        dev->quarantined = true;
        dev->state = BH_USB_DEV_FAILED;
        e->failed_enumerations++;
        return;
    }

    dev->degraded = false;
    dev->state = BH_USB_DEV_FAILED;
    e->failed_enumerations++;
}

static void begin_cleanup(bh_usb_enumerator_t *e, bh_usb_device_t *dev,
                          bh_usb_status_t err, bh_usb_fail_reason_t reason,
                          bool detached, bool set_address_uncertain)
{
    uint64_t now = read_now_ns(e);
    retire_address(e, dev);
    dev->last_error = err;
    dev->fail_reason = reason;
    dev->configured = false;
    dev->ready_for_class_drivers = false;
    dev->detached_during_cleanup = detached;
    dev->cleanup_set_address_uncertain = set_address_uncertain;
    dev->cancel_pending = true;
    dev->cleanup_needs_recovery = (dev->last_cancel_result != BH_USB_IN_PROGRESS);
    dev->cancel_retry_count = 0u;
    dev->recovery_retry_count = 0u;
    dev->cleanup_deadline_ns = add_sat_u64(now, e->config.cleanup_timeout_ns);
    dev->recovery_deadline_ns = add_sat_u64(now, e->config.recovery_timeout_ns);
    uint64_t interval;
    if (dev->cleanup_needs_recovery) {
        interval = e->config.recovery_timeout_ns /
                   ((uint64_t)e->config.max_recovery_retries + 1u);
    } else {
        interval = e->config.cleanup_timeout_ns /
                   ((uint64_t)e->config.max_cancel_retries + 1u);
    }
    if (interval == 0u) {
        interval = 1u;
    }
    dev->deadline_ns = add_sat_u64(now, interval);
    dev->state = BH_USB_DEV_CLEANUP_WAIT;
}

/*
 * Start failure handling. If a transfer is in flight, cancellation is
 * attempted; only BH_USB_OK proves quiescence and allows immediate resource
 * release. Every other result enters CLEANUP_WAIT with resources retained.
 */
static void fail_device(bh_usb_enumerator_t *e, bh_usb_device_t *dev,
                        bh_usb_status_t err, bh_usb_fail_reason_t reason,
                        bool detached)
{
    dev->last_error = err;
    dev->fail_reason = reason;
    dev->configured = false;
    dev->ready_for_class_drivers = false;
    if (err == BH_USB_ERR_CONTROLLER) {
        e->controller_degraded = true;
    }

    if (!dev->tx_in_flight) {
        finalize_failure(e, dev, err, reason, detached);
        return;
    }

    retire_address(e, dev);
    bh_usb_status_t cst = e->transport->cancel_transfer(e->transport_ctx,
                                                        dev->active_tx_id);
    dev->last_cancel_result = cst;
    if (cst == BH_USB_OK) {
        clear_tx(dev);
        finalize_failure(e, dev, err, reason, detached);
        return;
    }

    bool set_addr_uncertain = (dev->active_tx_state == BH_USB_DEV_SET_ADDRESS);
    begin_cleanup(e, dev, err, reason, detached, set_addr_uncertain);
}

static void restart_fresh_enumeration(bh_usb_enumerator_t *e, bh_usb_device_t *dev)
{
    uint64_t now = read_now_ns(e);
    release_default_if_held(e, dev);
    clear_tx(dev);
    dev->generation = next_generation(e);
    dev->state = BH_USB_DEV_DEBOUNCE;
    dev->configured = false;
    dev->ready_for_class_drivers = false;
    dev->degraded = false;
    dev->quarantined = false;
    dev->address = 0u;
    dev->address_assigned = false;
    dev->address_retiring = false;
    dev->address_quarantined = false;
    dev->holds_default_addr = false;
    dev->reset_asserted = false;
    dev->ep0_max_packet_size = 8u;
    dev->interface_count = 0u;
    dev->retry_count = 0u;
    dev->cancel_retry_count = 0u;
    dev->recovery_retry_count = 0u;
    dev->cleanup_needs_recovery = false;
    dev->cleanup_set_address_uncertain = false;
    dev->detached_during_cleanup = false;
    dev->last_error = BH_USB_OK;
    dev->fail_reason = BH_USB_FAIL_REASON_NONE;
    dev->deadline_ns = add_sat_u64(now, e->config.debounce_ns);
}

/* Enter ambiguous SET_ADDRESS handling without blind retries. */
static void begin_set_address_uncertain(bh_usb_enumerator_t *e, bh_usb_device_t *dev,
                                        bh_usb_status_t err)
{
    uint64_t now = read_now_ns(e);
    quarantine_address(e, dev);
    dev->last_error = err;
    dev->fail_reason = BH_USB_FAIL_REASON_SET_ADDRESS_AMBIGUOUS;
    dev->configured = false;
    dev->ready_for_class_drivers = false;
    dev->degraded = true;
    dev->recovery_retry_count = 0u;
    dev->recovery_deadline_ns = add_sat_u64(now, e->config.recovery_timeout_ns);
    dev->deadline_ns = now;
    dev->state = BH_USB_DEV_SET_ADDRESS_UNCERTAIN;
}

static void controller_recover_ok(bh_usb_enumerator_t *e, bh_usb_device_t *dev,
                                  bool port_scoped)
{
    if (port_scoped) {
        e->port_recoveries++;
    } else {
        e->controller_recoveries++;
        e->controller_degraded = false;
    }
    release_address_confirmed(e, dev);
    restart_fresh_enumeration(e, dev);
}

static bool attempt_port_recovery(bh_usb_enumerator_t *e, bh_usb_device_t *dev,
                                  bh_usb_status_t *out_status)
{
    if (e->transport->port_recover) {
        bh_usb_status_t st = e->transport->port_recover(e->transport_ctx, dev->port);
        *out_status = st;
        return st == BH_USB_OK;
    }
    bool ok = try_isolate_port(e, dev);
    *out_status = ok ? BH_USB_OK : BH_USB_ERR_IO;
    return ok;
}

static void recover_set_address_uncertain(bh_usb_enumerator_t *e, bh_usb_device_t *dev,
                                          uint64_t now)
{
    if (now < dev->deadline_ns) {
        return;
    }

    bh_usb_status_t rst = BH_USB_OK;
    if (attempt_port_recovery(e, dev, &rst)) {
        controller_recover_ok(e, dev, true);
        return;
    }
    if (rst == BH_USB_ERR_DISCONNECTED) {
        clear_tx(dev);
        finalize_failure(e, dev, BH_USB_ERR_DISCONNECTED,
                         BH_USB_FAIL_REASON_DISCONNECTED, true);
        return;
    }

    dev->recovery_retry_count++;
    uint64_t interval = e->config.recovery_timeout_ns /
                        ((uint64_t)e->config.max_recovery_retries + 1u);
    if (interval == 0u) {
        interval = 1u;
    }
    if (dev->recovery_retry_count <= e->config.max_recovery_retries &&
        now < dev->recovery_deadline_ns) {
        dev->deadline_ns = add_sat_u64(now, interval);
        return;
    }

    /* Escalate to controller recovery when available. */
    if (e->transport->controller_recover) {
        bh_usb_status_t cr = e->transport->controller_recover(e->transport_ctx);
        if (cr == BH_USB_OK) {
            controller_recover_ok(e, dev, false);
            return;
        }
        e->controller_degraded = true;
    } else {
        e->controller_degraded = true;
    }

    quarantine_device(e, dev, dev->last_error,
                      rst == BH_USB_ERR_CONTROLLER
                          ? BH_USB_FAIL_REASON_CONTROLLER_UNRESPONSIVE
                          : BH_USB_FAIL_REASON_RECOVERY_FAILED);
}

static void cleanup_complete(bh_usb_enumerator_t *e, bh_usb_device_t *dev)
{
    bh_usb_status_t err = dev->last_error;
    bh_usb_fail_reason_t reason = dev->fail_reason;
    bool detached = dev->detached_during_cleanup;
    bool set_addr_uncertain = dev->cleanup_set_address_uncertain;

    clear_tx(dev);
    dev->cancel_pending = false;
    dev->cleanup_needs_recovery = false;
    dev->cleanup_set_address_uncertain = false;

    if (set_addr_uncertain && !detached) {
        begin_set_address_uncertain(e, dev, err);
        return;
    }
    finalize_failure(e, dev, err, reason, detached);
}

static void tick_cleanup_wait(bh_usb_enumerator_t *e, bh_usb_device_t *dev,
                              uint64_t now)
{
    if (dev->cancel_pending && !dev->cleanup_needs_recovery) {
        if (now < dev->deadline_ns) {
            return;
        }
        if (dev->cancel_retry_count < e->config.max_cancel_retries &&
            now < dev->cleanup_deadline_ns) {
            bh_usb_status_t cst = e->transport->cancel_transfer(e->transport_ctx,
                                                                dev->active_tx_id);
            dev->last_cancel_result = cst;
            dev->cancel_retry_count++;
            e->cancel_retries++;
            if (cst == BH_USB_OK) {
                cleanup_complete(e, dev);
                return;
            }
            if (cst == BH_USB_IN_PROGRESS) {
                uint64_t interval = e->config.cleanup_timeout_ns /
                                    ((uint64_t)e->config.max_cancel_retries + 1u);
                if (interval == 0u) {
                    interval = 1u;
                }
                dev->deadline_ns = add_sat_u64(now, interval);
                if (dev->deadline_ns >= dev->cleanup_deadline_ns) {
                    dev->cleanup_needs_recovery = true;
                    dev->recovery_deadline_ns =
                        add_sat_u64(now, e->config.recovery_timeout_ns);
                    dev->deadline_ns = now;
                    dev->recovery_retry_count = 0u;
                }
                return;
            }
            dev->cleanup_needs_recovery = true;
            dev->recovery_deadline_ns = add_sat_u64(now, e->config.recovery_timeout_ns);
            dev->deadline_ns = now;
            dev->recovery_retry_count = 0u;
            return;
        }
        dev->cleanup_needs_recovery = true;
        dev->recovery_deadline_ns = add_sat_u64(now, e->config.recovery_timeout_ns);
        dev->deadline_ns = now;
        dev->recovery_retry_count = 0u;
    }

    if (!dev->cleanup_needs_recovery) {
        /* Completion-driven path still waiting; bounded by cleanup deadline. */
        if (now >= dev->cleanup_deadline_ns) {
            dev->cleanup_needs_recovery = true;
            dev->recovery_deadline_ns = add_sat_u64(now, e->config.recovery_timeout_ns);
            dev->deadline_ns = now;
            dev->recovery_retry_count = 0u;
        }
        return;
    }

    if (now < dev->deadline_ns) {
        return;
    }

    bh_usb_status_t rst = BH_USB_OK;
    if (dev->recovery_retry_count <= e->config.max_recovery_retries &&
        now < dev->recovery_deadline_ns) {
        if (attempt_port_recovery(e, dev, &rst)) {
            e->port_recoveries++;
            cleanup_complete(e, dev);
            return;
        }
        if (rst == BH_USB_ERR_DISCONNECTED) {
            dev->detached_during_cleanup = true;
        }
        dev->recovery_retry_count++;
        uint64_t interval = e->config.recovery_timeout_ns /
                            ((uint64_t)e->config.max_recovery_retries + 1u);
        if (interval == 0u) {
            interval = 1u;
        }
        if (dev->recovery_retry_count <= e->config.max_recovery_retries) {
            dev->deadline_ns = add_sat_u64(now, interval);
            return;
        }
    }

    /* Escalate to controller recovery. */
    if (e->transport->controller_recover) {
        bh_usb_status_t cr = e->transport->controller_recover(e->transport_ctx);
        if (cr == BH_USB_OK) {
            e->controller_recoveries++;
            e->controller_degraded = false;
            cleanup_complete(e, dev);
            return;
        }
        e->controller_degraded = true;
    } else {
        e->controller_degraded = true;
    }

    /* Recovery could not be confirmed: keep all resources quarantined. */
    dev->cancel_pending = false;
    dev->cleanup_needs_recovery = false;
    quarantine_device(e, dev, dev->last_error,
                      rst == BH_USB_ERR_CONTROLLER
                          ? BH_USB_FAIL_REASON_CONTROLLER_UNRESPONSIVE
                          : BH_USB_FAIL_REASON_RECOVERY_FAILED);
}

static bh_usb_status_t submit_step(bh_usb_enumerator_t *e, bh_usb_device_t *dev,
                                   uint8_t target_addr,
                                   const bh_usb_setup_packet_t *setup,
                                   uint16_t data_len,
                                   bh_usb_dev_state_t next_state)
{
    if (data_len > BH_USB_ENUM_CONFIG_BUF_SIZE) {
        return BH_USB_ERR_LIMIT;
    }

    bh_usb_control_request_t req;
    bh_usb_status_t st = bh_usb_control_prepare(dev->port, target_addr,
                                                dev->ep0_max_packet_size,
                                                dev->speed, setup,
                                                (data_len > 0u) ? dev->scratch : NULL,
                                                data_len,
                                                e->config.transfer_timeout_ns,
                                                &req);
    if (st != BH_USB_OK) {
        return st;
    }
    req.device_generation = dev->generation;

    if (data_len > 0u && req.direction == BH_USB_DIR_IN) {
        zero_bytes(dev->scratch, data_len);
    }

    uint64_t tx_id = next_tx_id(e);
    dev->active_tx_id = tx_id;
    dev->active_tx_generation = dev->generation;
    dev->active_tx_address = target_addr;
    dev->tx_in_flight = true;
    dev->cancel_pending = false;
    dev->expected_length = data_len;
    dev->state = next_state;
    dev->active_tx_state = next_state;
    dev->deadline_ns = add_sat_u64(read_now_ns(e), e->config.transfer_timeout_ns);

    st = e->transport->submit_control(e->transport_ctx, &req, tx_id);
    if (st != BH_USB_OK && st != BH_USB_IN_PROGRESS) {
        clear_tx(dev);
        return st;
    }
    return BH_USB_OK;
}

static bh_usb_status_t start_get_device_desc_short(bh_usb_enumerator_t *e, bh_usb_device_t *dev)
{
    bh_usb_setup_packet_t setup;
    bh_usb_status_t st = bh_usb_make_get_descriptor_setup(BH_USB_DESC_TYPE_DEVICE, 0u, 0u,
                                                          8u, &setup);
    if (st != BH_USB_OK) {
        return st;
    }
    return submit_step(e, dev, BH_USB_DEFAULT_ADDRESS, &setup, 8u,
                       BH_USB_DEV_GET_DEVICE_DESC_SHORT);
}

static bh_usb_status_t start_set_address(bh_usb_enumerator_t *e, bh_usb_device_t *dev)
{
    bh_usb_setup_packet_t setup;
    bh_usb_status_t st = bh_usb_make_set_address_setup(dev->address, &setup);
    if (st != BH_USB_OK) {
        return st;
    }
    return submit_step(e, dev, BH_USB_DEFAULT_ADDRESS, &setup, 0u,
                       BH_USB_DEV_SET_ADDRESS);
}

static bh_usb_status_t start_get_device_desc_full(bh_usb_enumerator_t *e, bh_usb_device_t *dev)
{
    bh_usb_setup_packet_t setup;
    bh_usb_status_t st = bh_usb_make_get_descriptor_setup(BH_USB_DESC_TYPE_DEVICE, 0u, 0u,
                                                          BH_USB_DESC_DEVICE_SIZE, &setup);
    if (st != BH_USB_OK) {
        return st;
    }
    return submit_step(e, dev, dev->address, &setup, BH_USB_DESC_DEVICE_SIZE,
                       BH_USB_DEV_GET_DEVICE_DESC_FULL);
}

static bh_usb_status_t start_get_config_header(bh_usb_enumerator_t *e, bh_usb_device_t *dev)
{
    bh_usb_setup_packet_t setup;
    bh_usb_status_t st = bh_usb_make_get_descriptor_setup(BH_USB_DESC_TYPE_CONFIGURATION,
                                                          dev->config_index_next, 0u,
                                                          BH_USB_DESC_CONFIGURATION_SIZE,
                                                          &setup);
    if (st != BH_USB_OK) {
        return st;
    }
    return submit_step(e, dev, dev->address, &setup, BH_USB_DESC_CONFIGURATION_SIZE,
                       BH_USB_DEV_GET_CONFIG_HEADER);
}

static bh_usb_status_t start_get_config_full(bh_usb_enumerator_t *e, bh_usb_device_t *dev)
{
    if (dev->config_desc.wTotalLength > BH_USB_ENUM_CONFIG_BUF_SIZE) {
        return BH_USB_ERR_LIMIT;
    }
    bh_usb_setup_packet_t setup;
    bh_usb_status_t st = bh_usb_make_get_descriptor_setup(BH_USB_DESC_TYPE_CONFIGURATION,
                                                          dev->config_index_next, 0u,
                                                          dev->config_desc.wTotalLength,
                                                          &setup);
    if (st != BH_USB_OK) {
        return st;
    }
    return submit_step(e, dev, dev->address, &setup, dev->config_desc.wTotalLength,
                       BH_USB_DEV_GET_CONFIG_FULL);
}

static bh_usb_status_t start_set_configuration(bh_usb_enumerator_t *e, bh_usb_device_t *dev)
{
    bh_usb_setup_packet_t setup;
    bh_usb_status_t st = bh_usb_make_set_config_setup(dev->selected_config_value, &setup);
    if (st != BH_USB_OK) {
        return st;
    }
    return submit_step(e, dev, dev->address, &setup, 0u,
                       BH_USB_DEV_SET_CONFIGURATION);
}

static bh_usb_status_t retry_current_step(bh_usb_enumerator_t *e, bh_usb_device_t *dev)
{
    switch (dev->state) {
    case BH_USB_DEV_GET_DEVICE_DESC_SHORT:
        return start_get_device_desc_short(e, dev);
    case BH_USB_DEV_GET_DEVICE_DESC_FULL:
        return start_get_device_desc_full(e, dev);
    case BH_USB_DEV_GET_CONFIG_HEADER:
        return start_get_config_header(e, dev);
    case BH_USB_DEV_GET_CONFIG_FULL:
        return start_get_config_full(e, dev);
    case BH_USB_DEV_SET_CONFIGURATION:
        return start_set_configuration(e, dev);
    default:
        /* SET_ADDRESS is deliberately never retried here (ambiguous state). */
        return BH_USB_ERR_BAD_STATE;
    }
}

static bh_usb_status_t populate_interfaces(bh_usb_device_t *dev, uint16_t total_len)
{
    bh_usb_descriptor_iter_t iter;
    bh_usb_desc_status_t dst = bh_usb_descriptor_iter_init(&iter, dev->scratch, total_len);
    if (dst != BH_USB_DESC_OK) {
        dev->last_desc_error = dst;
        return BH_USB_ERR_DESCRIPTOR;
    }

    dev->interface_count = 0u;
    bh_usb_descriptor_view_t view;
    while ((dst = bh_usb_descriptor_iter_next(&iter, &view)) == BH_USB_DESC_OK) {
        if (view.bDescriptorType != BH_USB_DESC_TYPE_INTERFACE) {
            continue;
        }
        if (dev->interface_count >= BH_USB_ENUM_MAX_INTERFACES) {
            return BH_USB_ERR_LIMIT;
        }
        bh_usb_enum_interface_t *slot = &dev->interfaces[dev->interface_count];
        dst = bh_usb_parse_interface_desc(view.raw, view.raw_length, &slot->desc);
        if (dst != BH_USB_DESC_OK) {
            dev->last_desc_error = dst;
            return BH_USB_ERR_DESCRIPTOR;
        }
        dst = bh_usb_classify_interface(&slot->desc, &slot->class_info);
        if (dst != BH_USB_DESC_OK) {
            dev->last_desc_error = dst;
            return BH_USB_ERR_DESCRIPTOR;
        }
        dev->interface_count++;
    }
    if (dst != BH_USB_DESC_END) {
        dev->last_desc_error = dst;
        return BH_USB_ERR_DESCRIPTOR;
    }
    return BH_USB_OK;
}

/* Returns true when a physical disconnection is proven. */
static bool query_port_status(bh_usb_enumerator_t *e, bh_usb_device_t *dev,
                              bh_usb_port_status_t *pst, bh_usb_status_t *out_st)
{
    zero_bytes(pst, sizeof(*pst));
    bh_usb_status_t st = e->transport->port_status(e->transport_ctx, dev->port, pst);
    *out_st = st;
    if (st == BH_USB_ERR_DISCONNECTED) {
        return true;
    }
    if (st == BH_USB_OK && !pst->connected) {
        return true;
    }
    return false;
}

static bool handle_port_query_failure(bh_usb_enumerator_t *e, bh_usb_device_t *dev,
                                      bh_usb_status_t st, uint64_t now)
{
    /*
     * A failed status query is NOT proof of physical disconnection. Retry with
     * a bounded deadline; after exhaustion fail without treating detach as
     * proven and without releasing resources that may still be active.
     */
    if (st == BH_USB_ERR_DISCONNECTED) {
        fail_device(e, dev, BH_USB_ERR_DISCONNECTED, BH_USB_FAIL_REASON_DISCONNECTED, true);
        return true;
    }
    if (st == BH_USB_ERR_CONTROLLER) {
        e->controller_degraded = true;
    }
    if (dev->retry_count < e->config.max_retries) {
        dev->retry_count++;
        dev->deadline_ns = add_sat_u64(now, e->config.reset_recovery_ns);
        return true;
    }
    fail_device(e, dev, st == BH_USB_ERR_CONTROLLER ? BH_USB_ERR_CONTROLLER : st,
                st == BH_USB_ERR_CONTROLLER ? BH_USB_FAIL_REASON_CONTROLLER_UNRESPONSIVE
                                            : BH_USB_FAIL_REASON_PORT_STATUS,
                false);
    return true;
}

static void start_reset_assert(bh_usb_enumerator_t *e, bh_usb_device_t *dev,
                               uint64_t now)
{
    bh_usb_status_t st = e->transport->reset_port(e->transport_ctx, dev->port, true);
    if (st != BH_USB_OK && st != BH_USB_IN_PROGRESS) {
        fail_device(e, dev, st, BH_USB_FAIL_REASON_RESET, false);
        return;
    }
    dev->reset_asserted = true;
    dev->state = BH_USB_DEV_RESET_ASSERT;
    dev->deadline_ns = add_sat_u64(now, e->config.reset_pulse_ns);
}

bh_usb_status_t bh_usb_enum_init(bh_usb_enumerator_t *e,
                                 const bh_usb_enum_config_t *config,
                                 const bh_usb_transport_ops_t *transport,
                                 void *transport_ctx,
                                 const bh_usb_clock_ops_t *clock,
                                 void *clock_ctx)
{
    if (!e || !transport || !clock) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (!transport->reset_port || !transport->port_status ||
        !transport->submit_control || !transport->cancel_transfer ||
        !clock->now_ns) {
        return BH_USB_ERR_INVALID_ARG;
    }

    bh_usb_enum_config_t cfg = config ? *config : bh_usb_enum_default_config();
    if (cfg.transfer_timeout_ns == 0u || cfg.cleanup_timeout_ns == 0u ||
        cfg.recovery_timeout_ns == 0u || cfg.default_addr_wait_ns == 0u ||
        cfg.max_retries == 0u || cfg.max_cancel_retries == 0u ||
        cfg.max_recovery_retries == 0u) {
        return BH_USB_ERR_INVALID_ARG;
    }

    zero_bytes(e, sizeof(*e));
    bh_usb_status_t st = bh_usb_address_pool_init(&e->addr_pool, cfg.max_addresses);
    if (st != BH_USB_OK) {
        return st;
    }

    e->config = cfg;
    e->transport = transport;
    e->transport_ctx = transport_ctx;
    e->clock = clock;
    e->clock_ctx = clock_ctx;
    e->next_tx_id = 0u;
    e->next_generation = 0u;
    e->controller_degraded = false;
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_enum_on_port_attach(bh_usb_enumerator_t *e,
                                           uint32_t port,
                                           bh_usb_speed_t speed)
{
    if (!e) {
        return BH_USB_ERR_INVALID_ARG;
    }
    if (speed == BH_USB_SPEED_UNKNOWN) {
        return BH_USB_ERR_UNSUPPORTED;
    }

    bh_usb_device_t *existing = find_device_by_port(e, port);
    if (existing) {
        if (existing->state == BH_USB_DEV_CLEANUP_WAIT ||
            existing->state == BH_USB_DEV_QUARANTINED ||
            existing->quarantined ||
            has_resources(existing)) {
            return BH_USB_ERR_BUSY;
        }
        if (existing->state == BH_USB_DEV_FAILED ||
            existing->state == BH_USB_DEV_DISCONNECTED) {
            clear_tx(existing);
            existing->in_use = false;
        } else {
            return BH_USB_ERR_BUSY;
        }
    }

    bh_usb_device_t *dev = alloc_device_slot(e, port);
    if (!dev) {
        return BH_USB_ERR_NO_SPACE;
    }

    dev->speed = speed;
    dev->state = BH_USB_DEV_ATTACHED;
    dev->ep0_max_packet_size = 8u;
    dev->configured = false;
    dev->ready_for_class_drivers = false;

    uint64_t now = read_now_ns(e);
    dev->state = BH_USB_DEV_DEBOUNCE;
    dev->deadline_ns = add_sat_u64(now, e->config.debounce_ns);
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_enum_on_port_detach(bh_usb_enumerator_t *e,
                                           uint32_t port)
{
    if (!e) {
        return BH_USB_ERR_INVALID_ARG;
    }
    bh_usb_device_t *dev = find_device_by_port(e, port);
    if (!dev) {
        return BH_USB_OK;
    }
    if (dev->state == BH_USB_DEV_CLEANUP_WAIT) {
        dev->detached_during_cleanup = true;
        return BH_USB_OK;
    }
    if (dev->state == BH_USB_DEV_QUARANTINED) {
        /* Controller quiescence is still unconfirmed; keep resources. */
        dev->detached_during_cleanup = true;
        return BH_USB_OK;
    }
    fail_device(e, dev, BH_USB_ERR_DISCONNECTED, BH_USB_FAIL_REASON_DISCONNECTED, true);
    return BH_USB_OK;
}

static bool completion_matches(const bh_usb_enumerator_t *e, const bh_usb_device_t *dev,
                               const bh_usb_completion_t *comp)
{
    (void)e;
    if (dev->port != comp->port) {
        return false;
    }
    if (!dev->tx_in_flight) {
        return false;
    }
    if (comp->transaction_id == 0u || comp->transaction_id != dev->active_tx_id) {
        return false;
    }
    if (dev->active_tx_generation != dev->generation ||
        comp->device_generation != dev->generation) {
        return false;
    }
    if (comp->device_address != dev->active_tx_address) {
        return false;
    }
    if (dev->state != dev->active_tx_state &&
        dev->state != BH_USB_DEV_CLEANUP_WAIT) {
        return false;
    }
    return true;
}

bh_usb_status_t bh_usb_enum_on_completion(bh_usb_enumerator_t *e,
                                          const bh_usb_completion_t *comp)
{
    if (!e || !comp || comp->transaction_id == 0u) {
        return BH_USB_ERR_INVALID_ARG;
    }

    bh_usb_device_t *dev = find_device_by_port(e, comp->port);
    if (!dev || dev->state == BH_USB_DEV_QUARANTINED ||
        !completion_matches(e, dev, comp)) {
        e->stale_completions_ignored++;
        return BH_USB_ERR_STALE;
    }

    bh_usb_dev_state_t tx_state = dev->active_tx_state;

    /* Deferred cleanup path: transport just confirmed completion/cancel. */
    if (dev->state == BH_USB_DEV_CLEANUP_WAIT) {
        if (comp->status == BH_USB_OK && tx_state == BH_USB_DEV_SET_ADDRESS &&
            !dev->detached_during_cleanup) {
            /* Late completion proves SET_ADDRESS was accepted. */
            clear_tx(dev);
            dev->cleanup_needs_recovery = false;
            dev->cleanup_set_address_uncertain = false;
            dev->cancel_pending = false;
            if (dev->address_retiring) {
                if (bh_usb_address_pool_unretire(&e->addr_pool, dev->address) == BH_USB_OK) {
                    dev->address_retiring = false;
                    dev->address_assigned = true;
                }
            }
            release_default_if_held(e, dev);
            dev->state = BH_USB_DEV_SET_ADDRESS_SETTLE;
            dev->deadline_ns = add_sat_u64(read_now_ns(e),
                                           e->config.set_address_settle_ns);
            dev->degraded = false;
            return BH_USB_OK;
        }
        clear_tx(dev);
        cleanup_complete(e, dev);
        return BH_USB_OK;
    }

    clear_tx(dev);
    uint64_t now = read_now_ns(e);

    if (comp->status != BH_USB_OK) {
        if (comp->status == BH_USB_ERR_DISCONNECTED ||
            comp->status == BH_USB_ERR_NO_DEVICE) {
            finalize_failure(e, dev, BH_USB_ERR_DISCONNECTED,
                             BH_USB_FAIL_REASON_DISCONNECTED, true);
            return BH_USB_OK;
        }
        if (tx_state == BH_USB_DEV_SET_ADDRESS) {
            /* Do not blindly retry SET_ADDRESS. Recover first. */
            begin_set_address_uncertain(e, dev, comp->status);
            return BH_USB_OK;
        }
        if ((comp->status == BH_USB_ERR_TIMEOUT || comp->status == BH_USB_ERR_IO) &&
            dev->retry_count < e->config.max_retries) {
            dev->retry_count++;
            bh_usb_status_t rst = retry_current_step(e, dev);
            if (rst != BH_USB_OK) {
                fail_device(e, dev, rst, BH_USB_FAIL_REASON_PROTOCOL, false);
            }
            return BH_USB_OK;
        }
        fail_device(e, dev, comp->status,
                    comp->status == BH_USB_ERR_OVER_CURRENT
                        ? BH_USB_FAIL_REASON_OVER_CURRENT
                        : BH_USB_FAIL_REASON_PROTOCOL,
                    false);
        return BH_USB_OK;
    }

    dev->retry_count = 0u;

    switch (tx_state) {
    case BH_USB_DEV_GET_DEVICE_DESC_SHORT:
        if (comp->bytes_transferred < 8u) {
            fail_device(e, dev, BH_USB_ERR_DESCRIPTOR, BH_USB_FAIL_REASON_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        if (dev->scratch[0] != BH_USB_DESC_DEVICE_SIZE ||
            dev->scratch[1] != BH_USB_DESC_TYPE_DEVICE) {
            fail_device(e, dev, BH_USB_ERR_DESCRIPTOR, BH_USB_FAIL_REASON_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        if (!mps0_valid_for_speed(dev->scratch[7], dev->speed)) {
            fail_device(e, dev, BH_USB_ERR_DESCRIPTOR, BH_USB_FAIL_REASON_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        dev->ep0_max_packet_size = dev->scratch[7];

        {
            bh_usb_status_t st = bh_usb_address_pool_alloc(&e->addr_pool, &dev->address);
            if (st != BH_USB_OK) {
                fail_device(e, dev, st, BH_USB_FAIL_REASON_NO_ADDRESS, false);
                return BH_USB_OK;
            }
            dev->address_assigned = true;
        }
        {
            bh_usb_status_t st = start_set_address(e, dev);
            if (st != BH_USB_OK) {
                fail_device(e, dev, st, BH_USB_FAIL_REASON_PROTOCOL, false);
            }
        }
        return BH_USB_OK;

    case BH_USB_DEV_SET_ADDRESS:
        /*
         * Completion proves the device moved to its assigned address.
         * Default-address ownership may now be released.
         */
        release_default_if_held(e, dev);
        dev->state = BH_USB_DEV_SET_ADDRESS_SETTLE;
        dev->deadline_ns = add_sat_u64(now, e->config.set_address_settle_ns);
        return BH_USB_OK;

    case BH_USB_DEV_GET_DEVICE_DESC_FULL: {
        if (comp->bytes_transferred != BH_USB_DESC_DEVICE_SIZE) {
            fail_device(e, dev, BH_USB_ERR_DESCRIPTOR, BH_USB_FAIL_REASON_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        bh_usb_desc_status_t dst = bh_usb_parse_device_desc(dev->scratch,
                                                            comp->bytes_transferred,
                                                            &dev->device_desc);
        if (dst != BH_USB_DESC_OK) {
            dev->last_desc_error = dst;
            fail_device(e, dev, BH_USB_ERR_DESCRIPTOR, BH_USB_FAIL_REASON_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        bh_usb_status_t st = bh_usb_validate_device_for_speed(&dev->device_desc, dev->speed);
        if (st != BH_USB_OK) {
            fail_device(e, dev, st, BH_USB_FAIL_REASON_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        if (dev->device_desc.bMaxPacketSize0 != dev->ep0_max_packet_size) {
            fail_device(e, dev, BH_USB_ERR_DESCRIPTOR, BH_USB_FAIL_REASON_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        dst = bh_usb_classify_device(&dev->device_desc, &dev->device_class);
        if (dst != BH_USB_DESC_OK) {
            dev->last_desc_error = dst;
            fail_device(e, dev, BH_USB_ERR_DESCRIPTOR, BH_USB_FAIL_REASON_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        dev->config_index_next = 0u;
        dev->config_candidates_checked = 0u;
        dev->config_found = false;
        st = start_get_config_header(e, dev);
        if (st != BH_USB_OK) {
            fail_device(e, dev, st, BH_USB_FAIL_REASON_PROTOCOL, false);
        }
        return BH_USB_OK;
    }

    case BH_USB_DEV_GET_CONFIG_HEADER: {
        if (comp->bytes_transferred != BH_USB_DESC_CONFIGURATION_SIZE) {
            fail_device(e, dev, BH_USB_ERR_DESCRIPTOR, BH_USB_FAIL_REASON_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        bh_usb_desc_status_t dst = bh_usb_parse_config_desc(dev->scratch,
                                                            comp->bytes_transferred,
                                                            &dev->config_desc);
        if (dst != BH_USB_DESC_OK) {
            dev->last_desc_error = dst;
            fail_device(e, dev, BH_USB_ERR_DESCRIPTOR, BH_USB_FAIL_REASON_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        if (dev->config_desc.wTotalLength > BH_USB_ENUM_CONFIG_BUF_SIZE) {
            fail_device(e, dev, BH_USB_ERR_LIMIT, BH_USB_FAIL_REASON_RESOURCE_LIMIT, false);
            return BH_USB_OK;
        }
        bh_usb_status_t st = start_get_config_full(e, dev);
        if (st != BH_USB_OK) {
            fail_device(e, dev, st, BH_USB_FAIL_REASON_RESOURCE_LIMIT, false);
        }
        return BH_USB_OK;
    }

    case BH_USB_DEV_GET_CONFIG_FULL: {
        if (comp->bytes_transferred != dev->config_desc.wTotalLength) {
            fail_device(e, dev, BH_USB_ERR_DESCRIPTOR, BH_USB_FAIL_REASON_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        dev->state = BH_USB_DEV_VALIDATE_DESCRIPTORS;
        bh_usb_desc_status_t dst = bh_usb_validate_configuration(dev->scratch,
                                                                 comp->bytes_transferred,
                                                                 &dev->config_summary);
        if (dst != BH_USB_DESC_OK) {
            dev->last_desc_error = dst;
            fail_device(e, dev, BH_USB_ERR_DESCRIPTOR, BH_USB_FAIL_REASON_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        bh_usb_status_t st = bh_usb_validate_config_for_speed(dev->scratch,
                                                              comp->bytes_transferred,
                                                              dev->speed);
        if (st != BH_USB_OK) {
            fail_device(e, dev, st, BH_USB_FAIL_REASON_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        st = populate_interfaces(dev, comp->bytes_transferred);
        if (st != BH_USB_OK) {
            fail_device(e, dev, st,
                        st == BH_USB_ERR_LIMIT ? BH_USB_FAIL_REASON_RESOURCE_LIMIT
                                               : BH_USB_FAIL_REASON_DESCRIPTOR,
                        false);
            return BH_USB_OK;
        }

        dev->state = BH_USB_DEV_SELECT_CONFIG;
        dev->config_candidates_checked++;
        uint8_t pref = e->config.preferred_config_value;
        if (pref == 0u || dev->config_desc.bConfigurationValue == pref) {
            dev->selected_config_value = dev->config_desc.bConfigurationValue;
            dev->config_found = true;
            st = start_set_configuration(e, dev);
            if (st != BH_USB_OK) {
                fail_device(e, dev, st, BH_USB_FAIL_REASON_PROTOCOL, false);
            }
            return BH_USB_OK;
        }

        if ((uint8_t)(dev->config_index_next + 1u) < dev->device_desc.bNumConfigurations) {
            dev->config_index_next++;
            st = start_get_config_header(e, dev);
            if (st != BH_USB_OK) {
                fail_device(e, dev, st, BH_USB_FAIL_REASON_PROTOCOL, false);
            }
            return BH_USB_OK;
        }

        fail_device(e, dev, BH_USB_ERR_DESCRIPTOR, BH_USB_FAIL_REASON_DESCRIPTOR, false);
        return BH_USB_OK;
    }

    case BH_USB_DEV_SET_CONFIGURATION:
        dev->configured = true;
        dev->ready_for_class_drivers = true;
        dev->state = BH_USB_DEV_CONFIGURED;
        e->completed_enumerations++;
        return BH_USB_OK;

    default:
        fail_device(e, dev, BH_USB_ERR_BAD_STATE, BH_USB_FAIL_REASON_PROTOCOL, false);
        return BH_USB_OK;
    }
}

static void tick_device(bh_usb_enumerator_t *e, bh_usb_device_t *dev, uint64_t now)
{
    if (dev->state == BH_USB_DEV_DISCONNECTED ||
        dev->state == BH_USB_DEV_FAILED ||
        dev->state == BH_USB_DEV_CONFIGURED ||
        dev->state == BH_USB_DEV_QUARANTINED) {
        return;
    }

    if (dev->state == BH_USB_DEV_CLEANUP_WAIT) {
        tick_cleanup_wait(e, dev, now);
        return;
    }
    if (dev->state == BH_USB_DEV_SET_ADDRESS_UNCERTAIN) {
        recover_set_address_uncertain(e, dev, now);
        return;
    }

    /* Check in-flight control transfer timeout. */
    if (dev->tx_in_flight) {
        if (now < dev->deadline_ns) {
            return;
        }
        if (dev->active_tx_state == BH_USB_DEV_SET_ADDRESS) {
            /*
             * Lost SET_ADDRESS completion. Do not retry the address-changing
             * request. Confirm cancellation first, then recover the port.
             */
            retire_address(e, dev);
            bh_usb_status_t cst = e->transport->cancel_transfer(e->transport_ctx,
                                                                dev->active_tx_id);
            dev->last_cancel_result = cst;
            if (cst == BH_USB_OK) {
                clear_tx(dev);
                begin_set_address_uncertain(e, dev, BH_USB_ERR_TIMEOUT);
            } else {
                begin_cleanup(e, dev, BH_USB_ERR_TIMEOUT,
                              BH_USB_FAIL_REASON_SET_ADDRESS_AMBIGUOUS, false, true);
            }
            return;
        }

        bh_usb_status_t cst = e->transport->cancel_transfer(e->transport_ctx,
                                                            dev->active_tx_id);
        dev->last_cancel_result = cst;
        if (cst == BH_USB_OK) {
            clear_tx(dev);
            if (dev->retry_count < e->config.max_retries) {
                dev->retry_count++;
                bh_usb_status_t rst = retry_current_step(e, dev);
                if (rst != BH_USB_OK) {
                    fail_device(e, dev, rst, BH_USB_FAIL_REASON_PROTOCOL, false);
                }
            } else {
                finalize_failure(e, dev, BH_USB_ERR_TIMEOUT,
                                 BH_USB_FAIL_REASON_TIMEOUT, false);
            }
        } else {
            /* Cancellation not proven: retain everything and wait/recover. */
            begin_cleanup(e, dev, BH_USB_ERR_TIMEOUT,
                          BH_USB_FAIL_REASON_CANCEL_UNCONFIRMED, false, false);
        }
        return;
    }

    switch (dev->state) {
    case BH_USB_DEV_DEFAULT_ADDR_WAIT: {
        bh_usb_status_t st = bh_usb_address_pool_acquire_default(&e->addr_pool, dev->port);
        if (st == BH_USB_OK) {
            dev->holds_default_addr = true;
            start_reset_assert(e, dev, now);
            return;
        }
        if (st == BH_USB_ERR_BUSY) {
            if (now >= dev->wait_deadline_ns) {
                dev->last_error = BH_USB_ERR_TIMEOUT;
                dev->fail_reason = BH_USB_FAIL_REASON_TIMEOUT;
                dev->state = BH_USB_DEV_FAILED;
                e->failed_enumerations++;
            }
            return;
        }
        dev->last_error = st;
        dev->fail_reason = BH_USB_FAIL_REASON_PROTOCOL;
        dev->state = BH_USB_DEV_FAILED;
        e->failed_enumerations++;
        return;
    }

    default:
        break;
    }

    if (now < dev->deadline_ns) {
        return;
    }

    bh_usb_port_status_t pst;
    bh_usb_status_t st;

    switch (dev->state) {
    case BH_USB_DEV_DEBOUNCE: {
        /* Validate port state before taking default-address ownership. */
        bool disc = query_port_status(e, dev, &pst, &st);
        if (disc) {
            fail_device(e, dev, BH_USB_ERR_DISCONNECTED,
                        BH_USB_FAIL_REASON_DISCONNECTED, true);
            return;
        }
        if (st != BH_USB_OK) {
            (void)handle_port_query_failure(e, dev, st, now);
            return;
        }
        if (pst.overcurrent) {
            fail_device(e, dev, BH_USB_ERR_OVER_CURRENT,
                        BH_USB_FAIL_REASON_OVER_CURRENT, false);
            return;
        }
        if (pst.reset_active) {
            /* Port still in reset from a previous owner: wait one interval. */
            dev->deadline_ns = add_sat_u64(now, e->config.reset_recovery_ns);
            return;
        }
        if (pst.speed == BH_USB_SPEED_UNKNOWN) {
            dev->speed = BH_USB_SPEED_UNKNOWN;
            fail_device(e, dev, BH_USB_ERR_UNSUPPORTED, BH_USB_FAIL_REASON_PROTOCOL, false);
            return;
        }
        dev->speed = pst.speed;
        dev->retry_count = 0u;

        /*
         * Reserve default-address ownership BEFORE asserting reset, so no
         * other port can enable a device that can answer at address 0.
         */
        st = bh_usb_address_pool_acquire_default(&e->addr_pool, dev->port);
        if (st == BH_USB_ERR_BUSY) {
            dev->state = BH_USB_DEV_DEFAULT_ADDR_WAIT;
            dev->wait_deadline_ns = add_sat_u64(now, e->config.default_addr_wait_ns);
            return;
        }
        if (st != BH_USB_OK) {
            fail_device(e, dev, st, BH_USB_FAIL_REASON_PROTOCOL, false);
            return;
        }
        dev->holds_default_addr = true;
        start_reset_assert(e, dev, now);
        return;
    }

    case BH_USB_DEV_RESET_ASSERT:
        st = e->transport->reset_port(e->transport_ctx, dev->port, false);
        dev->reset_asserted = false;
        if (st != BH_USB_OK && st != BH_USB_IN_PROGRESS) {
            fail_device(e, dev, st, BH_USB_FAIL_REASON_RESET, false);
            return;
        }
        dev->state = BH_USB_DEV_RESET_RECOVERY;
        dev->deadline_ns = add_sat_u64(now, e->config.reset_recovery_ns);
        return;

    case BH_USB_DEV_RESET_RECOVERY: {
        bool disc = query_port_status(e, dev, &pst, &st);
        if (disc) {
            fail_device(e, dev, BH_USB_ERR_DISCONNECTED,
                        BH_USB_FAIL_REASON_DISCONNECTED, true);
            return;
        }
        if (st != BH_USB_OK) {
            (void)handle_port_query_failure(e, dev, st, now);
            return;
        }
        if (pst.overcurrent) {
            fail_device(e, dev, BH_USB_ERR_OVER_CURRENT,
                        BH_USB_FAIL_REASON_OVER_CURRENT, false);
            return;
        }
        if (!pst.enabled || pst.reset_active) {
            if (dev->retry_count < e->config.max_retries) {
                dev->retry_count++;
                dev->deadline_ns = add_sat_u64(now, e->config.reset_recovery_ns);
                return;
            }
            fail_device(e, dev, BH_USB_ERR_PROTOCOL, BH_USB_FAIL_REASON_PORT_STATUS, false);
            return;
        }
        if (pst.speed == BH_USB_SPEED_UNKNOWN) {
            fail_device(e, dev, BH_USB_ERR_UNSUPPORTED, BH_USB_FAIL_REASON_PROTOCOL, false);
            return;
        }
        dev->speed = pst.speed;
        dev->retry_count = 0u;
        dev->state = BH_USB_DEV_DEFAULT_ADDR;
        dev->ep0_max_packet_size = 8u;
        st = start_get_device_desc_short(e, dev);
        if (st != BH_USB_OK) {
            fail_device(e, dev, st, BH_USB_FAIL_REASON_PROTOCOL, false);
        }
        return;
    }

    case BH_USB_DEV_SET_ADDRESS_SETTLE: {
        bool disc = query_port_status(e, dev, &pst, &st);
        if (disc) {
            fail_device(e, dev, BH_USB_ERR_DISCONNECTED,
                        BH_USB_FAIL_REASON_DISCONNECTED, true);
            return;
        }
        if (st != BH_USB_OK) {
            (void)handle_port_query_failure(e, dev, st, now);
            return;
        }
        if (pst.overcurrent) {
            fail_device(e, dev, BH_USB_ERR_OVER_CURRENT,
                        BH_USB_FAIL_REASON_OVER_CURRENT, false);
            return;
        }
        if (!pst.connected) {
            fail_device(e, dev, BH_USB_ERR_DISCONNECTED,
                        BH_USB_FAIL_REASON_DISCONNECTED, true);
            return;
        }
        st = start_get_device_desc_full(e, dev);
        if (st != BH_USB_OK) {
            fail_device(e, dev, st, BH_USB_FAIL_REASON_PROTOCOL, false);
        }
        return;
    }

    default:
        return;
    }
}

bh_usb_status_t bh_usb_enum_tick(bh_usb_enumerator_t *e)
{
    if (!e) {
        return BH_USB_ERR_INVALID_ARG;
    }
    uint64_t now = read_now_ns(e);
    for (uint32_t i = 0u; i < BH_USB_ENUM_MAX_DEVICES; i++) {
        if (e->devices[i].in_use) {
            tick_device(e, &e->devices[i], now);
        }
    }
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_enum_reclaim_quarantined(bh_usb_enumerator_t *e,
                                                uint32_t port)
{
    if (!e) {
        return BH_USB_ERR_INVALID_ARG;
    }
    bh_usb_device_t *dev = find_device_by_port(e, port);
    if (!dev) {
        return BH_USB_ERR_NO_DEVICE;
    }
    if (!dev->quarantined && dev->state != BH_USB_DEV_QUARANTINED &&
        dev->state != BH_USB_DEV_CLEANUP_WAIT) {
        return BH_USB_ERR_BAD_STATE;
    }

    bool confirmed = false;
    bh_usb_status_t first_err = BH_USB_ERR_IO;

    bh_usb_status_t rst = BH_USB_OK;
    if (attempt_port_recovery(e, dev, &rst)) {
        confirmed = true;
        e->port_recoveries++;
    } else {
        first_err = rst;
        if (e->transport->controller_recover &&
            e->transport->controller_recover(e->transport_ctx) == BH_USB_OK) {
            confirmed = true;
            e->controller_recoveries++;
            e->controller_degraded = false;
        } else {
            e->controller_degraded = true;
        }
    }

    if (!confirmed) {
        return first_err;
    }

    clear_tx(dev);
    dev->cancel_pending = false;
    dev->cleanup_needs_recovery = false;
    dev->cleanup_set_address_uncertain = false;
    e->controller_degraded = false;
    release_default_if_held(e, dev);
    release_address_confirmed(e, dev);
    dev->quarantined = false;
    dev->degraded = false;
    if (dev->detached_during_cleanup) {
        dev->detached_during_cleanup = false;
        dev->state = BH_USB_DEV_DISCONNECTED;
        dev->in_use = false;
    } else {
        dev->state = BH_USB_DEV_FAILED;
    }
    return BH_USB_OK;
}

const bh_usb_device_t *bh_usb_enum_get_device(const bh_usb_enumerator_t *e,
                                              uint32_t port)
{
    if (!e) {
        return NULL;
    }
    for (uint32_t i = 0u; i < BH_USB_ENUM_MAX_DEVICES; i++) {
        if (e->devices[i].in_use && e->devices[i].port == port) {
            return &e->devices[i];
        }
    }
    return NULL;
}
