#include "sensor_hub.h"

#include <string.h>

static bool caller_has_right(const bh_sensor_caller_t *caller, uint32_t right) {
    return caller != NULL && caller->caller_id != 0u && (caller->rights & right) == right;
}

static bh_sensor_descriptor_t *find_sensor(bh_sensor_hub_t *hub, uint32_t sensor_id) {
    if (!hub || sensor_id == 0u) return NULL;
    for (size_t i = 0u; i < BH_SENSOR_HUB_MAX_SENSORS; i++) {
        if (hub->sensors[i].in_use && hub->sensors[i].sensor_id == sensor_id) {
            return &hub->sensors[i];
        }
    }
    return NULL;
}

static bool config_valid(const bh_sensor_config_t *cfg) {
    if (!cfg || cfg->sample_rate_hz == 0u || cfg->staleness_timeout_ns == 0u) {
        return false;
    }
    if (cfg->check_bounds) {
        if (!__builtin_isfinite(cfg->min_valid) || !__builtin_isfinite(cfg->max_valid) ||
            cfg->min_valid > cfg->max_valid) {
            return false;
        }
    }
    return true;
}

static void record_fault(bh_sensor_descriptor_t *desc, bh_sensor_fault_t fault) {
    desc->last_fault = fault;
    desc->fault_count++;
}

/* To matching subscribers (exact sensor_id or wildcard 0) */
static void deliver(bh_sensor_hub_t *hub, const bh_sensor_reading_t *reading) {
    for (size_t i = 0u; i < BH_SENSOR_HUB_MAX_SUBS; i++) {
        const bh_sensor_sub_t *sub = &hub->subs[i];
        if (sub->in_use && (sub->sensor_id == 0u || sub->sensor_id == reading->sensor_id) &&
            sub->cb != NULL) {
            sub->cb(sub->subscriber_id, reading, sub->ctx);
        }
    }
}

void bh_sensor_hub_init(bh_sensor_hub_t *hub) {
    if (!hub) return;
    memset(hub, 0, sizeof(*hub));
}

bool bh_sensor_backend_enabled(bh_sensor_backend_t backend) {
    switch (backend) {
        case BH_SENSOR_BACKEND_VIRTUAL: return BH_SENSOR_ENABLE_VIRTUAL != 0;
        case BH_SENSOR_BACKEND_GPIO:    return BH_SENSOR_ENABLE_GPIO != 0;
        case BH_SENSOR_BACKEND_ADC:     return BH_SENSOR_ENABLE_ADC != 0;
        case BH_SENSOR_BACKEND_I2C:     return BH_SENSOR_ENABLE_I2C != 0;
        case BH_SENSOR_BACKEND_SPI:     return BH_SENSOR_ENABLE_SPI != 0;
        case BH_SENSOR_BACKEND_CAN:     return BH_SENSOR_ENABLE_CAN != 0;
        case BH_SENSOR_BACKEND_MODBUS:  return BH_SENSOR_ENABLE_MODBUS != 0;
        case BH_SENSOR_BACKEND_SHM:     return BH_SENSOR_ENABLE_SHM != 0;
        default:                        return false;
    }
}

bh_sensor_status_t bh_sensor_hub_register(bh_sensor_hub_t *hub,
                                          const bh_sensor_caller_t *caller,
                                          uint32_t sensor_id,
                                          const char *name,
                                          bh_sensor_backend_t backend,
                                          bh_sensor_unit_t unit,
                                          const bh_sensor_config_t *cfg) {
    if (!caller_has_right(caller, BH_SENSOR_RIGHT_REGISTER)) {
        return BH_SENSOR_ERR_DENIED;
    }
    if (!hub || sensor_id == 0u || !config_valid(cfg)) {
        return BH_SENSOR_ERR_INVALID_ARG;
    }
    if (!bh_sensor_backend_enabled(backend)) {
        return BH_SENSOR_ERR_UNSUPPORTED;
    }
    if (find_sensor(hub, sensor_id) != NULL) {
        return BH_SENSOR_ERR_EXISTS;
    }

    for (size_t i = 0u; i < BH_SENSOR_HUB_MAX_SENSORS; i++) {
        if (!hub->sensors[i].in_use) {
            bh_sensor_descriptor_t *d = &hub->sensors[i];
            memset(d, 0, sizeof(*d));
            d->in_use = true;
            d->sensor_id = sensor_id;
            d->publisher_id = caller->caller_id;
            d->backend = backend;
            d->unit = unit;
            d->cfg = *cfg;
            d->cal.scale = 1.0f;
            d->cal.offset = 0.0f;
            d->cal.enabled = false;
            if (name) {
                size_t n = 0u;
                while (name[n] != '\0' && n + 1u < BH_SENSOR_HUB_MAX_NAME) {
                    d->name[n] = name[n];
                    n++;
                }
                d->name[n] = '\0';
            }
            return BH_SENSOR_OK;
        }
    }
    return BH_SENSOR_ERR_FULL;
}

