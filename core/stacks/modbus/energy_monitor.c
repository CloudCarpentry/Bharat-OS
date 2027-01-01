#include "bharat/stacks/modbus/energy_monitor.h"

static void energy_saturating_increment(uint64_t *value) {
    if (*value != UINT64_MAX) (*value)++;
}

static uint64_t energy_saturating_add(uint64_t a, uint64_t b) {
    return a > UINT64_MAX - b ? UINT64_MAX : a + b;
}

static uint64_t energy_elapsed(uint64_t now_ns, uint64_t then_ns) {
    return (now_ns >= then_ns) ? (now_ns - then_ns) : 0u;
}

static bool energy_connection_status(bh_modbus_status_t st) {
    switch (st) {
        case BH_MODBUS_ERR_TIMEOUT:
        case BH_MODBUS_ERR_TRANSPORT:
        case BH_MODBUS_ERR_STREAM_FAULT:
        case BH_MODBUS_ERR_SESSION_FAULT:
        case BH_MODBUS_ERR_BAD_PROTO_ID:
        case BH_MODBUS_ERR_BAD_LENGTH:
        case BH_MODBUS_ERR_BAD_TX_ID:
        case BH_MODBUS_ERR_BAD_FRAME:
        case BH_MODBUS_ERR_BAD_UNIT_ID:
        case BH_MODBUS_ERR_BAD_CRC:
            return true;
        default:
            return false;
    }
}

static void energy_mark_failure(bh_energy_monitor_t *monitor,
                                bh_modbus_status_t error,
                                uint64_t now_ns,
                                bh_energy_sample_t *out) {
    energy_saturating_increment(&monitor->failed_polls);
    monitor->last_error = error;
    if (energy_connection_status(error)) {
        energy_saturating_increment(&monitor->connection_errors);
    }
    if (monitor->has_sample) {
        *out = monitor->last_sample;
        out->valid = false;
        out->stale = bh_energy_monitor_is_stale(monitor, now_ns);
        out->quality &= ~BH_ENERGY_QUALITY_VALID;
        if (out->stale) {
            out->quality |= BH_ENERGY_QUALITY_STALE;
        }
    } else {
        *out = (bh_energy_sample_t){0};
        out->timestamp_ns = now_ns;
    }
}

