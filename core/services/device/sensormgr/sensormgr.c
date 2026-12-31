#include "sensormgr.h"

#include <string.h>

#define BH_STREAM_INDEX_MASK 0xffffu
#define BH_STREAM_GENERATION_SHIFT 16u

static bh_sensor_stream_t make_stream(uint32_t index, uint16_t generation)
{
    return ((uint32_t)generation << BH_STREAM_GENERATION_SHIFT) | (index + 1u);
}

static bh_sensormgr_stream_slot_t *lookup_stream(bh_sensormgr_t *manager,
                                                  bh_sensor_stream_t stream)
{
    uint32_t encoded_index = stream & BH_STREAM_INDEX_MASK;
    uint16_t generation = (uint16_t)(stream >> BH_STREAM_GENERATION_SHIFT);
    bh_sensormgr_stream_slot_t *slot;

    if (manager == 0 || encoded_index == 0u || encoded_index > BH_SENSORMGR_MAX_STREAMS) {
        return 0;
    }
    slot = &manager->streams[encoded_index - 1u];
    if (slot->active == 0u || slot->generation != generation) {
        return 0;
    }
    return slot;
}

static uint64_t clock_now(const bh_sensormgr_t *manager)
{
    if (manager == 0) {
        return 0u;
    }
    if (manager->clock_fn != 0) {
        return manager->clock_fn(manager->clock_ctx);
    }
    if (manager->clock_ptr != 0) {
        return *manager->clock_ptr;
    }
    return manager->last_now_ns;
}

static uint64_t safe_add_u64(uint64_t a, uint64_t b, uint8_t *overflow)
{
    if (overflow != 0) {
        *overflow = 0u;
    }
    if (a > (UINT64_MAX - b)) {
        if (overflow != 0) {
            *overflow = 1u;
        }
        return UINT64_MAX;
    }
    return a + b;
}

static void reset_stream_state(bh_sensormgr_stream_slot_t *slot)
{
    uint16_t generation;
    if (slot == 0) {
        return;
    }
    generation = slot->generation;
    memset(slot, 0, sizeof(*slot));
    slot->generation = generation;
}

static void init_common(bh_sensormgr_t *manager, bh_virtual_sensor_bank_t *devices)
{
    uint32_t index;
    if (manager == 0) {
        return;
    }
    memset(manager, 0, sizeof(*manager));
    manager->devices = devices;
    for (index = 0u; index < BH_SENSORMGR_MAX_STREAMS; index++) {
        manager->streams[index].generation = 1u;
    }
}

void bh_sensormgr_init(bh_sensormgr_t *manager, bh_virtual_sensor_bank_t *devices)
{
    init_common(manager, devices);
}

void bh_sensormgr_init_with_clock(bh_sensormgr_t *manager,
                                 bh_virtual_sensor_bank_t *devices,
                                 bh_sensormgr_clock_fn clock_fn,
                                 void *clock_ctx)
{
    bh_sensormgr_init(manager, devices);
    if (manager != 0) {
        bh_sensormgr_set_clock(manager, clock_fn, clock_ctx);
        manager->clock_enabled = 1u;
    }
}

void bh_sensormgr_init_with_clock_ptr(bh_sensormgr_t *manager,
                                     bh_virtual_sensor_bank_t *devices,
                                     const uint64_t *clock_ptr)
{
    bh_sensormgr_init(manager, devices);
    if (manager != 0) {
        bh_sensormgr_set_clock_ptr(manager, clock_ptr);
        manager->clock_enabled = 1u;
    }
}

void bh_sensormgr_set_clock(bh_sensormgr_t *manager,
                           bh_sensormgr_clock_fn clock_fn,
                           void *clock_ctx)
{
    if (manager == 0) {
        return;
    }
    manager->clock_fn = clock_fn;
    manager->clock_ctx = clock_ctx;
    manager->clock_ptr = 0;
    manager->clock_enabled = 1u;
}

void bh_sensormgr_set_clock_ptr(bh_sensormgr_t *manager, const uint64_t *clock_ptr)
{
    if (manager == 0) {
        return;
    }
    manager->clock_fn = 0;
    manager->clock_ctx = 0;
    manager->clock_ptr = clock_ptr;
    manager->clock_enabled = 1u;
}