bh_sensor_status_t bh_sensor_hub_set_calibration(bh_sensor_hub_t *hub,
                                                 const bh_sensor_caller_t *caller,
                                                 uint32_t sensor_id,
                                                 const bh_sensor_calibration_t *cal) {
    if (!caller_has_right(caller, BH_SENSOR_RIGHT_CONFIGURE)) {
        return BH_SENSOR_ERR_DENIED;
    }
    if (!hub || !cal) {
        return BH_SENSOR_ERR_INVALID_ARG;
    }
    bh_sensor_descriptor_t *d = find_sensor(hub, sensor_id);
    if (!d) {
        return BH_SENSOR_ERR_NOT_FOUND;
    }
    if (!__builtin_isfinite(cal->scale) || !__builtin_isfinite(cal->offset)) {
        record_fault(d, BH_SENSOR_FAULT_CALIBRATION);
        return BH_SENSOR_ERR_IMPLAUSIBLE;
    }
    d->cal = *cal;
    return BH_SENSOR_OK;
}

bh_sensor_status_t bh_sensor_hub_configure(bh_sensor_hub_t *hub,
                                           const bh_sensor_caller_t *caller,
                                           uint32_t sensor_id,
                                           const bh_sensor_config_t *cfg) {
    if (!caller_has_right(caller, BH_SENSOR_RIGHT_CONFIGURE)) {
        return BH_SENSOR_ERR_DENIED;
    }
    if (!hub || !config_valid(cfg)) {
        return BH_SENSOR_ERR_INVALID_ARG;
    }
    bh_sensor_descriptor_t *d = find_sensor(hub, sensor_id);
    if (!d) {
        return BH_SENSOR_ERR_NOT_FOUND;
    }
    d->cfg = *cfg;
    return BH_SENSOR_OK;
}

bh_sensor_status_t bh_sensor_hub_set_publisher(bh_sensor_hub_t *hub,
                                               const bh_sensor_caller_t *caller,
                                               uint32_t sensor_id,
                                               uint32_t publisher_id) {
    if (!caller_has_right(caller, BH_SENSOR_RIGHT_CONFIGURE)) {
        return BH_SENSOR_ERR_DENIED;
    }
    if (!hub || publisher_id == 0u) {
        return BH_SENSOR_ERR_INVALID_ARG;
    }
    bh_sensor_descriptor_t *d = find_sensor(hub, sensor_id);
    if (!d) {
        return BH_SENSOR_ERR_NOT_FOUND;
    }
    d->publisher_id = publisher_id;
    return BH_SENSOR_OK;
}

uint32_t bh_sensor_hub_check_silence(bh_sensor_hub_t *hub, uint64_t now_ns) {
    if (!hub) return 0u;
    uint32_t found = 0u;
    for (size_t i = 0u; i < BH_SENSOR_HUB_MAX_SENSORS; i++) {
        bh_sensor_descriptor_t *d = &hub->sensors[i];
        if (!d->in_use || d->is_silent) continue;
        if (!d->is_watched) {
            d->is_watched = true;
            d->heard_ns = now_ns;
            continue;
        }
        if (now_ns < d->heard_ns || now_ns - d->heard_ns <= d->cfg.staleness_timeout_ns) continue;
        d->is_silent = true;
        record_fault(d, BH_SENSOR_FAULT_SILENT);
        const bh_sensor_reading_t lost = {
            .sensor_id = d->sensor_id,
            .timestamp_ns = d->last_timestamp_ns,
            .unit = d->unit,
            .fault = BH_SENSOR_FAULT_SILENT,
            .valid = false
        };
        deliver(hub, &lost);
        found++;
    }
    return found;
}

