#include "bharat/stacks/media/audio/bh_audio_sink.h"

/* Local byte copy helpers keep this file independent of a C library. */
static void bh_sink_memcpy(void *dst, const void *src, size_t size) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0u; i < size; ++i) {
        d[i] = s[i];
    }
}

static void bh_sink_memzero(void *dst, size_t size) {
    uint8_t *bytes = (uint8_t *)dst;
    for (size_t i = 0u; i < size; ++i) {
        bytes[i] = 0u;
    }
}

bool bh_audio_sink_is_valid(const bh_audio_sink_t *sink) {
    if (sink == NULL || sink->ops == NULL) {
        return false;
    }
    return sink->ops->configure != NULL && sink->ops->write != NULL &&
           sink->ops->capacity != NULL && sink->ops->start != NULL &&
           sink->ops->stop != NULL && sink->ops->reset != NULL;
}

bh_audio_status_t bh_audio_sink_configure(const bh_audio_sink_t *sink,
                                          const bh_pcm_desc_t *format) {
    if (!bh_audio_sink_is_valid(sink) || format == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    return sink->ops->configure(sink->ctx, format);
}

bh_audio_status_t bh_audio_sink_write(const bh_audio_sink_t *sink,
                                      const int16_t *frames,
                                      size_t frame_count,
                                      size_t *frames_written) {
    if (frames_written == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    *frames_written = 0u;
    if (!bh_audio_sink_is_valid(sink) ||
        (frames == NULL && frame_count > 0u)) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    return sink->ops->write(sink->ctx, frames, frame_count, frames_written);
}

size_t bh_audio_sink_capacity(const bh_audio_sink_t *sink) {
    if (!bh_audio_sink_is_valid(sink)) {
        return 0u;
    }
    return sink->ops->capacity(sink->ctx);
}

bh_audio_status_t bh_audio_sink_start(const bh_audio_sink_t *sink) {
    if (!bh_audio_sink_is_valid(sink)) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    return sink->ops->start(sink->ctx);
}

bh_audio_status_t bh_audio_sink_stop(const bh_audio_sink_t *sink) {
    if (!bh_audio_sink_is_valid(sink)) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    return sink->ops->stop(sink->ctx);
}

bh_audio_status_t bh_audio_sink_reset(const bh_audio_sink_t *sink) {
    if (!bh_audio_sink_is_valid(sink)) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    return sink->ops->reset(sink->ctx);
}

/* ---- Deterministic simulated backend ---- */

static size_t bh_sim_channel_count(const bh_audio_sink_sim_t *sim) {
    return (size_t)sim->format.channels;
}

static bh_audio_status_t bh_sim_configure(void *ctx,
                                          const bh_pcm_desc_t *format) {
    bh_audio_sink_sim_t *sim = (bh_audio_sink_sim_t *)ctx;
    if (sim == NULL || format == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (!bh_pcm_desc_is_valid(format) ||
        format->format != BH_PCM_FORMAT_S16_LE) {
        return BH_AUDIO_ERR_UNSUPPORTED;
    }
    sim->format = *format;
    sim->read_pos = 0u;
    sim->write_pos = 0u;
    sim->count = 0u;
    sim->configured = true;
    sim->running = false;
    sim->injected_write_error = BH_AUDIO_OK;
    sim->injected_write_error_count = 0u;
    return BH_AUDIO_OK;
}

static bh_audio_status_t bh_sim_write(void *ctx, const int16_t *frames,
                                      size_t frame_count,
                                      size_t *frames_written) {
    bh_audio_sink_sim_t *sim = (bh_audio_sink_sim_t *)ctx;
    if (sim == NULL || frames_written == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    *frames_written = 0u;
    if (!sim->configured) {
        return BH_AUDIO_ERR_STATE;
    }
    if (!sim->running) {
        return BH_AUDIO_ERR_STATE;
    }
    if (frames == NULL && frame_count > 0u) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (sim->injected_write_error_count > 0u &&
        sim->injected_write_error != BH_AUDIO_OK) {
        sim->injected_write_error_count--;
        return sim->injected_write_error;
    }
    size_t free_frames = sim->capacity_frames - sim->count;
    if (sim->max_write_frames > 0u && free_frames > sim->max_write_frames) {
        free_frames = sim->max_write_frames;
    }
    size_t accept = frame_count;
    if (accept > free_frames) {
        accept = free_frames;
    }
    if (accept == 0u) {
        return BH_AUDIO_OK;
    }
    const size_t channels = bh_sim_channel_count(sim);
    size_t first = sim->capacity_frames - sim->write_pos;
    if (first > accept) {
        first = accept;
    }
    bh_sink_memcpy(sim->storage + sim->write_pos * channels, frames,
                   first * channels * sizeof(int16_t));
    const size_t second = accept - first;
    if (second > 0u) {
        bh_sink_memcpy(sim->storage,
                       frames + first * channels,
                       second * channels * sizeof(int16_t));
    }
    sim->write_pos = (sim->write_pos + accept) % sim->capacity_frames;
    sim->count += accept;
    sim->frames_written_total += accept;
    *frames_written = accept;
    return BH_AUDIO_OK;
}

static size_t bh_sim_capacity(const void *ctx) {
    const bh_audio_sink_sim_t *sim = (const bh_audio_sink_sim_t *)ctx;
    if (sim == NULL || !sim->configured) {
        return 0u;
    }
    return sim->capacity_frames - sim->count;
}

static bh_audio_status_t bh_sim_start(void *ctx) {
    bh_audio_sink_sim_t *sim = (bh_audio_sink_sim_t *)ctx;
    if (sim == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (!sim->configured) {
        return BH_AUDIO_ERR_STATE;
    }
    sim->running = true;
    sim->start_count++;
    return BH_AUDIO_OK;
}

static bh_audio_status_t bh_sim_stop(void *ctx) {
    bh_audio_sink_sim_t *sim = (bh_audio_sink_sim_t *)ctx;
    if (sim == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (!sim->configured) {
        return BH_AUDIO_ERR_STATE;
    }
    sim->running = false;
    sim->stop_count++;
    return BH_AUDIO_OK;
}

static bh_audio_status_t bh_sim_reset(void *ctx) {
    bh_audio_sink_sim_t *sim = (bh_audio_sink_sim_t *)ctx;
    if (sim == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    sim->read_pos = 0u;
    sim->write_pos = 0u;
    sim->count = 0u;
    sim->running = false;
    sim->reset_count++;
    sim->injected_write_error = BH_AUDIO_OK;
    sim->injected_write_error_count = 0u;
    return BH_AUDIO_OK;
}

static const bh_audio_sink_ops_t bh_sim_ops = {
    .configure = bh_sim_configure,
    .write = bh_sim_write,
    .capacity = bh_sim_capacity,
    .start = bh_sim_start,
    .stop = bh_sim_stop,
    .reset = bh_sim_reset,
};

bh_audio_status_t bh_audio_sink_sim_init(bh_audio_sink_sim_t *sim,
                                         int16_t *storage,
                                         size_t capacity_frames,
                                         size_t max_write_frames) {
    if (sim == NULL || storage == NULL || capacity_frames == 0u) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    bh_sink_memzero(sim, sizeof(*sim));
    sim->storage = storage;
    sim->capacity_frames = capacity_frames;
    sim->max_write_frames = max_write_frames;
    return BH_AUDIO_OK;
}

bh_audio_sink_t bh_audio_sink_sim_sink(bh_audio_sink_sim_t *sim) {
    bh_audio_sink_t sink;
    sink.ops = &bh_sim_ops;
    sink.ctx = sim;
    return sink;
}

bh_audio_status_t bh_audio_sink_sim_read(bh_audio_sink_sim_t *sim,
                                         int16_t *dst, size_t max_frames,
                                         size_t *out_frames) {
    if (out_frames == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    *out_frames = 0u;
    if (sim == NULL || (dst == NULL && max_frames > 0u)) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (!sim->configured) {
        return BH_AUDIO_ERR_STATE;
    }
    size_t take = sim->count;
    if (take > max_frames) {
        take = max_frames;
    }
    if (take == 0u) {
        return BH_AUDIO_OK;
    }
    const size_t channels = bh_sim_channel_count(sim);
    size_t first = sim->capacity_frames - sim->read_pos;
    if (first > take) {
        first = take;
    }
    bh_sink_memcpy(dst, sim->storage + sim->read_pos * channels,
                   first * channels * sizeof(int16_t));
    const size_t second = take - first;
    if (second > 0u) {
        bh_sink_memcpy(dst + first * channels, sim->storage,
                       second * channels * sizeof(int16_t));
    }
    sim->read_pos = (sim->read_pos + take) % sim->capacity_frames;
    sim->count -= take;
    if (sim->count == 0u) {
        sim->read_pos = 0u;
        sim->write_pos = 0u;
    }
    sim->frames_read_total += take;
    *out_frames = take;
    return BH_AUDIO_OK;
}

bh_audio_status_t bh_audio_sink_sim_inject_write_error(
    bh_audio_sink_sim_t *sim, bh_audio_status_t error, uint32_t count) {
    if (sim == NULL || error == BH_AUDIO_OK) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    sim->injected_write_error = error;
    sim->injected_write_error_count = count;
    return BH_AUDIO_OK;
}
