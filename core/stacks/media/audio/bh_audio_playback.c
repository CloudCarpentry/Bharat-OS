#include "bharat/stacks/media/audio/bh_audio_playback.h"

/* Local byte copy helpers keep this file independent of a C library. */
static void bh_playback_memcpy(void *dst, const void *src, size_t size) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0u; i < size; ++i) {
        d[i] = s[i];
    }
}

static void bh_playback_memzero(void *dst, size_t size) {
    uint8_t *bytes = (uint8_t *)dst;
    for (size_t i = 0u; i < size; ++i) {
        bytes[i] = 0u;
    }
}

static void bh_playback_reset_ring(bh_audio_playback_t *playback) {
    playback->read_pos = 0u;
    playback->write_pos = 0u;
    playback->count = 0u;
}

static size_t bh_playback_ring_free(const bh_audio_playback_t *playback) {
    return playback->capacity_frames - playback->count;
}

static void bh_playback_ring_write(bh_audio_playback_t *playback,
                                   const int16_t *src, size_t frames) {
    const size_t channels = (size_t)playback->format.channels;
    size_t first = playback->capacity_frames - playback->write_pos;
    if (first > frames) {
        first = frames;
    }
    bh_playback_memcpy(playback->storage + playback->write_pos * channels, src,
                       first * channels * sizeof(int16_t));
    const size_t second = frames - first;
    if (second > 0u) {
        bh_playback_memcpy(playback->storage,
                           src + first * channels,
                           second * channels * sizeof(int16_t));
    }
    playback->write_pos =
        (playback->write_pos + frames) % playback->capacity_frames;
    playback->count += frames;
}

static const int16_t *bh_playback_ring_peek(
    const bh_audio_playback_t *playback, size_t *contiguous_frames) {
    const size_t channels = (size_t)playback->format.channels;
    size_t contiguous = playback->capacity_frames - playback->read_pos;
    if (contiguous > playback->count) {
        contiguous = playback->count;
    }
    *contiguous_frames = contiguous;
    return playback->storage + playback->read_pos * channels;
}

static void bh_playback_ring_consume(bh_audio_playback_t *playback,
                                     size_t frames) {
    playback->read_pos =
        (playback->read_pos + frames) % playback->capacity_frames;
    playback->count -= frames;
    if (playback->count == 0u) {
        playback->read_pos = 0u;
        playback->write_pos = 0u;
    }
}

static bh_audio_status_t bh_playback_fail(bh_audio_playback_t *playback,
                                          bh_audio_status_t status) {
    playback->state = BH_AUDIO_PLAYBACK_ERROR;
    playback->last_error = status;
    return status;
}

