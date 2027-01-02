#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bharat/stacks/media/audio/bh_audio_playback.h"
#include "bharat/stacks/media/audio/bh_wav.h"

static uint32_t rng_next(uint32_t *state) {
    *state = (*state * UINT32_C(1664525)) + UINT32_C(1013904223);
    return *state;
}

static void put_le16(uint8_t *out, uint16_t value) {
    out[0] = (uint8_t)(value & 0xFFu);
    out[1] = (uint8_t)((value >> 8) & 0xFFu);
}

static void put_le32(uint8_t *out, uint32_t value) {
    out[0] = (uint8_t)(value & 0xFFu);
    out[1] = (uint8_t)((value >> 8) & 0xFFu);
    out[2] = (uint8_t)((value >> 16) & 0xFFu);
    out[3] = (uint8_t)((value >> 24) & 0xFFu);
}

static size_t append_chunk(uint8_t *out, size_t offset, const char id[4],
                           const uint8_t *body, uint32_t size) {
    memcpy(out + offset, id, 4u);
    put_le32(out + offset + 4u, size);
    offset += 8u;
    if (size > 0u) {
        memcpy(out + offset, body, size);
    }
    offset += size;
    if ((size & 1u) != 0u) {
        out[offset++] = 0u;
    }
    return offset;
}

static size_t build_valid_wav(uint8_t *out) {
    memcpy(out, "RIFF", 4u);
    put_le32(out + 4u, 0u);
    memcpy(out + 8u, "WAVE", 4u);
    uint8_t fmt[16];
    put_le16(fmt + 0u, 1u);
    put_le16(fmt + 2u, 2u);
    put_le32(fmt + 4u, 48000u);
    put_le32(fmt + 8u, 48000u * 4u);
    put_le16(fmt + 12u, 4u);
    put_le16(fmt + 14u, 16u);
    size_t offset = append_chunk(out, 12u, "fmt ", fmt, 16u);
    uint8_t data[16];
    for (size_t i = 0u; i < sizeof(data); ++i) {
        data[i] = (uint8_t)(i * 17u + 3u);
    }
    offset = append_chunk(out, offset, "data", data, (uint32_t)sizeof(data));
    put_le32(out + 4u, (uint32_t)(offset - 8u));
    return offset;
}

static uint32_t random_interesting_u32(uint32_t *state) {
    static const uint32_t values[] = {0u,   1u,    2u,         3u,
                                      4u,   7u,    8u,         12u,
                                      16u,  24u,   0x7FFFFFFFu, 0x80000000u,
                                      0xFFFFFFF0u, 0xFFFFFFFFu};
    if ((rng_next(state) & 3u) == 0u) {
        return values[rng_next(state) %
                      (sizeof(values) / sizeof(values[0]))];
    }
    return rng_next(state);
}