bh_modbus_status_t bh_energy_monitor_init_ex(bh_energy_monitor_t *monitor,
                                             const bh_energy_monitor_config_t *config,
                                             bh_energy_transport_t transport_kind,
                                             const bh_modbus_rtu_config_t *rtu_config,
                                             const bh_modbus_transport_t *transport) {
    if (!monitor || !config || !transport) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (config->timeout_ns == 0u || config->poll_interval_ns == 0u) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (!transport->send || !transport->recv || !transport->now_ns) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (transport_kind != BH_ENERGY_TRANSPORT_TCP && transport_kind != BH_ENERGY_TRANSPORT_RTU) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }
    if (transport_kind == BH_ENERGY_TRANSPORT_RTU && !rtu_config) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }

    const bh_modbus_mode_t mode = (transport_kind == BH_ENERGY_TRANSPORT_RTU)
                                      ? BH_MODBUS_MODE_RTU
                                      : BH_MODBUS_MODE_TCP;
    const bh_modbus_status_t st = bh_modbus_client_init_ex(&monitor->client,
                                                           mode,
                                                           transport,
                                                           config->timeout_ns,
                                                           (transport_kind == BH_ENERGY_TRANSPORT_RTU)
                                                               ? rtu_config
                                                               : NULL);
    if (st != BH_MODBUS_OK) {
        return st;
    }

    monitor->config = *config;
    monitor->transport = transport_kind;
    if (monitor->config.unit_id == 0u) {
        monitor->config.unit_id = BH_ENERGY_METER_UNIT_ID_DEFAULT;
    }
    if (monitor->config.failure_threshold == 0u) monitor->config.failure_threshold = 2u;
    if (monitor->config.offline_threshold == 0u) monitor->config.offline_threshold = 5u;
    if (monitor->config.recovery_threshold == 0u) monitor->config.recovery_threshold = 2u;
    if (monitor->config.recovery_interval_ns == 0u) {
        monitor->config.recovery_interval_ns =
            (monitor->config.poll_interval_ns > UINT64_MAX / 2u)
                ? UINT64_MAX
                : monitor->config.poll_interval_ns * 2u;
    }
    if (monitor->config.stale_timeout_ns == 0u) {
        /* Saturating 3 x poll interval: never wrap to a tiny stale window. */
        monitor->config.stale_timeout_ns =
            (config->poll_interval_ns > UINT64_MAX / 3u)
                ? UINT64_MAX
                : config->poll_interval_ns * 3u;
    }
    monitor->clock_errors = 0u;
    monitor->successful_polls = 0u;
    monitor->failed_polls = 0u;
    monitor->connection_errors = 0u;
    monitor->validation_failures = 0u;
    monitor->crc_failures = 0u;
    monitor->timeout_events = 0u;
    monitor->poll_attempts = 0u;
    monitor->invalid_measurements = 0u;
    monitor->recovery_events = 0u;
    monitor->missed_poll_intervals = 0u;
    monitor->last_success_ns = 0u;
    monitor->sequence = 0u;
    monitor->has_sample = false;
    monitor->last_sample = (bh_energy_sample_t){0};
    monitor->last_error = BH_MODBUS_OK;
    bh_device_health_config_t dhcfg = {
        .failure_threshold = monitor->config.failure_threshold,
        .offline_threshold = monitor->config.offline_threshold,
        .recovery_threshold = monitor->config.recovery_threshold,
        .recovery_interval_ns = monitor->config.recovery_interval_ns,
    };
    bh_device_health_init(&monitor->health, &dhcfg, transport->now_ns(transport->ctx));
    return BH_MODBUS_OK;
}

bh_modbus_status_t bh_energy_monitor_init(bh_energy_monitor_t *monitor,
                                          const bh_energy_monitor_config_t *config,
                                          const bh_modbus_transport_t *transport) {
    return bh_energy_monitor_init_ex(monitor, config, BH_ENERGY_TRANSPORT_TCP, NULL, transport);
}

bool bh_energy_monitor_is_stale(const bh_energy_monitor_t *monitor, uint64_t now_ns) {
    if (!monitor || !monitor->has_sample) {
        return true;
    }
    return energy_elapsed(now_ns, monitor->last_success_ns) >= monitor->config.stale_timeout_ns;
}

bool bh_energy_monitor_last_sample(const bh_energy_monitor_t *monitor,
                                   uint64_t now_ns,
                                   bh_energy_sample_t *out) {
    if (!monitor || !out || !monitor->has_sample) {
        return false;
    }
    *out = monitor->last_sample;
    const bool stale = bh_energy_monitor_is_stale(monitor, now_ns);
    out->stale = stale;
    if (stale) {
        out->valid = false;
        out->quality &= ~BH_ENERGY_QUALITY_VALID;
        out->quality |= BH_ENERGY_QUALITY_STALE;
    }
    return true;
}

