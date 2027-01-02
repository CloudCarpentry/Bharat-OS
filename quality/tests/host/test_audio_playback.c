#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bharat/stacks/media/audio/bh_audio_playback.h"

static void make_playback(bh_audio_playback_t *playback,
                          bh_audio_sink_sim_t *sim, int16_t *sim_storage,
                          size_t sim_capacity, int16_t *ring, size_t ring_cap,
                          size_t max_write, uint32_t rate, uint8_t channels) {
    assert(bh_audio_sink_sim_init(sim, sim_storage, sim_capacity, max_write) ==
           BH_AUDIO_OK);
    bh_audio_playback_config_t cfg = {
        .ring_storage = ring,
        .ring_capacity_frames = ring_cap,
        .format = {rate, channels, BH_PCM_FORMAT_S16_LE},
        .sink = bh_audio_sink_sim_sink(sim),
    };
    assert(bh_audio_playback_init(playback, &cfg) == BH_AUDIO_OK);
}

static void test_backend_api_and_invalid_init(void) {
    int16_t storage[4];
    int16_t ring[4];
    bh_audio_sink_sim_t sim;
    bh_audio_playback_t playback;

    assert(bh_audio_sink_sim_init(NULL, storage, 4u, 0u) ==
           BH_AUDIO_ERR_INVALID_ARGUMENT);
    assert(bh_audio_sink_sim_init(&sim, NULL, 4u, 0u) ==
           BH_AUDIO_ERR_INVALID_ARGUMENT);
    assert(bh_audio_sink_sim_init(&sim, storage, 0u, 0u) ==
           BH_AUDIO_ERR_INVALID_ARGUMENT);
    assert(bh_audio_sink_sim_init(&sim, storage, 4u, 0u) == BH_AUDIO_OK);

    bh_audio_sink_t sink = bh_audio_sink_sim_sink(&sim);
    assert(bh_audio_sink_is_valid(&sink));
    assert(!bh_audio_sink_is_valid(NULL));
    bh_audio_sink_t broken = sink;
    broken.ops = NULL;
    assert(!bh_audio_sink_is_valid(&broken));
    assert(bh_audio_sink_capacity(&broken) == 0u);

    bh_pcm_desc_t fmt = {48000u, 1u, BH_PCM_FORMAT_S16_LE};
    storage[0] = 123;
    assert(bh_audio_sink_write(&sink, storage, 1u, &(size_t){0}) ==
           BH_AUDIO_ERR_STATE);
    assert(bh_audio_sink_configure(&sink, &fmt) == BH_AUDIO_OK);
    assert(bh_audio_sink_capacity(&sink) == 4u);
    assert(bh_audio_sink_start(&sink) == BH_AUDIO_OK);
    size_t wrote_probe = 0u;
    assert(bh_audio_sink_write(&sink, storage, 1u, &wrote_probe) ==
           BH_AUDIO_OK);
    assert(wrote_probe == 1u);
    size_t read_frames = 0u;
    assert(bh_audio_sink_sim_read(&sim, storage, 4u, &read_frames) ==
           BH_AUDIO_OK);
    assert(read_frames == 1u);
    assert(bh_audio_sink_stop(&sink) == BH_AUDIO_OK);
    assert(bh_audio_sink_reset(&sink) == BH_AUDIO_OK);
    bh_pcm_desc_t u8 = {48000u, 1u, BH_PCM_FORMAT_U8};
    assert(bh_audio_sink_configure(&sink, &u8) == BH_AUDIO_ERR_UNSUPPORTED);
    assert(bh_audio_sink_configure(NULL, &fmt) ==
           BH_AUDIO_ERR_INVALID_ARGUMENT);
    assert(bh_audio_sink_write(&sink, NULL, 1u, &read_frames) ==
           BH_AUDIO_ERR_INVALID_ARGUMENT);
    assert(bh_audio_sink_write(&sink, storage, 1u, NULL) ==
           BH_AUDIO_ERR_INVALID_ARGUMENT);
    assert(bh_audio_sink_sim_inject_write_error(&sim, BH_AUDIO_OK, 1u) ==
           BH_AUDIO_ERR_INVALID_ARGUMENT);

    /* Playback initialization validation. */
    assert(bh_audio_playback_init(NULL, NULL) ==
           BH_AUDIO_ERR_INVALID_ARGUMENT);
    assert(bh_audio_playback_init(&playback, NULL) ==
           BH_AUDIO_ERR_INVALID_ARGUMENT);
    assert(bh_audio_sink_sim_init(&sim, storage, 4u, 0u) == BH_AUDIO_OK);
    sink = bh_audio_sink_sim_sink(&sim);
    bh_audio_playback_config_t cfg = {
        .ring_storage = ring,
        .ring_capacity_frames = 4u,
        .format = {48000u, 1u, BH_PCM_FORMAT_S16_LE},
        .sink = sink,
    };
    cfg.ring_storage = NULL;
    assert(bh_audio_playback_init(&playback, &cfg) ==
           BH_AUDIO_ERR_INVALID_ARGUMENT);
    cfg.ring_storage = ring;
    cfg.ring_capacity_frames = 0u;
    assert(bh_audio_playback_init(&playback, &cfg) ==
           BH_AUDIO_ERR_INVALID_ARGUMENT);
    cfg.ring_capacity_frames = 4u;
    cfg.format.format = BH_PCM_FORMAT_U8;
    assert(bh_audio_playback_init(&playback, &cfg) ==
           BH_AUDIO_ERR_INVALID_FORMAT);
    cfg.format = (bh_pcm_desc_t){48000u, 1u, BH_PCM_FORMAT_S16_LE};
    bh_audio_sink_t partial = sink;
    bh_audio_sink_ops_t ops = *sink.ops;
    ops.write = NULL;
    partial.ops = &ops;
    cfg.sink = partial;
    assert(bh_audio_playback_init(&playback, &cfg) ==
           BH_AUDIO_ERR_INVALID_ARGUMENT);
    assert(bh_audio_playback_play(NULL) == BH_AUDIO_ERR_INVALID_ARGUMENT);
}