bh_sensor_status_t bh_sensor_hub_subscribe(bh_sensor_hub_t *hub,
                                           const bh_sensor_caller_t *caller,
                                           uint32_t sensor_id,
                                           bh_sensor_deliver_fn_t cb,
                                           void *ctx) {
    if (!caller_has_right(caller, BH_SENSOR_RIGHT_SUBSCRIBE)) {
        return BH_SENSOR_ERR_DENIED;
    }
    if (!hub || !cb) {
        return BH_SENSOR_ERR_INVALID_ARG;
    }
    if (sensor_id != 0u && find_sensor(hub, sensor_id) == NULL) {
        return BH_SENSOR_ERR_NOT_FOUND;
    }
    for (size_t i = 0u; i < BH_SENSOR_HUB_MAX_SUBS; i++) {
        if (hub->subs[i].in_use &&
            hub->subs[i].subscriber_id == caller->caller_id &&
            hub->subs[i].sensor_id == sensor_id) {
            hub->subs[i].cb = cb;
            hub->subs[i].ctx = ctx;
            return BH_SENSOR_OK;
        }
    }
    for (size_t i = 0u; i < BH_SENSOR_HUB_MAX_SUBS; i++) {
        if (!hub->subs[i].in_use) {
            hub->subs[i].in_use = true;
            hub->subs[i].subscriber_id = caller->caller_id;
            hub->subs[i].sensor_id = sensor_id;
            hub->subs[i].cb = cb;
            hub->subs[i].ctx = ctx;
            return BH_SENSOR_OK;
        }
    }
    return BH_SENSOR_ERR_FULL;
}

bh_sensor_status_t bh_sensor_hub_unsubscribe(bh_sensor_hub_t *hub,
                                             const bh_sensor_caller_t *caller,
                                             uint32_t sensor_id) {
    if (!caller_has_right(caller, BH_SENSOR_RIGHT_SUBSCRIBE)) {
        return BH_SENSOR_ERR_DENIED;
    }
    if (!hub) {
        return BH_SENSOR_ERR_INVALID_ARG;
    }
    for (size_t i = 0u; i < BH_SENSOR_HUB_MAX_SUBS; i++) {
        if (hub->subs[i].in_use &&
            hub->subs[i].subscriber_id == caller->caller_id &&
            hub->subs[i].sensor_id == sensor_id) {
            memset(&hub->subs[i], 0, sizeof(hub->subs[i]));
            return BH_SENSOR_OK;
        }
    }
    return BH_SENSOR_ERR_NOT_FOUND;
}

bh_sensor_status_t bh_sensor_hub_report_fault(bh_sensor_hub_t *hub,
                                              const bh_sensor_caller_t *caller,
                                              uint32_t sensor_id,
                                              bh_sensor_fault_t fault,
                                              bool disconnected) {
    if (!caller_has_right(caller, BH_SENSOR_RIGHT_FAULT_ADMIN)) {
        return BH_SENSOR_ERR_DENIED;
    }
    if (!hub) {
        return BH_SENSOR_ERR_INVALID_ARG;
    }
    bh_sensor_descriptor_t *d = find_sensor(hub, sensor_id);
    if (!d) {
        return BH_SENSOR_ERR_NOT_FOUND;
    }
    d->disconnected = disconnected;
    if (fault == BH_SENSOR_FAULT_NONE) {
        d->last_fault = BH_SENSOR_FAULT_NONE;
    } else {
        record_fault(d, fault);
    }
    return BH_SENSOR_OK;
}