bh_audio_status_t bh_audio_playback_init(
    bh_audio_playback_t *playback,
    const bh_audio_playback_config_t *cfg) {
    if (playback == NULL || cfg == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    bh_playback_memzero(playback, sizeof(*playback));
    playback->state = BH_AUDIO_PLAYBACK_STOPPED;
    playback->last_error = BH_AUDIO_OK;
    if (cfg->ring_storage == NULL || cfg->ring_capacity_frames == 0u ||
        !bh_audio_sink_is_valid(&cfg->sink)) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (!bh_pcm_desc_is_valid(&cfg->format) ||
        cfg->format.format != BH_PCM_FORMAT_S16_LE) {
        return BH_AUDIO_ERR_INVALID_FORMAT;
    }
    playback->sink = cfg->sink;
    playback->format = cfg->format;
    playback->storage = cfg->ring_storage;
    playback->capacity_frames = cfg->ring_capacity_frames;
    playback->initialized = true;

    bh_audio_status_t status =
        bh_audio_sink_configure(&playback->sink, &playback->format);
    if (status != BH_AUDIO_OK) {
        playback->initialized = false;
        return bh_playback_fail(playback, status);
    }
    status = bh_audio_sink_reset(&playback->sink);
    if (status != BH_AUDIO_OK) {
        playback->initialized = false;
        return bh_playback_fail(playback, status);
    }
    return BH_AUDIO_OK;
}

bh_audio_status_t bh_audio_playback_play(bh_audio_playback_t *playback) {
    if (playback == NULL || !playback->initialized) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (playback->state == BH_AUDIO_PLAYBACK_PAUSED) {
        return bh_audio_playback_resume(playback);
    }
    if (playback->state != BH_AUDIO_PLAYBACK_STOPPED) {
        return BH_AUDIO_ERR_STATE;
    }
    const bh_audio_status_t status =
        bh_audio_sink_start(&playback->sink);
    if (status != BH_AUDIO_OK) {
        playback->backend_error_count++;
        return bh_playback_fail(playback, status);
    }
    playback->eof_submitted = false;
    playback->last_error = BH_AUDIO_OK;
    playback->state = BH_AUDIO_PLAYBACK_PLAYING;
    return BH_AUDIO_OK;
}

bh_audio_status_t bh_audio_playback_resume(bh_audio_playback_t *playback) {
    if (playback == NULL || !playback->initialized) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (playback->state != BH_AUDIO_PLAYBACK_PAUSED) {
        return BH_AUDIO_ERR_STATE;
    }
    const bh_audio_status_t status =
        bh_audio_sink_start(&playback->sink);
    if (status != BH_AUDIO_OK) {
        playback->backend_error_count++;
        return bh_playback_fail(playback, status);
    }
    playback->state = playback->eof_submitted
                          ? BH_AUDIO_PLAYBACK_DRAINING
                          : BH_AUDIO_PLAYBACK_PLAYING;
    return BH_AUDIO_OK;
}

bh_audio_status_t bh_audio_playback_pause(bh_audio_playback_t *playback) {
    if (playback == NULL || !playback->initialized) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (playback->state != BH_AUDIO_PLAYBACK_PLAYING) {
        return BH_AUDIO_ERR_STATE;
    }
    const bh_audio_status_t status = bh_audio_sink_stop(&playback->sink);
    if (status != BH_AUDIO_OK) {
        playback->backend_error_count++;
        return bh_playback_fail(playback, status);
    }
    playback->state = BH_AUDIO_PLAYBACK_PAUSED;
    return BH_AUDIO_OK;
}

bh_audio_status_t bh_audio_playback_stop(bh_audio_playback_t *playback) {
    if (playback == NULL || !playback->initialized) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    (void)bh_audio_sink_stop(&playback->sink);
    (void)bh_audio_sink_reset(&playback->sink);
    bh_playback_reset_ring(playback);
    playback->frames_enqueued = 0u;
    playback->frames_presented = 0u;
    playback->eof_submitted = false;
    playback->last_error = BH_AUDIO_OK;
    playback->state = BH_AUDIO_PLAYBACK_STOPPED;
    return BH_AUDIO_OK;
}

bh_audio_status_t bh_audio_playback_cancel(bh_audio_playback_t *playback) {
    return bh_audio_playback_stop(playback);
}

bh_audio_status_t bh_audio_playback_drain(bh_audio_playback_t *playback) {
    if (playback == NULL || !playback->initialized) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (playback->state == BH_AUDIO_PLAYBACK_PLAYING) {
        playback->eof_submitted = true;
        playback->state = BH_AUDIO_PLAYBACK_DRAINING;
        return BH_AUDIO_OK;
    }
    if (playback->state == BH_AUDIO_PLAYBACK_PAUSED ||
        playback->state == BH_AUDIO_PLAYBACK_DRAINING) {
        playback->eof_submitted = true;
        return BH_AUDIO_OK;
    }
    return BH_AUDIO_ERR_STATE;
}

bh_audio_status_t bh_audio_playback_write(bh_audio_playback_t *playback,
                                          const int16_t *frames,
                                          size_t frame_count,
                                          size_t *frames_written) {
    if (frames_written == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    *frames_written = 0u;
    if (playback == NULL || !playback->initialized ||
        (frames == NULL && frame_count > 0u)) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (playback->state != BH_AUDIO_PLAYBACK_STOPPED &&
        playback->state != BH_AUDIO_PLAYBACK_PLAYING &&
        playback->state != BH_AUDIO_PLAYBACK_PAUSED) {
        return BH_AUDIO_ERR_STATE;
    }
    if (playback->eof_submitted) {
        return BH_AUDIO_ERR_STATE;
    }
    if (frame_count == 0u) {
        return BH_AUDIO_OK;
    }
    size_t free_frames = bh_playback_ring_free(playback);
    size_t accept = frame_count;
    if (accept > free_frames) {
        accept = free_frames;
    }
    if (accept == 0u) {
        return BH_AUDIO_ERR_AGAIN;
    }
    bh_playback_ring_write(playback, frames, accept);
    playback->frames_enqueued += accept;
    *frames_written = accept;
    return BH_AUDIO_OK;
}

bh_audio_status_t bh_audio_playback_pump(bh_audio_playback_t *playback,
                                         size_t *frames_sent) {
    if (frames_sent == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    *frames_sent = 0u;
    if (playback == NULL || !playback->initialized) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (playback->state == BH_AUDIO_PLAYBACK_ERROR) {
        return playback->last_error;
    }
    if (playback->state != BH_AUDIO_PLAYBACK_PLAYING &&
        playback->state != BH_AUDIO_PLAYBACK_DRAINING) {
        return BH_AUDIO_OK;
    }

    size_t sent = 0u;
    bh_audio_status_t underrun_status = BH_AUDIO_OK;
    for (;;) {
        if (playback->count == 0u) {
            if (playback->eof_submitted ||
                playback->state == BH_AUDIO_PLAYBACK_DRAINING) {
                const bh_audio_status_t stop_status =
                    bh_audio_sink_stop(&playback->sink);
                if (stop_status != BH_AUDIO_OK) {
                    playback->backend_error_count++;
                    *frames_sent = sent;
                    return bh_playback_fail(playback, stop_status);
                }
                playback->eof_submitted = true;
                playback->state = BH_AUDIO_PLAYBACK_END_OF_STREAM;
                break;
            }
            if (sent == 0u) {
                playback->underrun_count++;
                underrun_status = BH_AUDIO_ERR_UNDERRUN;
            }
            break;
        }
        const size_t capacity = bh_audio_sink_capacity(&playback->sink);
        if (capacity == 0u) {
            break; /* backend backpressure */
        }
        size_t contiguous = 0u;
        const int16_t *chunk =
            bh_playback_ring_peek(playback, &contiguous);
        size_t to_send = contiguous;
        if (to_send > capacity) {
            to_send = capacity;
        }
        if (to_send == 0u) {
            break;
        }
        size_t written = 0u;
        const bh_audio_status_t status = bh_audio_sink_write(
            &playback->sink, chunk, to_send, &written);
        if (written > to_send) {
            written = to_send; /* clamp a misbehaving backend */
        }
        if (written > 0u) {
            bh_playback_ring_consume(playback, written);
            playback->frames_presented += written;
            sent += written;
        }
        if (status != BH_AUDIO_OK) {
            playback->backend_error_count++;
            *frames_sent = sent;
            (void)bh_audio_sink_stop(&playback->sink);
            return bh_playback_fail(playback, status);
        }
        if (written == 0u) {
            break; /* backend backpressure without error */
        }
    }
    *frames_sent = sent;
    if (underrun_status != BH_AUDIO_OK) {
        return underrun_status;
    }
    return BH_AUDIO_OK;
}

uint64_t bh_audio_playback_position_frames(
    const bh_audio_playback_t *playback) {
    if (playback == NULL || !playback->initialized) {
        return 0u;
    }
    return playback->frames_presented;
}

uint64_t bh_audio_playback_position_ns(
    const bh_audio_playback_t *playback) {
    if (playback == NULL || !playback->initialized ||
        playback->format.sample_rate == 0u) {
        return 0u;
    }
    const uint64_t frames = playback->frames_presented;
    const uint64_t rate = (uint64_t)playback->format.sample_rate;
    return (frames / rate) * UINT64_C(1000000000) +
           ((frames % rate) * UINT64_C(1000000000)) / rate;
}

uint64_t bh_audio_playback_queued_frames(
    const bh_audio_playback_t *playback) {
    if (playback == NULL || !playback->initialized) {
        return 0u;
    }
    return (uint64_t)playback->count;
}