static void test_state_transitions(void) {
    int16_t ring[8];
    int16_t sim_storage[8];
    bh_audio_sink_sim_t sim;
    bh_audio_playback_t playback;
    make_playback(&playback, &sim, sim_storage, 8u, ring, 8u, 0u, 48000u, 1u);

    assert(playback.state == BH_AUDIO_PLAYBACK_STOPPED);
    assert(bh_audio_playback_pause(&playback) == BH_AUDIO_ERR_STATE);
    assert(bh_audio_playback_resume(&playback) == BH_AUDIO_ERR_STATE);
    assert(bh_audio_playback_drain(&playback) == BH_AUDIO_ERR_STATE);
    size_t sent = 1u;
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK);
    assert(sent == 0u);

    assert(bh_audio_playback_play(&playback) == BH_AUDIO_OK);
    assert(playback.state == BH_AUDIO_PLAYBACK_PLAYING);
    assert(bh_audio_playback_play(&playback) == BH_AUDIO_ERR_STATE);
    assert(bh_audio_playback_pause(&playback) == BH_AUDIO_OK);
    assert(playback.state == BH_AUDIO_PLAYBACK_PAUSED);
    assert(bh_audio_playback_pause(&playback) == BH_AUDIO_ERR_STATE);
    assert(bh_audio_playback_resume(&playback) == BH_AUDIO_OK);
    assert(playback.state == BH_AUDIO_PLAYBACK_PLAYING);
    assert(bh_audio_playback_resume(&playback) == BH_AUDIO_ERR_STATE);
    assert(bh_audio_playback_pause(&playback) == BH_AUDIO_OK);
    /* play from PAUSED resumes as well */
    assert(bh_audio_playback_play(&playback) == BH_AUDIO_OK);
    assert(playback.state == BH_AUDIO_PLAYBACK_PLAYING);
    assert(bh_audio_playback_drain(&playback) == BH_AUDIO_OK);
    assert(playback.state == BH_AUDIO_PLAYBACK_DRAINING);
    assert(bh_audio_playback_drain(&playback) == BH_AUDIO_OK);
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK);
    assert(playback.state == BH_AUDIO_PLAYBACK_END_OF_STREAM);
    assert(bh_audio_playback_play(&playback) == BH_AUDIO_ERR_STATE);
    assert(bh_audio_playback_play(&playback) == BH_AUDIO_ERR_STATE);
    assert(bh_audio_playback_write(&playback, ring, 1u, &sent) ==
           BH_AUDIO_ERR_STATE);
    assert(bh_audio_playback_stop(&playback) == BH_AUDIO_OK);
    assert(playback.state == BH_AUDIO_PLAYBACK_STOPPED);
    assert(bh_audio_playback_play(&playback) == BH_AUDIO_OK);

    /* Drain requested while paused completes when resumed. */
    assert(bh_audio_playback_pause(&playback) == BH_AUDIO_OK);
    assert(bh_audio_playback_drain(&playback) == BH_AUDIO_OK);
    assert(playback.state == BH_AUDIO_PLAYBACK_PAUSED);
    assert(bh_audio_playback_resume(&playback) == BH_AUDIO_OK);
    assert(playback.state == BH_AUDIO_PLAYBACK_DRAINING);
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK);
    assert(playback.state == BH_AUDIO_PLAYBACK_END_OF_STREAM);
    assert(bh_audio_playback_stop(&playback) == BH_AUDIO_OK);
}