bh_modbus_status_t bh_energy_monitor_poll(bh_energy_monitor_t *monitor,
                                          bh_energy_sample_t *out) {
    if (!monitor || !out) {
        return BH_MODBUS_ERR_INVALID_ARG;
    }

    uint16_t regs[BH_MODBUS_METER_INPUT_COUNT] = {0};
    const uint64_t now_ns = monitor->client.transport.now_ns(monitor->client.transport.ctx);
    if (monitor->has_sample && now_ns < monitor->last_success_ns) {
        energy_saturating_increment(&monitor->clock_errors);
    }
    energy_saturating_increment(&monitor->poll_attempts);
    bh_device_health_record_poll(&monitor->health);
    const bh_modbus_status_t st = bh_modbus_client_read_regs(&monitor->client,
                                                             monitor->config.unit_id,
                                                             BH_MODBUS_FC_READ_INPUT_REGS,
                                                             0u,
                                                             BH_MODBUS_METER_INPUT_COUNT,
                                                             regs);
    if (st != BH_MODBUS_OK) {
        energy_mark_failure(monitor, st, now_ns, out);
        if (st == BH_MODBUS_ERR_BAD_CRC) energy_saturating_increment(&monitor->crc_failures);
        if (st == BH_MODBUS_ERR_TIMEOUT) energy_saturating_increment(&monitor->timeout_events);
        bh_device_health_reason_t hr = BH_DEVICE_HEALTH_REASON_TRANSPORT;
        if (st == BH_MODBUS_ERR_BAD_CRC) hr = BH_DEVICE_HEALTH_REASON_CRC;
        else if (st == BH_MODBUS_ERR_TIMEOUT) hr = BH_DEVICE_HEALTH_REASON_TIMEOUT;
        else if (st == BH_MODBUS_ERR_BAD_UNIT_ID) hr = BH_DEVICE_HEALTH_REASON_BAD_UNIT;
        else if (st == BH_MODBUS_ERR_BAD_LENGTH) hr = BH_DEVICE_HEALTH_REASON_BAD_LENGTH;
        else if (st == BH_MODBUS_ERR_BAD_FRAME) hr = BH_DEVICE_HEALTH_REASON_BAD_FRAME;
        bh_device_health_record_failure(&monitor->health, now_ns, hr, false,
                                       st == BH_MODBUS_ERR_BAD_CRC,
                                       st == BH_MODBUS_ERR_TIMEOUT);
        monitor->recovery_events = monitor->health.recovery_events;
        return st;
    }

    bh_energy_sample_t sample = {0};
    sample.timestamp_ns = now_ns;
    sample.voltage_dv = regs[BH_MODBUS_METER_REG_VOLTAGE_DV];
    sample.current_ma = regs[BH_MODBUS_METER_REG_CURRENT_MA];
    sample.active_power_w = regs[BH_MODBUS_METER_REG_ACTIVE_W];
    sample.power_factor_centi = regs[BH_MODBUS_METER_REG_PF_CENTI];
    sample.frequency_chz = regs[BH_MODBUS_METER_REG_FREQ_CHZ];
    sample.temperature_dc = bh_modbus_decode_temp_dc(regs[BH_MODBUS_METER_REG_TEMP_DC]);
    sample.status = regs[BH_MODBUS_METER_REG_STATUS];
    sample.apparent_power_va = regs[BH_MODBUS_METER_REG_APPARENT_VA];
    sample.calc_flags = regs[BH_MODBUS_METER_REG_CALC_FLAGS];

    uint32_t quality = BH_ENERGY_QUALITY_VALID;
    bool valid = true;
    if (sample.voltage_dv > BH_ENERGY_MAX_VOLTAGE_DV) {
        quality |= BH_ENERGY_QUALITY_VOLTAGE_OUT_OF_RANGE;
        valid = false;
    }
    if (sample.current_ma > BH_ENERGY_MAX_CURRENT_MA) {
        quality |= BH_ENERGY_QUALITY_CURRENT_OUT_OF_RANGE;
        valid = false;
    }
    if (sample.frequency_chz < BH_ENERGY_MIN_FREQ_CHZ ||
        sample.frequency_chz > BH_ENERGY_MAX_FREQ_CHZ) {
        quality |= BH_ENERGY_QUALITY_FREQ_OUT_OF_RANGE;
        valid = false;
    }
    if ((int32_t)sample.temperature_dc < BH_ENERGY_MIN_TEMP_DC ||
        (int32_t)sample.temperature_dc > BH_ENERGY_MAX_TEMP_DC) {
        quality |= BH_ENERGY_QUALITY_TEMP_OUT_OF_RANGE;
        valid = false;
    }
    if (sample.power_factor_centi > BH_ENERGY_MAX_PF_CENTI) {
        quality |= BH_ENERGY_QUALITY_PF_OUT_OF_RANGE;
        valid = false;
    }
    if ((sample.calc_flags & (BH_MODBUS_METER_CALC_P_SATURATED |
                              BH_MODBUS_METER_CALC_S_SATURATED)) != 0u) {
        quality |= BH_ENERGY_QUALITY_SATURATED;
        valid = false;
    }
    if ((sample.calc_flags & BH_MODBUS_METER_CALC_PF_CLAMPED) != 0u) {
        quality |= BH_ENERGY_QUALITY_PF_OUT_OF_RANGE;
        valid = false;
    }
    if ((sample.status & BH_MODBUS_METER_STATUS_MAINS_OK) == 0u) {
        quality |= BH_ENERGY_QUALITY_MAINS_LOST;
    }
    if ((sample.status & (BH_MODBUS_METER_STATUS_OVERTEMP |
                          BH_MODBUS_METER_STATUS_ALARM)) != 0u) {
        quality |= BH_ENERGY_QUALITY_STATUS_ALARM;
    }

    sample.quality = quality;
    sample.valid = valid;
    sample.stale = false;

    if (!valid) {
        energy_saturating_increment(&monitor->failed_polls);
        energy_saturating_increment(&monitor->validation_failures);
        energy_saturating_increment(&monitor->invalid_measurements);
        monitor->last_error = BH_MODBUS_OK;
        bh_device_health_record_failure(&monitor->health, now_ns,
                                       BH_DEVICE_HEALTH_REASON_INVALID_MEASUREMENT,
                                       true, false, false);
        monitor->recovery_events = monitor->health.recovery_events;
        quality &= ~BH_ENERGY_QUALITY_VALID;
        sample.quality = quality;
        sample.valid = false;
        sample.stale = false;
        *out = sample;
        return BH_MODBUS_OK;
    }

    energy_saturating_increment(&monitor->successful_polls);
    energy_saturating_increment(&monitor->sequence);
    monitor->last_success_ns = now_ns;
    monitor->has_sample = true;
    monitor->last_error = BH_MODBUS_OK;
    bh_device_health_record_success(&monitor->health, now_ns);
    monitor->recovery_events = monitor->health.recovery_events;
    sample.sequence = monitor->sequence;
    monitor->last_sample = sample;
    *out = sample;
    return BH_MODBUS_OK;
}

