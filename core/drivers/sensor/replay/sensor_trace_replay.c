#include "sensor_trace_replay.h"

#include <string.h>

static uint32_t read_u32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t read_u64(const unsigned char *p)
{
    uint64_t v = 0u;
    size_t i;
    for (i = 0u; i < 8u; i++) {
        v |= ((uint64_t)p[i]) << (i * 8u);
    }
    return v;
}

static float read_f32(const unsigned char *p)
{
    uint32_t u = read_u32(p);
    float f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

static uint64_t replay_clock(const bh_sensor_trace_replay_t *replay)
{
    if (replay == 0) {
        return 0u;
    }
    if (replay->clock_fn != 0) {
        return replay->clock_fn(replay->clock_ctx);
    }
    if (replay->clock_ptr != 0) {
        return *replay->clock_ptr;
    }
    return replay->internal_clock_ns;
}

static int tracked_index(const bh_sensor_trace_replay_t *replay, uint32_t sensor_id)
{
    uint32_t i;
    if (replay == 0) {
        return -1;
    }
    for (i = 0u; i < replay->tracked_count; i++) {
        if (replay->tracked_ids[i] == sensor_id) {
            return (int)i;
        }
    }
    return -1;
}

static void track_timestamp(bh_sensor_trace_replay_t *replay, uint32_t sensor_id,
                           uint64_t ts, uint8_t *was_duplicate, uint8_t *was_ooo)
{
    int idx;
    uint8_t dup = 0u;
    uint8_t ooo = 0u;

    if (replay == 0) {
        return;
    }
    idx = tracked_index(replay, sensor_id);
    if (idx >= 0) {
        if (ts == replay->tracked_ts[idx]) {
            dup = 1u;
        }
        if (ts < replay->tracked_ts[idx]) {
            ooo = 1u;
        }
        replay->tracked_ts[idx] = ts;
    } else if (replay->tracked_count < BH_SENSOR_TRACE_MAX_TRACKED) {
        replay->tracked_ids[replay->tracked_count] = sensor_id;
        replay->tracked_ts[replay->tracked_count] = ts;
        replay->tracked_valid[replay->tracked_count] = 1u;
        replay->tracked_count++;
    }
    if (was_duplicate != 0) {
        *was_duplicate = dup;
    }
    if (was_ooo != 0) {
        *was_ooo = ooo;
    }
}

static bh_status_t decode_record(const bh_sensor_trace_replay_t *replay,
                                uint32_t index, bh_sensor_sample_t *out,
                                uint32_t *trace_flags)
{
    size_t off;
    uint8_t type;
    uint8_t value_count;
    uint16_t flags;
    uint32_t sensor_id;
    uint64_t timestamp;
    uint32_t sequence;
    uint32_t rec_trace_flags;
    uint32_t i;

    if (replay == 0 || out == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (index >= replay->record_count) {
        return BH_ERR_NOT_FOUND;
    }
    off = (size_t)BH_SENSOR_TRACE_HEADER_SIZE +
          ((size_t)index * (size_t)replay->record_size);
    if (off + BH_SENSOR_TRACE_RECORD_SIZE > replay->data_size) {
        return BH_ERR_FAULT;
    }

    type = replay->data[off + 0u];
    value_count = replay->data[off + 1u];
    flags = (uint16_t)replay->data[off + 2u] |
            ((uint16_t)replay->data[off + 3u] << 8);
    sensor_id = read_u32(&replay->data[off + 4u]);
    timestamp = read_u64(&replay->data[off + 8u]);
    sequence = read_u32(&replay->data[off + 16u]);
    rec_trace_flags = read_u32(&replay->data[off + 20u]);

    if (value_count > BH_SENSOR_MAX_VALUES) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    /* sensor type 0 is a marker/control record. */
    if (type != 0u && (type < BH_SENSOR_IMU || type > BH_SENSOR_SPEED)) {
        return BH_ERR_INVALID_ARGUMENT;
    }

    memset(out, 0, sizeof(*out));
    out->sensor = (type != 0u) ? (bh_sensor_id_t)type : (bh_sensor_id_t)sensor_id;
    (void)sensor_id;
    /* sensor identity as string not available; keep numeric. */
    out->type = type;
    out->timestamp_ns = timestamp;
    out->flags = flags;
    out->value_count = value_count;
    for (i = 0u; i < BH_SENSOR_MAX_VALUES; i++) {
        if (i < value_count) {
            out->values[i] = read_f32(&replay->data[off + 24u + i * 4u]);
        } else {
            out->values[i] = 0.0f;
        }
    }
    (void)flags;

    if (trace_flags != 0) {
        *trace_flags = rec_trace_flags;
    }
    (void)sequence;
    return BH_OK;
}

bh_status_t bh_sensor_trace_validate(const void *data, size_t size)
{
    const unsigned char *p = (const unsigned char *)data;
    uint32_t version;
    uint32_t record_count;
    uint32_t record_size;
    uint32_t flags;
    size_t expected;

    if (data == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (size < BH_SENSOR_TRACE_HEADER_SIZE) {
        return BH_ERR_FAULT;
    }
    if (memcmp(p, BH_SENSOR_TRACE_MAGIC, BH_SENSOR_TRACE_MAGIC_SIZE) != 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    version = read_u32(&p[8]);
    record_count = read_u32(&p[12]);
    record_size = read_u32(&p[16]);
    flags = read_u32(&p[20]);

    if (version != BH_SENSOR_TRACE_VERSION) {
        return BH_ERR_NOT_SUPPORTED;
    }
    if (record_size != BH_SENSOR_TRACE_RECORD_SIZE) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    expected = BH_SENSOR_TRACE_HEADER_SIZE +
               ((size_t)record_count * (size_t)record_size);
    if (size < expected) {
        return BH_ERR_FAULT;
    }
    /* Allow trailing bytes? Require exact for safety. */
    if (size != expected) {
        /* Trailing bytes are tolerated as padding only if within one record? Reject. */
        return BH_ERR_INVALID_ARGUMENT;
    }
    (void)flags;
    return BH_OK;
}

bh_status_t bh_sensor_trace_get_info(const void *data, size_t size,
                                    bh_sensor_trace_info_t *info)
{
    const unsigned char *p = (const unsigned char *)data;
    bh_status_t st = bh_sensor_trace_validate(data, size);
    if (st != BH_OK) {
        return st;
    }
    if (info == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    info->version = read_u32(&p[8]);
    info->record_count = read_u32(&p[12]);
    info->record_size = read_u32(&p[16]);
    info->flags = read_u32(&p[20]);
    return BH_OK;
}

static void replay_init_common(bh_sensor_trace_replay_t *replay,
                              const void *data, size_t size)
{
    const unsigned char *p = (const unsigned char *)data;

    if (replay == 0) {
        return;
    }
    memset(replay, 0, sizeof(*replay));
    replay->data = (const unsigned char *)data;
    replay->data_size = size;
    if (data != 0 && size >= BH_SENSOR_TRACE_HEADER_SIZE) {
        replay->version = read_u32(&p[8]);
        replay->record_count = read_u32(&p[12]);
        replay->record_size = read_u32(&p[16]);
        replay->flags = read_u32(&p[20]);
    }
}

void bh_sensor_trace_replay_init(bh_sensor_trace_replay_t *replay,
                                const void *data, size_t size)
{
    replay_init_common(replay, data, size);
    if (replay != 0) {
        replay->internal_clock_ns = 0u;
    }
}

void bh_sensor_trace_replay_init_with_clock(bh_sensor_trace_replay_t *replay,
                                          const void *data, size_t size,
                                          bh_sensor_trace_clock_fn clock_fn,
                                          void *clock_ctx)
{
    replay_init_common(replay, data, size);
    if (replay != 0) {
        replay->clock_fn = clock_fn;
        replay->clock_ctx = clock_ctx;
    }
}

void bh_sensor_trace_replay_init_with_clock_ptr(bh_sensor_trace_replay_t *replay,
                                               const void *data, size_t size,
                                               const uint64_t *clock_ptr)
{
    replay_init_common(replay, data, size);
    if (replay != 0) {
        replay->clock_ptr = clock_ptr;
    }
}

bh_status_t bh_sensor_trace_replay_reset(bh_sensor_trace_replay_t *replay)
{
    const unsigned char *data;
    size_t size;
    bh_sensor_trace_clock_fn fn;
    void *ctx;
    const uint64_t *ptr;
    uint64_t clk;

    if (replay == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    data = replay->data;
    size = replay->data_size;
    fn = replay->clock_fn;
    ctx = replay->clock_ctx;
    ptr = replay->clock_ptr;
    clk = replay->internal_clock_ns;
    replay_init_common(replay, data, size);
    replay->clock_fn = fn;
    replay->clock_ctx = ctx;
    replay->clock_ptr = ptr;
    replay->internal_clock_ns = clk;
    return BH_OK;
}

uint64_t bh_sensor_trace_replay_now_ns(const bh_sensor_trace_replay_t *replay)
{
    return replay_clock(replay);
}

int bh_sensor_trace_replay_eof(const bh_sensor_trace_replay_t *replay)
{
    if (replay == 0) {
        return 1;
    }
    return replay->end_of_trace ||
           (replay->next_record >= replay->record_count);
}

size_t bh_sensor_trace_replay_remaining(const bh_sensor_trace_replay_t *replay)
{
    if (replay == 0 || replay->next_record >= replay->record_count) {
        return 0u;
    }
    return (size_t)(replay->record_count - replay->next_record);
}

bh_status_t bh_sensor_trace_replay_peek(const bh_sensor_trace_replay_t *replay,
                                       bh_sensor_sample_t *out)
{
    uint32_t tf = 0u;
    if (replay == 0 || out == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (replay->next_record >= replay->record_count) {
        return BH_ERR_NOT_FOUND;
    }
    return decode_record(replay, replay->next_record, out, &tf);
}

static bh_status_t handle_record(bh_sensor_trace_replay_t *replay,
                                const bh_sensor_sample_t *rec, uint32_t trace_flags)
{
    uint8_t dup = 0u;
    uint8_t ooo = 0u;
    uint32_t sid = rec->sensor;

    replay->last_duplicate = 0u;
    replay->last_out_of_order = 0u;
    replay->last_restart = 0u;
    replay->last_missing = 0u;

    if (trace_flags & BH_SENSOR_TRACE_FLAG_END_OF_TRACE) {
        replay->end_of_trace = 1u;
    }
    if (trace_flags & BH_SENSOR_TRACE_FLAG_RESTART) {
        replay->last_restart = 1u;
    }
    if (trace_flags & BH_SENSOR_TRACE_FLAG_MISSING) {
        replay->last_missing = 1u;
    }

    track_timestamp(replay, sid, rec->timestamp_ns, &dup, &ooo);
    replay->last_duplicate = dup;
    if (ooo) {
        replay->last_out_of_order = 1u;
    }

    replay->sample = *rec;
    replay->has_sample = 1u;
    return BH_OK;
}

bh_status_t bh_sensor_trace_replay_next(bh_sensor_trace_replay_t *replay,
                                       bh_sensor_sample_t *out)
{
    bh_sensor_sample_t rec;
    uint32_t trace_flags = 0u;
    bh_status_t st;

    if (replay == 0 || out == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (replay->end_of_trace) {
        return BH_ERR_NOT_FOUND;
    }
    if (replay->next_record >= replay->record_count) {
        replay->end_of_trace = 1u;
        return BH_ERR_NOT_FOUND;
    }

    st = decode_record(replay, replay->next_record, &rec, &trace_flags);
    if (st != BH_OK) {
        return st;
    }

    replay->next_record++;
    st = handle_record(replay, &rec, trace_flags);
    if (st != BH_OK) {
        return st;
    }
    *out = replay->sample;
    return BH_OK;
}

bh_status_t bh_sensor_trace_replay_poll(bh_sensor_trace_replay_t *replay,
                                       bh_sensor_sample_t *out)
{
    bh_sensor_sample_t rec;
    uint32_t trace_flags = 0u;
    bh_status_t st;

    if (replay == 0 || out == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (replay->end_of_trace) {
        return BH_ERR_NOT_FOUND;
    }
    if (replay->next_record >= replay->record_count) {
        replay->end_of_trace = 1u;
        return BH_ERR_NOT_FOUND;
    }

    st = decode_record(replay, replay->next_record, &rec, &trace_flags);
    if (st != BH_OK) {
        return st;
    }
    if (rec.timestamp_ns > replay_clock(replay)) {
        return BH_ERR_TRY_AGAIN;
    }

    replay->next_record++;
    st = handle_record(replay, &rec, trace_flags);
    if (st != BH_OK) {
        return st;
    }
    *out = replay->sample;
    return BH_OK;
}

bh_status_t bh_sensor_trace_replay_read_type(bh_sensor_trace_replay_t *replay,
                                            bh_sensor_type_t type,
                                            bh_sensor_sample_t *out)
{
    uint32_t i;

    if (replay == 0 || out == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (type < BH_SENSOR_IMU || type > BH_SENSOR_SPEED) {
        return BH_ERR_NOT_FOUND;
    }

    /* Check pending cache first. */
    for (i = 0u; i < replay->pending_count; i++) {
        if (replay->pending[i].type == (uint32_t)type) {
            *out = replay->pending[i];
            /* remove */
            for (; i + 1u < replay->pending_count; i++) {
                replay->pending[i] = replay->pending[i + 1u];
            }
            replay->pending_count--;
            return BH_OK;
        }
    }

    /* Decode until matching type or end. */
    while (replay->next_record < replay->record_count && !replay->end_of_trace) {
        bh_sensor_sample_t rec;
        uint32_t trace_flags = 0u;
        bh_status_t st = decode_record(replay, replay->next_record, &rec, &trace_flags);
        if (st != BH_OK) {
            return st;
        }
        replay->next_record++;
        handle_record(replay, &rec, trace_flags);
        if (rec.type == (uint32_t)type) {
            *out = rec;
            return BH_OK;
        }
        /* cache non-matching if space */
        if (replay->pending_count < BH_SENSOR_TRACE_MAX_PENDING) {
            replay->pending[replay->pending_count++] = rec;
        }
    }

    if (replay->next_record >= replay->record_count) {
        replay->end_of_trace = 1u;
    }
    return BH_ERR_NOT_FOUND;
}

int bh_sensor_trace_replay_last_duplicate(const bh_sensor_trace_replay_t *replay)
{
    return replay ? replay->last_duplicate : 0;
}

int bh_sensor_trace_replay_last_out_of_order(const bh_sensor_trace_replay_t *replay)
{
    return replay ? replay->last_out_of_order : 0;
}

int bh_sensor_trace_replay_last_restart(const bh_sensor_trace_replay_t *replay)
{
    return replay ? replay->last_restart : 0;
}

int bh_sensor_trace_replay_last_missing(const bh_sensor_trace_replay_t *replay)
{
    return replay ? replay->last_missing : 0;
}