static void test_basic_playback_underrun_and_drain(void) {
    int16_t ring[4];
    int16_t sim_storage[8];
    int16_t sim_out[8];
    bh_audio_sink_sim_t sim;
    bh_audio_playback_t playback;
    static const int16_t first[4] = {100, 200, 300, 400};
    static const int16_t second[2] = {500, 600};
    make_playback(&playback, &sim, sim_storage, 8u, ring, 4u, 0u, 48000u, 1u);

    size_t wrote = 0u;
    assert(bh_audio_playback_write(&playback, first, 4u, &wrote) ==
           BH_AUDIO_OK);
    assert(wrote == 4u);
    assert(bh_audio_playback_queued_frames(&playback) == 4u);
    assert(bh_audio_playback_write(&playback, first, 1u, &wrote) ==
           BH_AUDIO_ERR_AGAIN);
    assert(wrote == 0u);

    assert(bh_audio_playback_play(&playback) == BH_AUDIO_OK);
    assert(sim.running);
    size_t sent = 0u;
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK);
    assert(sent == 4u);
    assert(bh_audio_playback_queued_frames(&playback) == 0u);
    assert(bh_audio_playback_position_frames(&playback) == 4u);
    assert(playback.state == BH_AUDIO_PLAYBACK_PLAYING);

    size_t got = 0u;
    assert(bh_audio_sink_sim_read(&sim, sim_out, 8u, &got) == BH_AUDIO_OK);
    assert(got == 4u);
    assert(memcmp(sim_out, first, sizeof(first)) == 0);

    assert(bh_audio_playback_pump(&playback, &sent) ==
           BH_AUDIO_ERR_UNDERRUN);
    assert(sent == 0u);
    assert(playback.underrun_count == 1u);

    assert(bh_audio_playback_write(&playback, second, 2u, &wrote) ==
           BH_AUDIO_OK);
    assert(wrote == 2u);
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK);
    assert(sent == 2u);
    assert(bh_audio_sink_sim_read(&sim, sim_out, 8u, &got) == BH_AUDIO_OK);
    assert(got == 2u && sim_out[0] == 500 && sim_out[1] == 600);
    assert(bh_audio_playback_position_frames(&playback) == 6u);

    assert(bh_audio_playback_drain(&playback) == BH_AUDIO_OK);
    assert(playback.state == BH_AUDIO_PLAYBACK_DRAINING);
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK);
    assert(sent == 0u);
    assert(playback.state == BH_AUDIO_PLAYBACK_END_OF_STREAM);
    assert(!sim.running);
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK);
    assert(sent == 0u);

    assert(bh_audio_playback_stop(&playback) == BH_AUDIO_OK);
    assert(playback.state == BH_AUDIO_PLAYBACK_STOPPED);
    assert(bh_audio_playback_position_frames(&playback) == 0u);
    assert(playback.underrun_count == 1u); /* statistics survive stop */
}

