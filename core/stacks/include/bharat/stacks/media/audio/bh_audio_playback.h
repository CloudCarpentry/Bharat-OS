#ifndef BHARAT_STACKS_MEDIA_AUDIO_BH_AUDIO_PLAYBACK_H
#define BHARAT_STACKS_MEDIA_AUDIO_BH_AUDIO_PLAYBACK_H

#include "bharat/stacks/media/audio/bh_audio_sink.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Bounded playback engine for interleaved S16 PCM.
 *
 * The caller owns the ring storage and the sink; the engine performs no
 * dynamic allocation. Pumping from the ring to the sink is explicit and
 * deterministic so it can run from a timer, interrupt worker or user thread.
 */
typedef enum {
    BH_AUDIO_PLAYBACK_STOPPED = 0,
    BH_AUDIO_PLAYBACK_PLAYING,
    BH_AUDIO_PLAYBACK_PAUSED,
    BH_AUDIO_PLAYBACK_DRAINING,
    BH_AUDIO_PLAYBACK_END_OF_STREAM,
    BH_AUDIO_PLAYBACK_ERROR
} bh_audio_playback_state_t;

typedef struct {
    int16_t *ring_storage;      /* caller-owned, frames * channels samples */
    size_t ring_capacity_frames;/* >= 1 */
    bh_pcm_desc_t format;       /* S16_LE, mono or stereo, valid rate */
    bh_audio_sink_t sink;       /* must provide all six operations */
} bh_audio_playback_config_t;

typedef struct {
    bh_audio_playback_state_t state;
    bh_audio_status_t last_error;
    bh_audio_sink_t sink;
    bh_pcm_desc_t format;
    int16_t *storage;
    size_t capacity_frames;
    size_t read_pos;
    size_t write_pos;
    size_t count;
    uint64_t frames_enqueued;
    uint64_t frames_presented;
    uint64_t underrun_count;
    uint64_t backend_error_count;
    bool eof_submitted;
    bool initialized;
} bh_audio_playback_t;

/* Initializes the ring and configures/resets the sink. */
bh_audio_status_t bh_audio_playback_init(bh_audio_playback_t *playback,
                                         const bh_audio_playback_config_t *cfg);

/* STOPPED -> PLAYING, or PAUSED -> PLAYING (resumes). */
bh_audio_status_t bh_audio_playback_play(bh_audio_playback_t *playback);
/* PAUSED -> PLAYING only. */
bh_audio_status_t bh_audio_playback_resume(bh_audio_playback_t *playback);
/* PLAYING -> PAUSED; the sink is stopped and the ring is retained. */
bh_audio_status_t bh_audio_playback_pause(bh_audio_playback_t *playback);
/* Any state (including ERROR) -> STOPPED; clears ring and error. */
bh_audio_status_t bh_audio_playback_stop(bh_audio_playback_t *playback);
/* Cancellation: stops, clears the ring and returns to STOPPED. */
bh_audio_status_t bh_audio_playback_cancel(bh_audio_playback_t *playback);
/* Marks end of input; PLAYING enters DRAINING. Allowed while paused too. */
bh_audio_status_t bh_audio_playback_drain(bh_audio_playback_t *playback);

/*
 * Queue frames. Returns BH_AUDIO_OK with a partial count when the ring has
 * some free space, and BH_AUDIO_ERR_AGAIN with zero written when it is full.
 */
bh_audio_status_t bh_audio_playback_write(bh_audio_playback_t *playback,
                                          const int16_t *frames,
                                          size_t frame_count,
                                          size_t *frames_written);

/*
 * Push queued frames to the sink while capacity allows. Partial backend
 * writes commit exactly the accepted frames. Returns BH_AUDIO_ERR_AGAIN
 * never; backpressure returns BH_AUDIO_OK with fewer frames sent.
 * Returns BH_AUDIO_ERR_UNDERRUN when the ring ran empty before drain.
 * Enters ERROR and returns the backend error if the sink fails.
 */
bh_audio_status_t bh_audio_playback_pump(bh_audio_playback_t *playback,
                                         size_t *frames_sent);

/* Frame-based position (frames accepted by the sink since last stop). */
uint64_t bh_audio_playback_position_frames(
    const bh_audio_playback_t *playback);
/* Playback timestamp in nanoseconds from the presented frame counter. */
uint64_t bh_audio_playback_position_ns(const bh_audio_playback_t *playback);
uint64_t bh_audio_playback_queued_frames(
    const bh_audio_playback_t *playback);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_MEDIA_AUDIO_BH_AUDIO_PLAYBACK_H */
