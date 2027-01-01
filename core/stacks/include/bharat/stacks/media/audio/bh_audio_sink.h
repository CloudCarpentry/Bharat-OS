#ifndef BHARAT_STACKS_MEDIA_AUDIO_BH_AUDIO_SINK_H
#define BHARAT_STACKS_MEDIA_AUDIO_BH_AUDIO_SINK_H

#include "bharat/stacks/media/audio/bh_pcm.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Minimal audio sink contract. Hardware drivers (VirtIO Sound, Intel HDA,
 * USB Audio, ARM I2S, external codecs) implement these operations; the
 * processing and playback layers depend only on this vtable.
 */
typedef struct bh_audio_sink_ops {
    bh_audio_status_t (*configure)(void *ctx,
                                   const bh_pcm_desc_t *format);
    bh_audio_status_t (*write)(void *ctx, const int16_t *frames,
                               size_t frame_count, size_t *frames_written);
    size_t (*capacity)(const void *ctx);
    bh_audio_status_t (*start)(void *ctx);
    bh_audio_status_t (*stop)(void *ctx);
    bh_audio_status_t (*reset)(void *ctx);
} bh_audio_sink_ops_t;

typedef struct {
    const bh_audio_sink_ops_t *ops;
    void *ctx;
} bh_audio_sink_t;

/* Validating wrappers around the vtable. NULL or partial sinks fail closed. */
bh_audio_status_t bh_audio_sink_configure(const bh_audio_sink_t *sink,
                                          const bh_pcm_desc_t *format);
bh_audio_status_t bh_audio_sink_write(const bh_audio_sink_t *sink,
                                      const int16_t *frames,
                                      size_t frame_count,
                                      size_t *frames_written);
size_t bh_audio_sink_capacity(const bh_audio_sink_t *sink);
bh_audio_status_t bh_audio_sink_start(const bh_audio_sink_t *sink);
bh_audio_status_t bh_audio_sink_stop(const bh_audio_sink_t *sink);
bh_audio_status_t bh_audio_sink_reset(const bh_audio_sink_t *sink);
bool bh_audio_sink_is_valid(const bh_audio_sink_t *sink);

/*
 * Deterministic simulated sink for host tests. It stores accepted frames in
 * caller-owned ring storage; no allocation happens inside the library.
 */
typedef struct {
    int16_t *storage;
    size_t capacity_frames;
    size_t max_write_frames; /* 0 = no artificial per-write limit */
    size_t read_pos;
    size_t write_pos;
    size_t count;
    bh_pcm_desc_t format;
    bool configured;
    bool running;
    uint64_t frames_written_total;
    uint64_t frames_read_total;
    uint64_t start_count;
    uint64_t stop_count;
    uint64_t reset_count;
    bh_audio_status_t injected_write_error;
    uint32_t injected_write_error_count;
} bh_audio_sink_sim_t;

bh_audio_status_t bh_audio_sink_sim_init(bh_audio_sink_sim_t *sim,
                                         int16_t *storage,
                                         size_t capacity_frames,
                                         size_t max_write_frames);
bh_audio_sink_t bh_audio_sink_sim_sink(bh_audio_sink_sim_t *sim);

/* Pop frames from the simulated device FIFO (models the hardware drain). */
bh_audio_status_t bh_audio_sink_sim_read(bh_audio_sink_sim_t *sim,
                                         int16_t *dst, size_t max_frames,
                                         size_t *out_frames);

/* Make the next `count` writes fail with `error`. */
bh_audio_status_t bh_audio_sink_sim_inject_write_error(
    bh_audio_sink_sim_t *sim, bh_audio_status_t error, uint32_t count);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_MEDIA_AUDIO_BH_AUDIO_SINK_H */