static void fill_pattern(int16_t *frames, size_t start, size_t count,
                         size_t channels) {
    for (size_t i = 0u; i < count; ++i) {
        const size_t frame = start + i;
        if (channels == 1u) {
            frames[i] = (int16_t)((int32_t)frame * 37 - 500);
        } else {
            frames[i * 2u] = (int16_t)((int32_t)frame * 37 - 500);
            frames[i * 2u + 1u] = (int16_t)(-(int32_t)frame * 19 + 300);
        }
    }
}

static void test_partial_writes_and_ring_wrap(void) {
    enum { TOTAL_FRAMES = 12, CHANNELS = 2 };
    int16_t ring[5 * CHANNELS];
    int16_t sim_storage[6 * CHANNELS];
    int16_t frames[TOTAL_FRAMES * CHANNELS];
    int16_t tmp[6 * CHANNELS];
    bh_audio_sink_sim_t sim;
    bh_audio_playback_t playback;
    fill_pattern(frames, 0u, TOTAL_FRAMES, CHANNELS);
    /* The pattern is stereo; place it explicitly. */
    for (size_t i = 0u; i < TOTAL_FRAMES; ++i) {
        frames[i * 2u] = (int16_t)((int32_t)i * 37 - 500);
        frames[i * 2u + 1u] = (int16_t)(-(int32_t)i * 19 + 300);
    }
    make_playback(&playback, &sim, sim_storage, 6u, ring, 5u, 2u, 44100u, 2u);
    assert(bh_audio_playback_play(&playback) == BH_AUDIO_OK);

    size_t submitted = 0u;
    size_t received = 0u;
    bool drained = false;
    size_t guard = 0u;
    while (playback.state != BH_AUDIO_PLAYBACK_END_OF_STREAM &&
           guard++ < 10000u) {
        if (submitted < TOTAL_FRAMES) {
            size_t wrote = 0u;
            const bh_audio_status_t wstatus = bh_audio_playback_write(
                &playback, frames + submitted * CHANNELS,
                TOTAL_FRAMES - submitted, &wrote);
            if (wstatus == BH_AUDIO_OK) {
                assert(wrote > 0u);
                submitted += wrote;
            } else {
                assert(wstatus == BH_AUDIO_ERR_AGAIN);
                assert(wrote == 0u);
            }
            if (submitted == TOTAL_FRAMES && !drained) {
                assert(bh_audio_playback_drain(&playback) == BH_AUDIO_OK);
                drained = true;
            }
        }
        size_t sent = 0u;
        const bh_audio_status_t pstatus =
            bh_audio_playback_pump(&playback, &sent);
        assert(pstatus == BH_AUDIO_OK || pstatus == BH_AUDIO_ERR_UNDERRUN);
        for (;;) {
            size_t got = 0u;
            assert(bh_audio_sink_sim_read(&sim, tmp, 6u, &got) ==
                   BH_AUDIO_OK);
            if (got == 0u) {
                break;
            }
            assert(received + got <= TOTAL_FRAMES);
            assert(memcmp(tmp, frames + received * CHANNELS,
                          got * CHANNELS * sizeof(int16_t)) == 0);
            received += got;
        }
    }
    for (;;) {
        size_t got = 0u;
        assert(bh_audio_sink_sim_read(&sim, tmp, 6u, &got) == BH_AUDIO_OK);
        if (got == 0u) {
            break;
        }
        assert(received + got <= TOTAL_FRAMES);
        assert(memcmp(tmp, frames + received * CHANNELS,
                      got * CHANNELS * sizeof(int16_t)) == 0);
        received += got;
    }
    assert(submitted == TOTAL_FRAMES);
    assert(received == TOTAL_FRAMES);
    assert(playback.state == BH_AUDIO_PLAYBACK_END_OF_STREAM);
    assert(bh_audio_playback_position_frames(&playback) == TOTAL_FRAMES);
    assert(bh_audio_playback_position_ns(&playback) == 272108u);
    assert(sim.max_write_frames == 2u);
}

