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
    cfg.max_retries = BH_USB_DEFAULT_MAX_RETRIES;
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

static bh_usb_device_t *alloc_device_slot(bh_usb_enumerator_t *e, uint32_t port)
{
    for (uint32_t i = 0u; i < BH_USB_ENUM_MAX_DEVICES; i++) {
        if (!e->devices[i].in_use) {
            bh_usb_device_t *d = &e->devices[i];
            zero_bytes(d, sizeof(*d));
            d->in_use = true;
            d->port = port;
            e->next_generation++;
            d->generation = e->next_generation;
            return d;
        }
    }
    return NULL;
}

static void release_device_resources(bh_usb_enumerator_t *e, bh_usb_device_t *dev)
{
    if (dev->reset_asserted) {
        (void)e->transport->reset_port(e->transport_ctx, dev->port, false);
        dev->reset_asserted = false;
    }
    if (dev->holds_default_addr) {
        (void)bh_usb_address_pool_release_default(&e->addr_pool, dev->port);
        dev->holds_default_addr = false;
    }
    if (dev->address_assigned || dev->address_retiring) {
        (void)bh_usb_address_pool_release(&e->addr_pool, dev->address);
        dev->address_assigned = false;
        dev->address_retiring = false;
        dev->address = 0u;
    }
    dev->tx_in_flight = false;
    dev->cancel_pending = false;
    dev->active_tx_id = 0u;
    dev->configured = false;
    dev->ready_for_class_drivers = false;
}

static void finish_device_failure(bh_usb_enumerator_t *e, bh_usb_device_t *dev,
                                  bh_usb_status_t err, bool detached)
{
    dev->last_error = err;
    dev->configured = false;
    dev->ready_for_class_drivers = false;

    if (dev->reset_asserted) {
        (void)e->transport->reset_port(e->transport_ctx, dev->port, false);
        dev->reset_asserted = false;
    }

    if (dev->tx_in_flight) {
        bh_usb_status_t cst = e->transport->cancel_transfer(e->transport_ctx, dev->active_tx_id);
        if (cst == BH_USB_IN_PROGRESS) {
            /* Keep default addr, assigned addr (marked retiring), and slot until cancel completes. */
            if (dev->address_assigned && !dev->address_retiring) {
                if (bh_usb_address_pool_mark_retiring(&e->addr_pool, dev->address) == BH_USB_OK) {
                    dev->address_assigned = false;
                    dev->address_retiring = true;
                }
            }
            dev->cancel_pending = true;
            dev->detached_during_cleanup = detached;
            dev->state = BH_USB_DEV_CLEANUP_WAIT;
            return;
        }
    }

    release_device_resources(e, dev);
    if (detached) {
        dev->state = BH_USB_DEV_DISCONNECTED;
        dev->in_use = false;
    } else {
        dev->state = BH_USB_DEV_FAILED;
        e->failed_enumerations++;
    }
}

