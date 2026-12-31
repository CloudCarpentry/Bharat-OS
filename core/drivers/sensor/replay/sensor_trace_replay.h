#ifndef BHARAT_DRIVERS_SENSOR_TRACE_REPLAY_H
#define BHARAT_DRIVERS_SENSOR_TRACE_REPLAY_H

#include <stddef.h>
#include <stdint.h>

#include <bharat/uapi/device/sensor.h>
#include <bharat/uapi/syscall/bh_syscall_status.h>

#define BH_SENSOR_TRACE_MAGIC "BHSENS01"
#define BH_SENSOR_TRACE_MAGIC_SIZE 8u
#define BH_SENSOR_TRACE_VERSION 1u
#define BH_SENSOR_TRACE_HEADER_SIZE 24u
#define BH_SENSOR_TRACE_RECORD_SIZE 40u
#define BH_SENSOR_TRACE_MAX_TRACKED 16u
#define BH_SENSOR_TRACE_MAX_PENDING 16u

#define BH_SENSOR_TRACE_FLAG_NONE 0u
#define BH_SENSOR_TRACE_FLAG_END_OF_TRACE (1u << 0)
#define BH_SENSOR_TRACE_FLAG_RESTART (1u << 1)
#define BH_SENSOR_TRACE_FLAG_MISSING (1u << 2)

typedef struct bh_sensor_trace_info {
    uint32_t version;
    uint32_t record_count;
    uint32_t record_size;
    uint32_t flags;
} bh_sensor_trace_info_t;

typedef uint64_t (*bh_sensor_trace_clock_fn)(void *ctx);

typedef struct bh_sensor_trace_replay {
    const unsigned char *data;
    size_t data_size;

    void *clock_ctx;
    bh_sensor_trace_clock_fn clock_fn;
    const uint64_t *clock_ptr;
    uint64_t internal_clock_ns;

    uint32_t version;
    uint32_t record_count;
    uint32_t record_size;
    uint32_t flags;
    uint32_t next_record;
    uint8_t end_of_trace;
    uint8_t has_sample;
    bh_sensor_sample_t sample;

    uint8_t last_duplicate;
    uint8_t last_out_of_order;
    uint8_t last_restart;
    uint8_t last_missing;

    bh_sensor_sample_t pending[BH_SENSOR_TRACE_MAX_PENDING];
    uint8_t pending_count;

    uint32_t tracked_count;
    uint32_t tracked_ids[BH_SENSOR_TRACE_MAX_TRACKED];
    uint64_t tracked_ts[BH_SENSOR_TRACE_MAX_TRACKED];
    uint8_t tracked_valid[BH_SENSOR_TRACE_MAX_TRACKED];
} bh_sensor_trace_replay_t;

void bh_sensor_trace_replay_init(bh_sensor_trace_replay_t *replay,
                                const void *data, size_t size);

void bh_sensor_trace_replay_init_with_clock(bh_sensor_trace_replay_t *replay,
                                          const void *data, size_t size,
                                          bh_sensor_trace_clock_fn clock_fn,
                                          void *clock_ctx);

void bh_sensor_trace_replay_init_with_clock_ptr(bh_sensor_trace_replay_t *replay,
                                               const void *data, size_t size,
                                               const uint64_t *clock_ptr);

bh_status_t bh_sensor_trace_validate(const void *data, size_t size);

bh_status_t bh_sensor_trace_get_info(const void *data, size_t size,
                                    bh_sensor_trace_info_t *info);

bh_status_t bh_sensor_trace_replay_reset(bh_sensor_trace_replay_t *replay);

uint64_t bh_sensor_trace_replay_now_ns(const bh_sensor_trace_replay_t *replay);

int bh_sensor_trace_replay_eof(const bh_sensor_trace_replay_t *replay);

size_t bh_sensor_trace_replay_remaining(const bh_sensor_trace_replay_t *replay);

bh_status_t bh_sensor_trace_replay_peek(const bh_sensor_trace_replay_t *replay,
                                       bh_sensor_sample_t *out);

bh_status_t bh_sensor_trace_replay_next(bh_sensor_trace_replay_t *replay,
                                       bh_sensor_sample_t *out);

bh_status_t bh_sensor_trace_replay_poll(bh_sensor_trace_replay_t *replay,
                                       bh_sensor_sample_t *out);

bh_status_t bh_sensor_trace_replay_read_type(bh_sensor_trace_replay_t *replay,
                                            bh_sensor_type_t type,
                                            bh_sensor_sample_t *out);

int bh_sensor_trace_replay_last_duplicate(const bh_sensor_trace_replay_t *replay);
int bh_sensor_trace_replay_last_out_of_order(const bh_sensor_trace_replay_t *replay);
int bh_sensor_trace_replay_last_restart(const bh_sensor_trace_replay_t *replay);
int bh_sensor_trace_replay_last_missing(const bh_sensor_trace_replay_t *replay);

struct bh_virtual_sensor_bank;
void bh_virtual_sensors_bind_trace(struct bh_virtual_sensor_bank *bank,
                                   bh_sensor_trace_replay_t *replay);

#endif /* BHARAT_DRIVERS_SENSOR_TRACE_REPLAY_H */