static void test_backpressure_and_partial_queue(void) {
    int16_t ring[4];
    int16_t sim_storage[2];
    int16_t sim_out[2];
    bh_audio_sink_sim_t sim;
    bh_audio_playback_t playback;
    static const int16_t data[6] = {1, 2, 3, 4, 5, 6};
    make_playback(&playback, &sim, sim_storage, 2u, ring, 4u, 0u, 48000u, 1u);
    assert(bh_audio_playback_play(&playback) == BH_AUDIO_OK);

    size_t wrote = 0u;
    assert(bh_audio_playback_write(&playback, data, 6u, &wrote) ==
           BH_AUDIO_OK && wrote == 4u);
    size_t sent = 0u;
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK);
    assert(sent == 2u);
    assert(bh_audio_playback_queued_frames(&playback) == 2u);
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK);
    assert(sent == 0u); /* backend full: backpressure, no error */
    assert(playback.state == BH_AUDIO_PLAYBACK_PLAYING);

    /* The ring has two free slots: a larger write is partially accepted. */
    assert(bh_audio_playback_write(&playback, data, 6u, &wrote) ==
           BH_AUDIO_OK && wrote == 2u);
    assert(bh_audio_playback_write(&playback, data, 1u, &wrote) ==
           BH_AUDIO_ERR_AGAIN && wrote == 0u);

    size_t got = 0u;
    assert(bh_audio_sink_sim_read(&sim, sim_out, 1u, &got) == BH_AUDIO_OK);
    assert(got == 1u && sim_out[0] == 1);
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK);
    assert(sent == 1u); /* next frame after 1,2 is 3 */
    assert(bh_audio_playback_queued_frames(&playback) == 3u);
    assert(bh_audio_sink_sim_read(&sim, sim_out, 2u, &got) == BH_AUDIO_OK);
    assert(got == 2u && sim_out[0] == 2 && sim_out[1] == 3);
}

static void test_pause_resume_starts_and_stops_sink(void) {
    int16_t ring[4];
    int16_t sim_storage[1];
    int16_t sim_out[1];
    bh_audio_sink_sim_t sim;
    bh_audio_playback_t playback;
    static const int16_t data[3] = {10, 20, 30};
    make_playback(&playback, &sim, sim_storage, 1u, ring, 4u, 0u, 48000u, 1u);
    assert(bh_audio_playback_play(&playback) == BH_AUDIO_OK);
    assert(sim.start_count == 1u);

    size_t wrote = 0u;
    assert(bh_audio_playback_write(&playback, data, 3u, &wrote) ==
           BH_AUDIO_OK && wrote == 3u);
    size_t sent = 0u;
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK);
    assert(sent == 1u);
    assert(bh_audio_playback_queued_frames(&playback) == 2u);

    assert(bh_audio_playback_pause(&playback) == BH_AUDIO_OK);
    assert(playback.state == BH_AUDIO_PLAYBACK_PAUSED);
    assert(!sim.running);
    assert(sim.stop_count == 1u);
    /* Paused pumping must not move data. */
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK);
    assert(sent == 0u && bh_audio_playback_queued_frames(&playback) == 2u);

    /* Writing while paused is allowed if the ring has room. */
    assert(bh_audio_playback_write(&playback, data, 1u, &wrote) ==
           BH_AUDIO_OK && wrote == 1u);
    assert(bh_audio_playback_resume(&playback) == BH_AUDIO_OK);
    assert(playback.state == BH_AUDIO_PLAYBACK_PLAYING);
    assert(sim.running && sim.start_count == 2u);

    size_t got = 0u;
    assert(bh_audio_sink_sim_read(&sim, sim_out, 1u, &got) == BH_AUDIO_OK);
    assert(got == 1u && sim_out[0] == 10);
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK && sent == 1u);
    assert(bh_audio_sink_sim_read(&sim, sim_out, 1u, &got) == BH_AUDIO_OK);
    assert(got == 1u && sim_out[0] == 20);
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK && sent == 1u);
    assert(bh_audio_sink_sim_read(&sim, sim_out, 1u, &got) == BH_AUDIO_OK);
    assert(got == 1u && sim_out[0] == 30);
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK && sent == 1u);
    assert(bh_audio_sink_sim_read(&sim, sim_out, 1u, &got) == BH_AUDIO_OK);
    assert(got == 1u && sim_out[0] == 10); /* written while paused */
    assert(bh_audio_playback_queued_frames(&playback) == 0u);
    assert(bh_audio_playback_pump(&playback, &sent) ==
           BH_AUDIO_ERR_UNDERRUN);

    assert(bh_audio_playback_drain(&playback) == BH_AUDIO_OK);
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK);
    assert(playback.state == BH_AUDIO_PLAYBACK_END_OF_STREAM);
    assert(sim.start_count == 2u && sim.stop_count == 2u);
}