static void fuzz_wav_once(uint32_t *state, uint8_t *base, size_t base_size) {
    uint8_t input[128];
    memset(input, 0, sizeof(input));
    size_t size = 0u;
    const uint32_t mode = rng_next(state) % 5u;

    if (mode == 0u) {
        size = (size_t)(rng_next(state) % sizeof(input));
        for (size_t i = 0u; i < size; ++i) {
            input[i] = (uint8_t)rng_next(state);
        }
        if ((rng_next(state) & 1u) == 0u && size >= 12u) {
            memcpy(input, "RIFF", 4u);
            memcpy(input + 8u, "WAVE", 4u);
        }
    } else if (mode == 1u) {
        size = base_size;
        memcpy(input, base, base_size);
        const uint32_t flips = 1u + (rng_next(state) % 6u);
        for (uint32_t i = 0u; i < flips; ++i) {
            input[rng_next(state) % size] = (uint8_t)rng_next(state);
        }
        if ((rng_next(state) & 1u) == 0u) {
            size = (size_t)(rng_next(state) % (base_size + 1u));
        }
    } else if (mode == 2u) {
        size = base_size;
        memcpy(input, base, base_size);
        const uint32_t fields = 1u + (rng_next(state) % 4u);
        for (uint32_t i = 0u; i < fields; ++i) {
            const size_t offset = (size_t)(rng_next(state) % (size - 3u));
            put_le32(input + offset, random_interesting_u32(state));
        }
    } else if (mode == 3u) {
        memcpy(input, "RIFF", 4u);
        put_le32(input + 4u, random_interesting_u32(state));
        memcpy(input + 8u, "WAVE", 4u);
        size = 12u;
        const uint32_t chunks = 1u + (rng_next(state) % 3u);
        for (uint32_t c = 0u; c < chunks && size + 16u <= sizeof(input); ++c) {
            static const char *const ids[4] = {"fmt ", "data", "JUNK", "LIST"};
            const char *id = ids[rng_next(state) % 4u];
            const uint32_t body = rng_next(state) % 12u;
            if (size + 8u + body > sizeof(input)) {
                break;
            }
            memcpy(input + size, id, 4u);
            put_le32(input + size + 4u, body);
            size += 8u;
            for (uint32_t i = 0u; i < body; ++i) {
                input[size++] = (uint8_t)rng_next(state);
            }
            if ((body & 1u) != 0u) {
                input[size++] = 0u;
            }
        }
    } else {
        size = base_size;
        memcpy(input, base, base_size);
        /* Insert an unknown chunk in front of fmt by rewriting the payload. */
        if (base_size + 12u <= sizeof(input)) {
            memcpy(input, "RIFF", 4u);
            put_le32(input + 4u, 0u);
            memcpy(input + 8u, "WAVE", 4u);
            size_t off = 12u;
            const uint32_t body = rng_next(state) % 6u;
            uint8_t junk[8];
            for (size_t i = 0u; i < sizeof(junk); ++i) {
                junk[i] = (uint8_t)rng_next(state);
            }
            off = append_chunk(input, off, "JUNK", junk, body);
            memcpy(input + off, base + 12u, base_size - 12u);
            off += base_size - 12u;
            put_le32(input + 4u, (uint32_t)(off - 8u));
            size = off;
        }
    }

    bh_wav_decoder_t decoder;
    assert(bh_wav_decoder_init(&decoder) == BH_AUDIO_OK);
    int16_t out_guard[12];
    for (size_t i = 0u; i < 12u; ++i) {
        out_guard[i] = (int16_t)0x5A5A;
    }
    int16_t *out = out_guard + 2;

    size_t pos = 0u;
    uint32_t steps = 0u;
    const size_t out_cap = (size_t)(rng_next(state) % 5u);
    const bool allow_zero_cap = (rng_next(state) & 7u) == 0u;
    while (pos < size && steps++ < 256u) {
        size_t chunk = 1u + (rng_next(state) % 9u);
        if (chunk > size - pos) {
            chunk = size - pos;
        }
        size_t cap = out_cap;
        if (steps == 1u && allow_zero_cap) {
            cap = 0u;
        } else if (cap == 0u && steps > 1u) {
            cap = 1u; /* keep progress after the zero-capacity probe */
        }
        const bool input_end = (pos + chunk == size);
        size_t consumed = 0u;
        size_t produced = 0u;
        const bh_audio_status_t status = bh_wav_decoder_write(
            &decoder, input + pos, chunk, &consumed, out, cap, &produced,
            input_end);
        assert(consumed <= chunk);
        assert(produced <= cap);
        assert(out_guard[0] == (int16_t)0x5A5A);
        assert(out_guard[1] == (int16_t)0x5A5A);
        assert(out_guard[10] == (int16_t)0x5A5A);
        assert(out_guard[11] == (int16_t)0x5A5A);
        if (status == BH_AUDIO_ERR_EOF) {
            assert(decoder.state == BH_WAV_STATE_DONE);
            break;
        }
        if (status != BH_AUDIO_OK) {
            assert(decoder.state == BH_WAV_STATE_ERROR);
            assert(status == decoder.last_error);
            break;
        }
        pos += consumed;
        if (consumed == 0u && produced == 0u) {
            /* Output capacity zero or malformed state that made no progress. */
            if (cap == 0u) {
                continue;
            }
            break;
        }
    }
    assert(pos <= size);
    if (decoder.state == BH_WAV_STATE_DONE && pos < size) {
        /* Decoder stops at the end of the data chunk; trailing bytes remain. */
        assert(decoder.have_fmt && decoder.have_data);
    }
}

