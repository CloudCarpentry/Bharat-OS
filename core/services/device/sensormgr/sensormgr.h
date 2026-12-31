#ifndef BHARAT_SERVICES_SENSORMGR_H
#define BHARAT_SERVICES_SENSORMGR_H

#include <stdint.h>

#include <bharat/uapi/device/sensor.h>
#include <bharat/uapi/syscall/bh_syscall_status.h>
#include "../../../drivers/sensor/virtual/virtual_sensors.h"

#define BH_SENSORMGR_MAX_STREAMS 8u
#define BH_SENSORMGR_MIN_RATE_HZ 1u
#define BH_SENSORMGR_MAX_RATE_HZ 1000u
#define BH_SENSORMGR_NS_PER_SEC 1000000000ull
#define BH_SENSORMGR_MAX_MISSED_INTERVALS 1000000u
#define BH_SENSORMGR_MAX_BUFFERED_SAMPLES 1u

typedef uint64_t (*bh_sensormgr_clock_fn)(void *ctx);

typedef struct bh_sensormgr_diagnostics {
    uint32_t samples_produced;
    uint32_t samples_delivered;
    uint32_t missed_intervals;
    uint32_t stale_samples;
    uint32_t invalid_observations;
    uint32_t buffer_overflows;
    uint32_t early_reads;
    uint32_t duplicate_timestamps;
    uint32_t clock_regressions;
    uint32_t sensor_restarts;
} bh_sensormgr_diagnostics_t;

typedef struct bh_sensormgr_stream_slot {
    bh_sensor_type_t type;
    uint32_t rate_hz;
    uint64_t period_ns;
    uint64_t next_deadline_ns;
    uint8_t has_deadline;
    uint8_t active;
    uint16_t generation;

    /* Bounded one-slot latest observation for this stream. */
    bh_sensor_sample_t sample;
    uint8_t has_sample;
    uint8_t sample_delivered;
    uint64_t last_delivered_timestamp_ns;
    uint64_t last_acquired_timestamp_ns;

    /* Per-stream diagnostics. */
    bh_sensormgr_diagnostics_t diagnostics;
} bh_sensormgr_stream_slot_t;

/* A service instance owns this table; callers must serialize access to it. */
typedef struct bh_sensormgr {
    bh_virtual_sensor_bank_t *devices;

    bh_sensormgr_stream_slot_t streams[BH_SENSORMGR_MAX_STREAMS];

    /* Optional caller-supplied monotonic clock. When enabled, acquisition is
     * driven by bh_sensormgr_acquire() instead of by application reads. */
    bh_sensormgr_clock_fn clock_fn;
    void *clock_ctx;
    const uint64_t *clock_ptr;
    uint8_t clock_enabled;

    uint64_t last_now_ns;
    uint8_t has_last_now;

    /* Latest acquired observation per sensor type, shared by subscribers. */
    bh_sensor_sample_t latest_by_type[BH_SENSOR_SPEED + 1u];
    uint8_t latest_valid_by_type[BH_SENSOR_SPEED + 1u];
    uint64_t latest_timestamp_by_type[BH_SENSOR_SPEED + 1u];

    bh_sensormgr_diagnostics_t diagnostics;
} bh_sensormgr_t;

void bh_sensormgr_init(bh_sensormgr_t *manager, bh_virtual_sensor_bank_t *devices);

void bh_sensormgr_init_with_clock(bh_sensormgr_t *manager,
                                 bh_virtual_sensor_bank_t *devices,
                                 bh_sensormgr_clock_fn clock_fn,
                                 void *clock_ctx);

void bh_sensormgr_init_with_clock_ptr(bh_sensormgr_t *manager,
                                     bh_virtual_sensor_bank_t *devices,
                                     const uint64_t *clock_ptr);

void bh_sensormgr_set_clock(bh_sensormgr_t *manager,
                           bh_sensormgr_clock_fn clock_fn,
                           void *clock_ctx);

void bh_sensormgr_set_clock_ptr(bh_sensormgr_t *manager, const uint64_t *clock_ptr);

bh_status_t bh_sensormgr_open(bh_sensormgr_t *manager,
                           bh_sensor_type_t type,
                           bh_sensor_handle_t *sensor);

bh_status_t bh_sensormgr_subscribe(bh_sensormgr_t *manager,
                                bh_sensor_handle_t sensor,
                                uint32_t rate_hz,
                                bh_sensor_stream_t *stream);

bh_status_t bh_sensormgr_acquire(bh_sensormgr_t *manager, uint64_t now_ns);

bh_status_t bh_sensormgr_acquire_now(bh_sensormgr_t *manager);

bh_status_t bh_sensormgr_read(bh_sensormgr_t *manager,
                           bh_sensor_stream_t stream,
                           bh_sensor_sample_t *sample);

bh_status_t bh_sensormgr_read_at(bh_sensormgr_t *manager,
                                bh_sensor_stream_t stream,
                                uint64_t now_ns,
                                bh_sensor_sample_t *sample);

bh_status_t bh_sensormgr_unsubscribe(bh_sensormgr_t *manager, bh_sensor_stream_t stream);

bh_status_t bh_sensormgr_get_diagnostics(bh_sensormgr_t *manager,
                                        bh_sensor_stream_t stream,
                                        bh_sensormgr_diagnostics_t *out);

bh_status_t bh_sensormgr_get_manager_diagnostics(bh_sensormgr_t *manager,
                                                bh_sensormgr_diagnostics_t *out);

bh_status_t bh_sensormgr_tick(bh_sensormgr_t *manager);
bh_status_t bh_sensormgr_poll(bh_sensormgr_t *manager, uint64_t now_ns);
bh_status_t bh_sensormgr_update(bh_sensormgr_t *manager, uint64_t now_ns);
bh_status_t bh_sensormgr_step(bh_sensormgr_t *manager, uint64_t now_ns);
bh_status_t bh_sensormgr_advance(bh_sensormgr_t *manager, uint64_t now_ns);
bh_status_t bh_sensormgr_process(bh_sensormgr_t *manager, uint64_t now_ns);
bh_status_t bh_sensormgr_pump(bh_sensormgr_t *manager, uint64_t now_ns);

bh_status_t bh_sensormgr_read_now(bh_sensormgr_t *manager,
                                 bh_sensor_stream_t stream,
                                 uint64_t now_ns,
                                 bh_sensor_sample_t *sample);
bh_status_t bh_sensormgr_read_timed(bh_sensormgr_t *manager,
                                   bh_sensor_stream_t stream,
                                   uint64_t now_ns,
                                   bh_sensor_sample_t *sample);
bh_status_t bh_sensormgr_read_with_time(bh_sensormgr_t *manager,
                                       bh_sensor_stream_t stream,
                                       uint64_t now_ns,
                                       bh_sensor_sample_t *sample);

#endif