static void test_cancel_and_error_recovery(void) {
    int16_t ring[4];
    int16_t sim_storage[4];
    int16_t sim_out[4];
    bh_audio_sink_sim_t sim;
    bh_audio_playback_t playback;
    static const int16_t data[3] = {7, 8, 9};
    make_playback(&playback, &sim, sim_storage, 4u, ring, 4u, 0u, 48000u, 1u);

    assert(bh_audio_playback_play(&playback) == BH_AUDIO_OK);
    size_t wrote = 0u;
    assert(bh_audio_playback_write(&playback, data, 3u, &wrote) ==
           BH_AUDIO_OK && wrote == 3u);
    size_t sent = 0u;
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK &&
           sent == 3u);
    assert(bh_audio_playback_cancel(&playback) == BH_AUDIO_OK);
    assert(playback.state == BH_AUDIO_PLAYBACK_STOPPED);
    assert(bh_audio_playback_queued_frames(&playback) == 0u);
    assert(bh_audio_playback_position_frames(&playback) == 0u);
    assert(!sim.running);
    size_t got = 0u;
    assert(bh_audio_sink_sim_read(&sim, sim_out, 4u, &got) == BH_AUDIO_OK);
    assert(got == 0u); /* cancel cleared the sink FIFO through reset */

    /* Backend error path. */
    assert(bh_audio_playback_play(&playback) == BH_AUDIO_OK);
    assert(bh_audio_playback_write(&playback, data, 2u, &wrote) ==
           BH_AUDIO_OK && wrote == 2u);
    assert(bh_audio_sink_sim_inject_write_error(&sim, BH_AUDIO_ERR_BACKEND,
                                                1u) == BH_AUDIO_OK);
    assert(bh_audio_playback_pump(&playback, &sent) ==
           BH_AUDIO_ERR_BACKEND);
    assert(sent == 0u);
    assert(playback.state == BH_AUDIO_PLAYBACK_ERROR);
    assert(playback.last_error == BH_AUDIO_ERR_BACKEND);
    assert(playback.backend_error_count == 1u);
    assert(bh_audio_playback_queued_frames(&playback) == 2u);
    assert(bh_audio_playback_pump(&playback, &sent) ==
           BH_AUDIO_ERR_BACKEND);
    assert(bh_audio_playback_write(&playback, data, 1u, &wrote) ==
           BH_AUDIO_ERR_STATE);

    /* Recovery through stop clears the error and the injected fault. */
    assert(bh_audio_playback_stop(&playback) == BH_AUDIO_OK);
    assert(playback.state == BH_AUDIO_PLAYBACK_STOPPED);
    assert(playback.last_error == BH_AUDIO_OK);
    assert(bh_audio_playback_queued_frames(&playback) == 0u);
    assert(bh_audio_playback_play(&playback) == BH_AUDIO_OK);
    assert(bh_audio_playback_write(&playback, data, 1u, &wrote) ==
           BH_AUDIO_OK && wrote == 1u);
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK &&
           sent == 1u);
    assert(bh_audio_sink_sim_read(&sim, sim_out, 4u, &got) == BH_AUDIO_OK);
    assert(got == 1u && sim_out[0] == 7);
    assert(playback.backend_error_count == 1u);
}