bh_sensor_status_t bh_sensor_hub_publish(bh_sensor_hub_t *hub,
                                         const bh_sensor_caller_t *caller,
                                         uint32_t sensor_id,
                                         float raw_value,
                                         uint64_t sample_ts_ns,
                                         uint64_t now_ns,
                                         bh_sensor_reading_t *out_reading) {
    if (!caller_has_right(caller, BH_SENSOR_RIGHT_PUBLISH)) {
        return BH_SENSOR_ERR_DENIED;
    }
    if (!hub) {
        return BH_SENSOR_ERR_INVALID_ARG;
    }
    bh_sensor_descriptor_t *d = find_sensor(hub, sensor_id);
    if (!d) {
        return BH_SENSOR_ERR_NOT_FOUND;
    }
    if (d->publisher_id != caller->caller_id) {
        return BH_SENSOR_ERR_DENIED;
    }

    bh_sensor_reading_t r = {
        .sensor_id = sensor_id,
        .timestamp_ns = sample_ts_ns,
        .raw_value = raw_value,
        .value = raw_value,
        .unit = d->unit,
        .fault = BH_SENSOR_FAULT_NONE,
        .valid = false
    };

    if (d->disconnected) {
        r.fault = BH_SENSOR_FAULT_DISCONNECTED;
        record_fault(d, r.fault);
        if (out_reading) *out_reading = r;
        return BH_SENSOR_ERR_FAULT;
    }

    /* Freshness: reject future timestamps and expired samples. */
    if (sample_ts_ns > now_ns || (now_ns - sample_ts_ns) > d->cfg.staleness_timeout_ns) {
        r.fault = BH_SENSOR_FAULT_STALE;
        record_fault(d, r.fault);
        if (out_reading) *out_reading = r;
        return BH_SENSOR_ERR_STALE;
    }

    if (d->sample_count != 0u && sample_ts_ns <= d->last_timestamp_ns) {
        r.fault = BH_SENSOR_FAULT_REPLAYED;
        record_fault(d, r.fault);
        if (out_reading) *out_reading = r;
        return BH_SENSOR_ERR_REPLAYED;
    }

    if (!__builtin_isfinite(raw_value)) {
        r.fault = BH_SENSOR_FAULT_IMPLAUSIBLE;
        record_fault(d, r.fault);
        if (out_reading) *out_reading = r;
        return BH_SENSOR_ERR_IMPLAUSIBLE;
    }

    /* Calibration: affine transform with overflow/NaN check. */
    float cal_val = d->cal.enabled ? (raw_value * d->cal.scale + d->cal.offset) : raw_value;
    if (!__builtin_isfinite(cal_val)) {
        r.fault = BH_SENSOR_FAULT_CALIBRATION;
        record_fault(d, r.fault);
        if (out_reading) *out_reading = r;
        return BH_SENSOR_ERR_IMPLAUSIBLE;
    }
    r.value = cal_val;

    /* Plausibility bounds check on calibrated physical value. */
    if (d->cfg.check_bounds && (cal_val < d->cfg.min_valid || cal_val > d->cfg.max_valid)) {
        r.fault = BH_SENSOR_FAULT_IMPLAUSIBLE;
        record_fault(d, r.fault);
        if (out_reading) *out_reading = r;
        return BH_SENSOR_ERR_IMPLAUSIBLE;
    }

    r.valid = true;
    d->last_fault = BH_SENSOR_FAULT_NONE;
    d->last_timestamp_ns = sample_ts_ns;
    d->heard_ns = now_ns;
    d->is_watched = true;
    d->is_silent = false;
    d->sample_count++;

    /* Bounded ring buffer: overwrite oldest and count drop when full. */
    if (hub->ring_count == BH_SENSOR_HUB_RING_CAPACITY) {
        hub->dropped_samples++;
    } else {
        hub->ring_count++;
    }
    hub->ring[hub->ring_head] = r;
    hub->ring_head = (hub->ring_head + 1u) % BH_SENSOR_HUB_RING_CAPACITY;

    if (out_reading) {
        *out_reading = r;
    }

    deliver(hub, &r);
    return BH_SENSOR_OK;
}

bool bh_sensor_hub_pop_buffered(bh_sensor_hub_t *hub,
                                bh_sensor_reading_t *out_reading) {
    if (!hub || !out_reading || hub->ring_count == 0u) {
        return false;
    }
    size_t tail = (hub->ring_head + BH_SENSOR_HUB_RING_CAPACITY - hub->ring_count) %
                  BH_SENSOR_HUB_RING_CAPACITY;
    *out_reading = hub->ring[tail];
    hub->ring_count--;
    return true;
}

const bh_sensor_descriptor_t *bh_sensor_hub_get_descriptor(const bh_sensor_hub_t *hub,
                                                           uint32_t sensor_id) {
    if (!hub || sensor_id == 0u) return NULL;
    for (size_t i = 0u; i < BH_SENSOR_HUB_MAX_SENSORS; i++) {
        if (hub->sensors[i].in_use && hub->sensors[i].sensor_id == sensor_id) {
            return &hub->sensors[i];
        }
    }
    return NULL;
}