bh_status_t bh_sensormgr_open(bh_sensormgr_t *manager,
                           bh_sensor_type_t type,
                           bh_sensor_handle_t *sensor)
{
    if (manager == 0 || manager->devices == 0 || sensor == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (type < BH_SENSOR_IMU || type > BH_SENSOR_SPEED) {
        return BH_ERR_NOT_FOUND;
    }
    *sensor = (bh_sensor_handle_t)type;
    return BH_OK;
}

bh_status_t bh_sensormgr_subscribe(bh_sensormgr_t *manager,
                                bh_sensor_handle_t sensor,
                                uint32_t rate_hz,
                                bh_sensor_stream_t *stream)
{
    uint32_t index;
    if (manager == 0 || stream == 0 || sensor < BH_SENSOR_IMU || sensor > BH_SENSOR_SPEED ||
        rate_hz < BH_SENSORMGR_MIN_RATE_HZ || rate_hz > BH_SENSORMGR_MAX_RATE_HZ) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    for (index = 0u; index < BH_SENSORMGR_MAX_STREAMS; index++) {
        if (manager->streams[index].active == 0u) {
            reset_stream_state(&manager->streams[index]);
            manager->streams[index].active = 1u;
            manager->streams[index].type = (bh_sensor_type_t)sensor;
            manager->streams[index].rate_hz = rate_hz;
            manager->streams[index].period_ns = BH_SENSORMGR_NS_PER_SEC / rate_hz;
            if (manager->streams[index].period_ns == 0u) {
                manager->streams[index].period_ns = 1u;
            }
            manager->streams[index].has_deadline = 0u;
            *stream = make_stream(index, manager->streams[index].generation);
            return BH_OK;
        }
    }
    return BH_ERR_BUFFER_FULL;
}

bh_status_t bh_sensormgr_acquire(bh_sensormgr_t *manager, uint64_t now_ns)
{
    uint8_t type_due[BH_SENSOR_SPEED + 1u];
    uint32_t stream_index;
    uint32_t type;
    uint8_t overflow;

    if (manager == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }

    memset(type_due, 0, sizeof(type_due));

    if (manager->has_last_now && now_ns < manager->last_now_ns) {
        manager->diagnostics.clock_regressions++;
        for (stream_index = 0u; stream_index < BH_SENSORMGR_MAX_STREAMS; stream_index++) {
            if (manager->streams[stream_index].active != 0u) {
                manager->streams[stream_index].next_deadline_ns = now_ns +
                    manager->streams[stream_index].period_ns;
                manager->streams[stream_index].has_deadline = 1u;
            }
        }
        manager->last_now_ns = now_ns;
        return BH_OK;
    }
    manager->last_now_ns = now_ns;
    manager->has_last_now = 1u;

    /* Determine due streams and group their sensor types. */
    for (stream_index = 0u; stream_index < BH_SENSORMGR_MAX_STREAMS; stream_index++) {
        bh_sensormgr_stream_slot_t *slot = &manager->streams[stream_index];
        if (slot->active == 0u) {
            continue;
        }
        if (slot->period_ns == 0u) {
            slot->period_ns = 1u;
        }
        if (slot->has_deadline == 0u) {
            slot->next_deadline_ns = now_ns;
            slot->has_deadline = 1u;
        }
        if (now_ns >= slot->next_deadline_ns) {
            if (slot->type >= BH_SENSOR_IMU && slot->type <= BH_SENSOR_SPEED) {
                type_due[slot->type] = 1u;
            }
        }
    }

    /* Acquire one observation per due sensor type. */
    for (type = BH_SENSOR_IMU; type <= BH_SENSOR_SPEED; type++) {
        bh_sensor_sample_t sample;
        uint8_t was_restart = 0u;

        if (type_due[type] == 0u) {
            continue;
        }
        if (manager->devices == 0) {
            manager->diagnostics.invalid_observations++;
            manager->latest_valid_by_type[type] = 0u;
            continue;
        }

        if (manager->latest_valid_by_type[type] != 0u &&
            manager->latest_timestamp_by_type[type] != 0u) {
            /* Restart detection is resolved after decoding the new sample. */
        }

        if (bh_virtual_sensor_read(manager->devices, (bh_sensor_type_t)type, &sample) != BH_OK) {
            manager->diagnostics.invalid_observations++;
            manager->latest_valid_by_type[type] = 0u;
            continue;
        }

        if (manager->latest_valid_by_type[type] != 0u &&
            sample.timestamp_ns < manager->latest_timestamp_by_type[type]) {
            was_restart = 1u;
            manager->diagnostics.sensor_restarts++;
        }

        manager->latest_by_type[type] = sample;
        manager->latest_valid_by_type[type] = 1u;
        manager->latest_timestamp_by_type[type] = sample.timestamp_ns;
        manager->diagnostics.samples_produced++;
        if (!(sample.flags & BH_SENSOR_SAMPLE_VALID)) {
            manager->diagnostics.invalid_observations++;
        }
        (void)was_restart;
    }

    /* Deliver acquired observations to due streams. */
    for (stream_index = 0u; stream_index < BH_SENSORMGR_MAX_STREAMS; stream_index++) {
        bh_sensormgr_stream_slot_t *slot = &manager->streams[stream_index];
        uint64_t missed;
        uint64_t periods;
        uint64_t advance;
        uint8_t advance_overflow = 0u;

        if (slot->active == 0u || slot->has_deadline == 0u) {
            continue;
        }
        if (now_ns < slot->next_deadline_ns) {
            continue;
        }

        missed = (now_ns - slot->next_deadline_ns) / slot->period_ns;
        if (missed > BH_SENSORMGR_MAX_MISSED_INTERVALS) {
            missed = BH_SENSORMGR_MAX_MISSED_INTERVALS;
        }
        periods = missed + 1u;
        if (periods > (BH_SENSORMGR_MAX_MISSED_INTERVALS + 1u)) {
            periods = BH_SENSORMGR_MAX_MISSED_INTERVALS + 1u;
        }

        if (missed > 0u) {
            slot->diagnostics.missed_intervals += (uint32_t)missed;
            manager->diagnostics.missed_intervals += (uint32_t)missed;
            slot->diagnostics.stale_samples++;
            manager->diagnostics.stale_samples++;
        }

        if (slot->has_sample != 0u && slot->sample_delivered == 0u) {
            slot->diagnostics.buffer_overflows++;
            manager->diagnostics.buffer_overflows++;
        }

        if (slot->type >= BH_SENSOR_IMU && slot->type <= BH_SENSOR_SPEED &&
            manager->latest_valid_by_type[slot->type] != 0u) {
            bh_sensor_sample_t acquired = manager->latest_by_type[slot->type];

            if (slot->has_sample != 0u &&
                slot->last_acquired_timestamp_ns == acquired.timestamp_ns) {
                slot->diagnostics.duplicate_timestamps++;
                manager->diagnostics.duplicate_timestamps++;
            }

            if (missed > 0u) {
                acquired.flags |= BH_SENSOR_SAMPLE_STALE;
            }
            if (!(acquired.flags & BH_SENSOR_SAMPLE_VALID)) {
                slot->diagnostics.invalid_observations++;
            }

            slot->sample = acquired;
            slot->has_sample = 1u;
            slot->sample_delivered = 0u;
            slot->last_acquired_timestamp_ns = acquired.timestamp_ns;
            slot->diagnostics.samples_produced++;
        } else {
            slot->diagnostics.invalid_observations++;
        }

        advance = slot->period_ns;
        overflow = 0u;
        {
            uint64_t i;
            uint64_t acc = 0u;
            for (i = 0u; i < periods; i++) {
                uint8_t local_overflow = 0u;
                acc = safe_add_u64(acc, slot->period_ns, &local_overflow);
                if (local_overflow != 0u) {
                    overflow = 1u;
                    break;
                }
            }
            if (overflow == 0u) {
                advance = acc;
            }
        }
        if (overflow != 0u) {
            slot->next_deadline_ns = now_ns + slot->period_ns;
        } else {
            uint8_t add_overflow = 0u;
            slot->next_deadline_ns = safe_add_u64(slot->next_deadline_ns, advance, &add_overflow);
            if (add_overflow != 0u || slot->next_deadline_ns < now_ns) {
                slot->next_deadline_ns = now_ns + slot->period_ns;
            }
        }
    }

    return BH_OK;
}

bh_status_t bh_sensormgr_acquire_now(bh_sensormgr_t *manager)
{
    uint64_t now_ns;
    if (manager == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (manager->clock_fn != 0 || manager->clock_ptr != 0) {
        now_ns = clock_now(manager);
    } else {
        now_ns = manager->last_now_ns;
    }
    return bh_sensormgr_acquire(manager, now_ns);
}

bh_status_t bh_sensormgr_read(bh_sensormgr_t *manager,
                           bh_sensor_stream_t stream,
                           bh_sensor_sample_t *sample)
{
    bh_sensormgr_stream_slot_t *slot = lookup_stream(manager, stream);
    if (sample == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (slot == 0) {
        return BH_ERR_STALE_CAPABILITY;
    }

    if (manager != 0 && manager->clock_enabled != 0u) {
        if (slot->has_sample == 0u) {
            slot->diagnostics.early_reads++;
            if (manager != 0) {
                manager->diagnostics.early_reads++;
            }
            return BH_ERR_TRY_AGAIN;
        }
        *sample = slot->sample;
        slot->sample_delivered = 1u;
        slot->last_delivered_timestamp_ns = slot->sample.timestamp_ns;
        slot->diagnostics.samples_delivered++;
        if (manager != 0) {
            manager->diagnostics.samples_delivered++;
        }
        return BH_OK;
    }

    /* Synthetic compatibility mode: acquire directly from the virtual bank. */
    if (manager == 0 || manager->devices == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    {
        bh_status_t status = bh_virtual_sensor_read(manager->devices, slot->type, sample);
        if (status == BH_OK) {
            slot->sample = *sample;
            slot->has_sample = 1u;
            slot->sample_delivered = 1u;
            slot->last_acquired_timestamp_ns = sample->timestamp_ns;
            slot->last_delivered_timestamp_ns = sample->timestamp_ns;
            slot->diagnostics.samples_produced++;
            slot->diagnostics.samples_delivered++;
            if (manager != 0) {
                manager->diagnostics.samples_produced++;
                manager->diagnostics.samples_delivered++;
            }
        } else {
            slot->diagnostics.invalid_observations++;
            if (manager != 0) {
                manager->diagnostics.invalid_observations++;
            }
        }
        return status;
    }
}

bh_status_t bh_sensormgr_read_at(bh_sensormgr_t *manager,
                                bh_sensor_stream_t stream,
                                uint64_t now_ns,
                                bh_sensor_sample_t *sample)
{
    bh_status_t status;
    if (manager != 0 && manager->clock_enabled != 0u) {
        status = bh_sensormgr_acquire(manager, now_ns);
        if (status != BH_OK) {
            return status;
        }
    }
    return bh_sensormgr_read(manager, stream, sample);
}

bh_status_t bh_sensormgr_unsubscribe(bh_sensormgr_t *manager, bh_sensor_stream_t stream)
{
    bh_sensormgr_stream_slot_t *slot = lookup_stream(manager, stream);
    if (slot == 0) {
        return BH_ERR_STALE_CAPABILITY;
    }
    reset_stream_state(slot);
    slot->active = 0u;
    slot->generation++;
    if (slot->generation == 0u) {
        slot->generation = 1u;
    }
    return BH_OK;
}

bh_status_t bh_sensormgr_get_diagnostics(bh_sensormgr_t *manager,
                                        bh_sensor_stream_t stream,
                                        bh_sensormgr_diagnostics_t *out)
{
    bh_sensormgr_stream_slot_t *slot = lookup_stream(manager, stream);
    if (out == 0 || slot == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    *out = slot->diagnostics;
    return BH_OK;
}

bh_status_t bh_sensormgr_get_manager_diagnostics(bh_sensormgr_t *manager,
                                                bh_sensormgr_diagnostics_t *out)
{
    if (manager == 0 || out == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    *out = manager->diagnostics;
    return BH_OK;
}

/* Compatibility aliases for clock-driven acquisition. */
bh_status_t bh_sensormgr_tick(bh_sensormgr_t *manager)
{
    return bh_sensormgr_acquire_now(manager);
}

bh_status_t bh_sensormgr_poll(bh_sensormgr_t *manager, uint64_t now_ns)
{
    return bh_sensormgr_acquire(manager, now_ns);
}

bh_status_t bh_sensormgr_update(bh_sensormgr_t *manager, uint64_t now_ns)
{
    return bh_sensormgr_acquire(manager, now_ns);
}

bh_status_t bh_sensormgr_step(bh_sensormgr_t *manager, uint64_t now_ns)
{
    return bh_sensormgr_acquire(manager, now_ns);
}

bh_status_t bh_sensormgr_advance(bh_sensormgr_t *manager, uint64_t now_ns)
{
    return bh_sensormgr_acquire(manager, now_ns);
}

bh_status_t bh_sensormgr_process(bh_sensormgr_t *manager, uint64_t now_ns)
{
    return bh_sensormgr_acquire(manager, now_ns);
}

bh_status_t bh_sensormgr_pump(bh_sensormgr_t *manager, uint64_t now_ns)
{
    return bh_sensormgr_acquire(manager, now_ns);
}

bh_status_t bh_sensormgr_read_now(bh_sensormgr_t *manager,
                                 bh_sensor_stream_t stream,
                                 uint64_t now_ns,
                                 bh_sensor_sample_t *sample)
{
    return bh_sensormgr_read_at(manager, stream, now_ns, sample);
}

bh_status_t bh_sensormgr_read_timed(bh_sensormgr_t *manager,
                                   bh_sensor_stream_t stream,
                                   uint64_t now_ns,
                                   bh_sensor_sample_t *sample)
{
    return bh_sensormgr_read_at(manager, stream, now_ns, sample);
}

bh_status_t bh_sensormgr_read_with_time(bh_sensormgr_t *manager,
                                       bh_sensor_stream_t stream,
                                       uint64_t now_ns,
                                       bh_sensor_sample_t *sample)
{
    return bh_sensormgr_read_at(manager, stream, now_ns, sample);
}