static void test_resource_exhaustion_and_capacity_one(void) {
    int16_t ring[1];
    int16_t sim_storage[1];
    int16_t sim_out[1];
    bh_audio_sink_sim_t sim;
    bh_audio_playback_t playback;
    static const int16_t data[5] = {1, 2, 3, 4, 5};
    make_playback(&playback, &sim, sim_storage, 1u, ring, 1u, 1u, 48000u, 1u);
    assert(bh_audio_playback_play(&playback) == BH_AUDIO_OK);

    size_t wrote = 0u;
    assert(bh_audio_playback_write(&playback, data, 5u, &wrote) ==
           BH_AUDIO_OK && wrote == 1u);
    assert(bh_audio_playback_write(&playback, data, 1u, &wrote) ==
           BH_AUDIO_ERR_AGAIN && wrote == 0u);
    size_t sent = 0u;
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK &&
           sent == 1u);
    size_t got = 0u;
    assert(bh_audio_sink_sim_read(&sim, sim_out, 1u, &got) == BH_AUDIO_OK);
    assert(got == 1u && sim_out[0] == 1);

    /* Zero-length write is a valid no-op even when the ring is full. */
    assert(bh_audio_playback_init(&playback,
                                  &(bh_audio_playback_config_t){
                                      .ring_storage = ring,
                                      .ring_capacity_frames = 1u,
                                      .format = {48000u, 1u,
                                                 BH_PCM_FORMAT_S16_LE},
                                      .sink = bh_audio_sink_sim_sink(&sim),
                                  }) == BH_AUDIO_OK);
    assert(bh_audio_playback_write(&playback, data, 0u, &wrote) ==
           BH_AUDIO_OK && wrote == 0u);
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK &&
           sent == 0u);
    assert(bh_audio_playback_pump(&playback, NULL) ==
           BH_AUDIO_ERR_INVALID_ARGUMENT);
}

static void test_frame_clocks_and_timestamps(void) {
    enum { RING_CAP = 512, SIM_CAP = 256, TOTAL = 22050 };
    int16_t ring[RING_CAP];
    int16_t sim_storage[SIM_CAP];
    int16_t chunk[SIM_CAP];
    int16_t sim_out[SIM_CAP];
    bh_audio_sink_sim_t sim;
    bh_audio_playback_t playback;
    memset(chunk, 0, sizeof(chunk));
    make_playback(&playback, &sim, sim_storage, SIM_CAP, ring, RING_CAP, 0u,
                  44100u, 1u);
    assert(bh_audio_playback_play(&playback) == BH_AUDIO_OK);

    size_t submitted = 0u;
    while (submitted < TOTAL) {
        const size_t count = (TOTAL - submitted) < SIM_CAP
                                 ? (TOTAL - submitted)
                                 : SIM_CAP;
        size_t wrote = 0u;
        assert(bh_audio_playback_write(&playback, chunk, count, &wrote) ==
               BH_AUDIO_OK);
        assert(wrote == count);
        size_t sent = 0u;
        assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK);
        assert(sent == count);
        size_t got = 0u;
        assert(bh_audio_sink_sim_read(&sim, sim_out, SIM_CAP, &got) ==
               BH_AUDIO_OK);
        assert(got == count);
        submitted += count;
    }
    assert(bh_audio_playback_position_frames(&playback) == TOTAL);
    assert(bh_audio_playback_position_ns(&playback) == 500000000u);
    assert(bh_audio_playback_queued_frames(&playback) == 0u);

    assert(bh_audio_playback_drain(&playback) == BH_AUDIO_OK);
    size_t sent = 0u;
    assert(bh_audio_playback_pump(&playback, &sent) == BH_AUDIO_OK);
    assert(playback.state == BH_AUDIO_PLAYBACK_END_OF_STREAM);
    assert(bh_audio_playback_position_ns(&playback) == 500000000u);
    assert(bh_audio_playback_position_frames(NULL) == 0u);
    assert(bh_audio_playback_position_ns(NULL) == 0u);
    assert(bh_audio_playback_queued_frames(NULL) == 0u);
}

int main(void) {
    test_backend_api_and_invalid_init();
    test_state_transitions();
    test_basic_playback_underrun_and_drain();
    test_partial_writes_and_ring_wrap();
    test_backpressure_and_partial_queue();
    test_pause_resume_starts_and_stops_sink();
    test_cancel_and_error_recovery();
    test_resource_exhaustion_and_capacity_one();
    test_frame_clocks_and_timestamps();
    puts("PASS: bounded PCM ring playback engine and simulated sink");
    return 0;
}