static void test_malformed_input_stress(void) {
    uint8_t base[128];
    const size_t base_size = build_valid_wav(base);
    uint32_t state = UINT32_C(0xC0FFEE11);
    for (uint32_t i = 0u; i < 100000u; ++i) {
        fuzz_wav_once(&state, base, base_size);
    }
    printf("stress: 100000 malformed WAV iterations completed\n");
}

static void test_playback_lifecycle_stress(void) {
    uint32_t state = UINT32_C(0x5EED1234);
    uint64_t total_frames_verified = 0u;
    for (uint32_t iter = 0u; iter < 10000u; ++iter) {
        const size_t ring_cap = 1u + (rng_next(&state) % 8u);
        const size_t sim_cap = 1u + (rng_next(&state) % 4u);
        const size_t max_write = rng_next(&state) % 4u;
        const uint8_t channels = (uint8_t)(1u + (rng_next(&state) % 2u));
        int16_t ring[8 * 2];
        int16_t sim_storage[4 * 2];
        int16_t out[8 * 2];
        int16_t exp[1024 * 2];
        size_t exp_head = 0u;
        size_t exp_tail = 0u;
        int32_t next_id = 0;

        bh_audio_sink_sim_t sim;
        bh_audio_playback_t playback;
        assert(bh_audio_sink_sim_init(&sim, sim_storage, sim_cap,
                                      max_write) == BH_AUDIO_OK);
        bh_audio_playback_config_t cfg = {
            .ring_storage = ring,
            .ring_capacity_frames = ring_cap,
            .format = {48000u, channels, BH_PCM_FORMAT_S16_LE},
            .sink = bh_audio_sink_sim_sink(&sim),
        };
        assert(bh_audio_playback_init(&playback, &cfg) == BH_AUDIO_OK);

        uint64_t prev_underrun = 0u;
        uint64_t prev_errors = 0u;
        for (uint32_t op = 0u; op < 80u; ++op) {
            const uint32_t action = rng_next(&state) % 11u;
            bh_audio_status_t status = BH_AUDIO_OK;
            switch (action) {
            case 0u:
                (void)bh_audio_playback_play(&playback);
                break;
            case 1u:
                (void)bh_audio_playback_pause(&playback);
                break;
            case 2u:
                (void)bh_audio_playback_resume(&playback);
                break;
            case 3u: {
                const size_t frames = rng_next(&state) % 6u;
                int16_t product[6 * 2];
                for (size_t f = 0u; f < frames; ++f) {
                    const int16_t left =
                        (int16_t)(next_id * 13 + 7 - 1000);
                    const int16_t right = (int16_t)(-left);
                    if (channels == 1u) {
                        product[f] = left;
                    } else {
                        product[f * 2u] = left;
                        product[f * 2u + 1u] = right;
                    }
                    next_id++;
                }
                size_t wrote = 0u;
                status = bh_audio_playback_write(&playback, product, frames,
                                                 &wrote);
                assert(wrote <= frames);
                if (status == BH_AUDIO_OK) {
                    assert(exp_tail + wrote <= 1024u);
                    for (size_t f = 0u; f < wrote; ++f) {
                        for (size_t c = 0u; c < channels; ++c) {
                            exp[(exp_tail + f) * channels + c] =
                                product[f * channels + c];
                        }
                    }
                    exp_tail += wrote;
                } else {
                    assert(wrote == 0u);
                    assert(status == BH_AUDIO_ERR_AGAIN ||
                           status == BH_AUDIO_ERR_STATE);
                }
                break;
            }
            case 4u: {
                size_t sent = 0u;
                status = bh_audio_playback_pump(&playback, &sent);
                if (status == BH_AUDIO_OK ||
                    status == BH_AUDIO_ERR_UNDERRUN) {
                    assert(playback.state != BH_AUDIO_PLAYBACK_ERROR);
                    if (status == BH_AUDIO_ERR_UNDERRUN) {
                        assert(playback.state == BH_AUDIO_PLAYBACK_PLAYING);
                    }
                } else {
                    assert(playback.state == BH_AUDIO_PLAYBACK_ERROR);
                    assert(playback.last_error == status);
                }
                for (;;) {
                    size_t got = 0u;
                    assert(bh_audio_sink_sim_read(&sim, out, 8u, &got) ==
                           BH_AUDIO_OK);
                    if (got == 0u) {
                        break;
                    }
                    assert(exp_head + got <= exp_tail);
                    for (size_t f = 0u; f < got; ++f) {
                        for (size_t c = 0u; c < channels; ++c) {
                            assert(out[f * channels + c] ==
                                   exp[(exp_head + f) * channels + c]);
                        }
                    }
                    exp_head += got;
                    total_frames_verified += got;
                }
                if (playback.state == BH_AUDIO_PLAYBACK_END_OF_STREAM) {
                    assert(exp_head == exp_tail);
                }
                break;
            }
            case 5u:
                (void)bh_audio_playback_drain(&playback);
                break;
            case 6u:
                assert(bh_audio_playback_stop(&playback) == BH_AUDIO_OK);
                exp_head = 0u;
                exp_tail = 0u;
                break;
            case 7u:
                assert(bh_audio_playback_cancel(&playback) == BH_AUDIO_OK);
                exp_head = 0u;
                exp_tail = 0u;
                break;
            case 8u:
                if (playback.state == BH_AUDIO_PLAYBACK_ERROR) {
                    assert(bh_audio_playback_stop(&playback) == BH_AUDIO_OK);
                    exp_head = 0u;
                    exp_tail = 0u;
                }
                break;
            case 9u:
                assert(bh_audio_sink_sim_inject_write_error(
                           &sim, BH_AUDIO_ERR_BACKEND, 1u) == BH_AUDIO_OK);
                break;
            default: {
                /* Query and queue accounting must stay coherent. */
                assert(bh_audio_playback_queued_frames(&playback) <=
                       ring_cap);
                break;
            }
            }
            assert(playback.count <= ring_cap);
            assert(sim.count <= sim_cap);
            assert(playback.frames_presented <= playback.frames_enqueued);
            assert(playback.underrun_count >= prev_underrun);
            assert(playback.backend_error_count >= prev_errors);
            prev_underrun = playback.underrun_count;
            prev_errors = playback.backend_error_count;
            if (playback.state == BH_AUDIO_PLAYBACK_STOPPED) {
                /* Writes before play may prefill the ring. */
                assert(sim.count == 0u);
            }
            if (playback.state == BH_AUDIO_PLAYBACK_ERROR) {
                assert(playback.last_error != BH_AUDIO_OK);
            }
            assert(playback.initialized);
        }
        assert(bh_audio_playback_stop(&playback) == BH_AUDIO_OK);
        assert(playback.state == BH_AUDIO_PLAYBACK_STOPPED);
        assert(playback.count == 0u);
        assert(sim.count == 0u);
    }
    printf("stress: 10000 playback lifecycle iterations, "
           "%llu frames verified\n",
           (unsigned long long)total_frames_verified);
}

int main(void) {
    test_malformed_input_stress();
    test_playback_lifecycle_stress();
    puts("PASS: audio malformed-input and playback lifecycle stress");
    return 0;
}