static uint64_t next_tx_id(bh_usb_enumerator_t *e)
{
    e->next_tx_id++;
    if (e->next_tx_id == 0u) {
        e->next_tx_id = 1u;
    }
    return e->next_tx_id;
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

    if (data_len > 0u && req.direction == BH_USB_DIR_IN) {
        zero_bytes(dev->scratch, data_len);
    }

    uint64_t tx_id = next_tx_id(e);
    dev->active_tx_id = tx_id;
    dev->tx_in_flight = true;
    dev->cancel_pending = false;
    dev->expected_length = data_len;
    dev->state = next_state;
    dev->deadline_ns = add_sat_u64(read_now_ns(e), e->config.transfer_timeout_ns);

    st = e->transport->submit_control(e->transport_ctx, &req, tx_id);
    if (st != BH_USB_OK && st != BH_USB_IN_PROGRESS) {
        dev->tx_in_flight = false;
        dev->active_tx_id = 0u;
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
    case BH_USB_DEV_SET_ADDRESS:
        return start_set_address(e, dev);
    case BH_USB_DEV_GET_DEVICE_DESC_FULL:
        return start_get_device_desc_full(e, dev);
    case BH_USB_DEV_GET_CONFIG_HEADER:
        return start_get_config_header(e, dev);
    case BH_USB_DEV_GET_CONFIG_FULL:
        return start_get_config_full(e, dev);
    case BH_USB_DEV_SET_CONFIGURATION:
        return start_set_configuration(e, dev);
    default:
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
    if (cfg.transfer_timeout_ns == 0u) {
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
        if (existing->state == BH_USB_DEV_CLEANUP_WAIT) {
            return BH_USB_ERR_BUSY;
        }
        if (existing->state == BH_USB_DEV_FAILED ||
            existing->state == BH_USB_DEV_DISCONNECTED) {
            release_device_resources(e, existing);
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
    finish_device_failure(e, dev, BH_USB_ERR_DISCONNECTED, true);
    return BH_USB_OK;
}

bh_usb_status_t bh_usb_enum_on_completion(bh_usb_enumerator_t *e,
                                          const bh_usb_completion_t *comp)
{
    if (!e || !comp || comp->transaction_id == 0u) {
        return BH_USB_ERR_INVALID_ARG;
    }

    bh_usb_device_t *dev = find_device_by_port(e, comp->port);
    if (!dev || !dev->tx_in_flight || comp->transaction_id != dev->active_tx_id) {
        e->stale_completions_ignored++;
        return BH_USB_ERR_STALE;
    }

    /* Device-generation validation: an old completion must not touch a new device. */
    if (comp->generation != 0u && comp->generation != dev->generation) {
        e->stale_completions_ignored++;
        return BH_USB_ERR_STALE;
    }

    /* Completion ownership: device address must match the current device. */
    if (comp->device_address != 0u && dev->address != 0u &&
        comp->device_address != dev->address) {
        e->stale_completions_ignored++;
        return BH_USB_ERR_STALE;
    }

    dev->tx_in_flight = false;
    dev->active_tx_id = 0u;

    /* Deferred cleanup path: transport just confirmed cancel/completion. */
    if (dev->state == BH_USB_DEV_CLEANUP_WAIT) {
        bool detached = dev->detached_during_cleanup;
        release_device_resources(e, dev);
        if (detached) {
            dev->state = BH_USB_DEV_DISCONNECTED;
            dev->in_use = false;
        } else {
            dev->state = BH_USB_DEV_FAILED;
            e->failed_enumerations++;
        }
        return BH_USB_OK;
    }

    if (comp->status != BH_USB_OK) {
        if (comp->status == BH_USB_ERR_DISCONNECTED ||
            comp->status == BH_USB_ERR_NO_DEVICE) {
            finish_device_failure(e, dev, BH_USB_ERR_DISCONNECTED, true);
            return BH_USB_OK;
        }
        if ((comp->status == BH_USB_ERR_TIMEOUT || comp->status == BH_USB_ERR_IO) &&
            dev->retry_count < e->config.max_retries) {
            dev->retry_count++;
            bh_usb_status_t rst = retry_current_step(e, dev);
            if (rst != BH_USB_OK) {
                finish_device_failure(e, dev, rst, false);
            }
            return BH_USB_OK;
        }
        finish_device_failure(e, dev, comp->status, false);
        return BH_USB_OK;
    }

    dev->retry_count = 0u;
    bh_usb_status_t st = BH_USB_OK;
    uint64_t now = read_now_ns(e);

    switch (dev->state) {
    case BH_USB_DEV_GET_DEVICE_DESC_SHORT:
        /*
         * Explicit short-read validation: do NOT pass an 8-byte prefix to
         * bh_usb_parse_device_desc(), which requires all 18 bytes.
         */
        if (comp->bytes_transferred < 8u) {
            finish_device_failure(e, dev, BH_USB_ERR_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        if (dev->scratch[0] != BH_USB_DESC_DEVICE_SIZE ||
            dev->scratch[1] != BH_USB_DESC_TYPE_DEVICE) {
            finish_device_failure(e, dev, BH_USB_ERR_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        if (!mps0_valid_for_speed(dev->scratch[7], dev->speed)) {
            finish_device_failure(e, dev, BH_USB_ERR_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        dev->ep0_max_packet_size = dev->scratch[7];

        st = bh_usb_address_pool_alloc(&e->addr_pool, &dev->address);
        if (st != BH_USB_OK) {
            finish_device_failure(e, dev, st, false);
            return BH_USB_OK;
        }
        dev->address_assigned = true;

        st = start_set_address(e, dev);
        if (st != BH_USB_OK) {
            finish_device_failure(e, dev, st, false);
        }
        return BH_USB_OK;

    case BH_USB_DEV_SET_ADDRESS:
        if (dev->holds_default_addr) {
            (void)bh_usb_address_pool_release_default(&e->addr_pool, dev->port);
            dev->holds_default_addr = false;
        }
        dev->state = BH_USB_DEV_SET_ADDRESS_SETTLE;
        dev->deadline_ns = add_sat_u64(now, e->config.set_address_settle_ns);
        return BH_USB_OK;

    case BH_USB_DEV_GET_DEVICE_DESC_FULL: {
        if (comp->bytes_transferred != BH_USB_DESC_DEVICE_SIZE) {
            finish_device_failure(e, dev, BH_USB_ERR_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        bh_usb_desc_status_t dst = bh_usb_parse_device_desc(dev->scratch,
                                                            comp->bytes_transferred,
                                                            &dev->device_desc);
        if (dst != BH_USB_DESC_OK) {
            dev->last_desc_error = dst;
            finish_device_failure(e, dev, BH_USB_ERR_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        st = bh_usb_validate_device_for_speed(&dev->device_desc, dev->speed);
        if (st != BH_USB_OK) {
            finish_device_failure(e, dev, st, false);
            return BH_USB_OK;
        }
        if (dev->device_desc.bMaxPacketSize0 != dev->ep0_max_packet_size) {
            finish_device_failure(e, dev, BH_USB_ERR_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        dst = bh_usb_classify_device(&dev->device_desc, &dev->device_class);
        if (dst != BH_USB_DESC_OK) {
            dev->last_desc_error = dst;
            finish_device_failure(e, dev, BH_USB_ERR_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        dev->config_index_next = 0u;
        dev->config_candidates_checked = 0u;
        dev->config_found = false;
        st = start_get_config_header(e, dev);
        if (st != BH_USB_OK) {
            finish_device_failure(e, dev, st, false);
        }
        return BH_USB_OK;
    }

    case BH_USB_DEV_GET_CONFIG_HEADER: {
        if (comp->bytes_transferred != BH_USB_DESC_CONFIGURATION_SIZE) {
            finish_device_failure(e, dev, BH_USB_ERR_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        bh_usb_desc_status_t dst = bh_usb_parse_config_desc(dev->scratch,
                                                            comp->bytes_transferred,
                                                            &dev->config_desc);
        if (dst != BH_USB_DESC_OK) {
            dev->last_desc_error = dst;
            finish_device_failure(e, dev, BH_USB_ERR_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        if (dev->config_desc.wTotalLength > BH_USB_ENUM_CONFIG_BUF_SIZE) {
            finish_device_failure(e, dev, BH_USB_ERR_LIMIT, false);
            return BH_USB_OK;
        }
        st = start_get_config_full(e, dev);
        if (st != BH_USB_OK) {
            finish_device_failure(e, dev, st, false);
        }
        return BH_USB_OK;
    }

    case BH_USB_DEV_GET_CONFIG_FULL: {
        if (comp->bytes_transferred != dev->config_desc.wTotalLength) {
            finish_device_failure(e, dev, BH_USB_ERR_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        dev->state = BH_USB_DEV_VALIDATE_DESCRIPTORS;
        bh_usb_desc_status_t dst = bh_usb_validate_configuration(dev->scratch,
                                                                 comp->bytes_transferred,
                                                                 &dev->config_summary);
        if (dst != BH_USB_DESC_OK) {
            dev->last_desc_error = dst;
            finish_device_failure(e, dev, BH_USB_ERR_DESCRIPTOR, false);
            return BH_USB_OK;
        }
        st = bh_usb_validate_config_for_speed(dev->scratch, comp->bytes_transferred,
                                              dev->speed);
        if (st != BH_USB_OK) {
            finish_device_failure(e, dev, st, false);
            return BH_USB_OK;
        }
        st = populate_interfaces(dev, comp->bytes_transferred);
        if (st != BH_USB_OK) {
            finish_device_failure(e, dev, st, false);
            return BH_USB_OK;
        }
        (void)bh_usb_iface_manager_parse_config(&dev->iface_mgr, dev->scratch,
                                                comp->bytes_transferred);

        dev->state = BH_USB_DEV_SELECT_CONFIG;
        dev->config_candidates_checked++;
        uint8_t pref = e->config.preferred_config_value;
        if (pref == 0u || dev->config_desc.bConfigurationValue == pref) {
            dev->selected_config_value = dev->config_desc.bConfigurationValue;
            dev->config_found = true;
            st = start_set_configuration(e, dev);
            if (st != BH_USB_OK) {
                finish_device_failure(e, dev, st, false);
            }
            return BH_USB_OK;
        }

        if ((uint8_t)(dev->config_index_next + 1u) < dev->device_desc.bNumConfigurations) {
            dev->config_index_next++;
            st = start_get_config_header(e, dev);
            if (st != BH_USB_OK) {
                finish_device_failure(e, dev, st, false);
            }
            return BH_USB_OK;
        }

        /* Preferred configuration was not offered by the device. */
        finish_device_failure(e, dev, BH_USB_ERR_DESCRIPTOR, false);
        return BH_USB_OK;
    }

    case BH_USB_DEV_SET_CONFIGURATION:
        dev->configured = true;
        dev->ready_for_class_drivers = true;
        dev->state = BH_USB_DEV_CONFIGURED;
        e->completed_enumerations++;
        return BH_USB_OK;

    default:
        finish_device_failure(e, dev, BH_USB_ERR_BAD_STATE, false);
        return BH_USB_OK;
    }
}

static void tick_device(bh_usb_enumerator_t *e, bh_usb_device_t *dev, uint64_t now)
{
    if (dev->state == BH_USB_DEV_DISCONNECTED ||
        dev->state == BH_USB_DEV_FAILED ||
        dev->state == BH_USB_DEV_CONFIGURED ||
        dev->state == BH_USB_DEV_CLEANUP_WAIT) {
        return;
    }

    /* Check in-flight control transfer timeout. */
    if (dev->tx_in_flight) {
        if (now < dev->deadline_ns) {
            return;
        }
        bh_usb_status_t cst = e->transport->cancel_transfer(e->transport_ctx,
                                                            dev->active_tx_id);
        if (cst == BH_USB_IN_PROGRESS) {
            /* Do not retry or reuse buffers/addresses until transport confirms cancel. */
            if (dev->address_assigned && !dev->address_retiring) {
                if (bh_usb_address_pool_mark_retiring(&e->addr_pool, dev->address) == BH_USB_OK) {
                    dev->address_assigned = false;
                    dev->address_retiring = true;
                }
            }
            dev->cancel_pending = true;
            dev->detached_during_cleanup = false;
            dev->last_error = BH_USB_ERR_TIMEOUT;
            dev->state = BH_USB_DEV_CLEANUP_WAIT;
            return;
        }
        dev->tx_in_flight = false;
        dev->active_tx_id = 0u;
        if (dev->retry_count < e->config.max_retries) {
            dev->retry_count++;
            bh_usb_status_t rst = retry_current_step(e, dev);
            if (rst != BH_USB_OK) {
                finish_device_failure(e, dev, rst, false);
            }
        } else {
            finish_device_failure(e, dev, BH_USB_ERR_TIMEOUT, false);
        }
        return;
    }

    if (now < dev->deadline_ns) {
        return;
    }

    bh_usb_port_status_t pst;
    zero_bytes(&pst, sizeof(pst));
    bh_usb_status_t st;

    switch (dev->state) {
    case BH_USB_DEV_DEBOUNCE:
        st = e->transport->port_status(e->transport_ctx, dev->port, &pst);
        if (st != BH_USB_OK || !pst.connected) {
            finish_device_failure(e, dev, BH_USB_ERR_DISCONNECTED, true);
            return;
        }
        st = e->transport->reset_port(e->transport_ctx, dev->port, true);
        if (st != BH_USB_OK && st != BH_USB_IN_PROGRESS) {
            finish_device_failure(e, dev, st, false);
            return;
        }
        dev->reset_asserted = true;
        dev->state = BH_USB_DEV_RESET_ASSERT;
        dev->deadline_ns = add_sat_u64(now, e->config.reset_pulse_ns);
        return;

    case BH_USB_DEV_RESET_ASSERT:
        st = e->transport->reset_port(e->transport_ctx, dev->port, false);
        dev->reset_asserted = false;
        if (st != BH_USB_OK && st != BH_USB_IN_PROGRESS) {
            finish_device_failure(e, dev, st, false);
            return;
        }
        dev->state = BH_USB_DEV_RESET_RECOVERY;
        dev->deadline_ns = add_sat_u64(now, e->config.reset_recovery_ns);
        return;

    case BH_USB_DEV_RESET_RECOVERY:
        st = e->transport->port_status(e->transport_ctx, dev->port, &pst);
        if (st != BH_USB_OK || !pst.connected) {
            finish_device_failure(e, dev, BH_USB_ERR_DISCONNECTED, true);
            return;
        }
        if (pst.speed == BH_USB_SPEED_UNKNOWN) {
            finish_device_failure(e, dev, BH_USB_ERR_UNSUPPORTED, false);
            return;
        }
        dev->speed = pst.speed;

        st = bh_usb_address_pool_acquire_default(&e->addr_pool, dev->port);
        if (st == BH_USB_ERR_BUSY) {
            /* Another port is currently using default address 0; wait bounded ticks. */
            return;
        }
        if (st != BH_USB_OK) {
            finish_device_failure(e, dev, st, false);
            return;
        }
        dev->holds_default_addr = true;
        dev->state = BH_USB_DEV_DEFAULT_ADDR;
        dev->ep0_max_packet_size = 8u;
        st = start_get_device_desc_short(e, dev);
        if (st != BH_USB_OK) {
            finish_device_failure(e, dev, st, false);
        }
        return;

    case BH_USB_DEV_SET_ADDRESS_SETTLE:
        st = e->transport->port_status(e->transport_ctx, dev->port, &pst);
        if (st != BH_USB_OK || !pst.connected) {
            finish_device_failure(e, dev, BH_USB_ERR_DISCONNECTED, true);
            return;
        }
        st = start_get_device_desc_full(e, dev);
        if (st != BH_USB_OK) {
            finish_device_failure(e, dev, st, false);
        }
        return;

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