bh_energy_health_state_t bh_energy_monitor_health_state(const bh_energy_monitor_t *monitor) {
    if (!monitor) return BH_ENERGY_HEALTH_INITIALIZING;
    return (bh_energy_health_state_t)monitor->health.state;
}

bool bh_energy_monitor_should_poll(const bh_energy_monitor_t *monitor, uint64_t now_ns) {
    if (!monitor) return true;
    return bh_device_health_should_poll(&monitor->health, now_ns);
}

uint64_t bh_energy_monitor_account_missed(bh_energy_monitor_t *monitor,
                                          uint64_t last_scheduled_ns,
                                          uint64_t now_ns) {
    if (!monitor) return 0u;
    uint64_t missed = bh_device_health_account_missed(&monitor->health,
                                                      last_scheduled_ns,
                                                      now_ns,
                                                      monitor->config.poll_interval_ns);
    monitor->missed_poll_intervals = monitor->health.missed_poll_intervals;
    return missed;
}

void bh_energy_monitor_note_missed_poll(bh_energy_monitor_t *monitor, uint64_t count) {
    if (!monitor) return;
    monitor->missed_poll_intervals = energy_saturating_add(monitor->missed_poll_intervals, count);
    monitor->health.missed_poll_intervals =
        energy_saturating_add(monitor->health.missed_poll_intervals, count);
}
