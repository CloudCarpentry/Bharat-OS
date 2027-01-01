#define _POSIX_C_SOURCE 200809L

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "bharat/stacks/media/audio/bh_audio_playback.h"
#include "bharat/stacks/media/audio/bh_pcm.h"
#include "bharat/stacks/media/audio/bh_wav.h"

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) +
           (uint64_t)ts.tv_nsec;
}

static double mbytes_per_second(size_t bytes, uint64_t elapsed_ns) {
    if (elapsed_ns == 0u) {
        return 0.0;
    }
    return ((double)bytes * 1e9) / ((double)elapsed_ns * (1024.0 * 1024.0));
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

static size_t build_wav(uint8_t *out, const uint8_t *data, uint32_t size) {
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
    size_t off = 12u;
    memcpy(out + off, "fmt ", 4u);
    put_le32(out + off + 4u, 16u);
    off += 8u;
    memcpy(out + off, fmt, 16u);
    off += 16u;
    memcpy(out + off, "data", 4u);
    put_le32(out + off + 4u, size);
    off += 8u;
    memcpy(out + off, data, size);
    off += size;
    put_le32(out + 4u, (uint32_t)(off - 8u));
    return off;
}

int main(void) {
    enum { FRAMES = 48000 };
    static int16_t a[FRAMES * 2];
    static int16_t b[FRAMES * 2];
    static int16_t out[FRAMES * 2];
    for (size_t i = 0u; i < FRAMES * 2u; ++i) {
        a[i] = (int16_t)((int32_t)(i % 1000u) - 500);
        b[i] = (int16_t)(500 - (int32_t)(i % 1000u));
    }

    uint64_t t0 = now_ns();
    for (uint32_t i = 0u; i < 20u; ++i) {
        memcpy(out, a, sizeof(a));
        bh_pcm_apply_volume(out, FRAMES * 2u, BH_PCM_VOLUME_Q16_ONE / 2u);
    }
    uint64_t t1 = now_ns();
    printf("volume: %.1f MiB/s (20 x %u stereo frames, %llu ns)\n",
           mbytes_per_second(sizeof(a) * 20u, t1 - t0), FRAMES,
           (unsigned long long)(t1 - t0));

    static uint8_t u8[FRAMES * 2];
    for (size_t i = 0u; i < sizeof(u8); ++i) {
        u8[i] = (uint8_t)(i & 0xFFu);
    }
    bh_pcm_desc_t u8_desc = {48000u, 2u, BH_PCM_FORMAT_U8};
    t0 = now_ns();
    for (uint32_t i = 0u; i < 20u; ++i) {
        size_t frames = 0u;
        if (bh_pcm_convert_to_s16(u8, sizeof(u8), &u8_desc, out, FRAMES,
                                  &frames) != BH_AUDIO_OK) {
            return 1;
        }
    }
    t1 = now_ns();
    printf("u8->s16: %.1f MiB/s (20 x %u frames, %llu ns)\n",
           mbytes_per_second(sizeof(u8) * 20u, t1 - t0), FRAMES,
           (unsigned long long)(t1 - t0));

#if BH_AUDIO_ENABLE_MIX
    bh_pcm_mix_source_t sources[4] = {
        {a, FRAMES, 2u, BH_PCM_VOLUME_Q16_ONE, false},
        {b, FRAMES, 2u, BH_PCM_VOLUME_Q16_ONE, false},
        {a, FRAMES, 2u, BH_PCM_VOLUME_Q16_ONE / 2u, false},
        {b, FRAMES, 2u, BH_PCM_VOLUME_Q16_ONE / 4u, false},
    };
    bh_pcm_mix_config_t mix_cfg = {2u, 4u};
    t0 = now_ns();
    for (uint32_t i = 0u; i < 10u; ++i) {
        size_t mixed = 0u;
        if (bh_pcm_mix(out, FRAMES, &mix_cfg, sources, 4u, &mixed) !=
            BH_AUDIO_OK) {
            return 1;
        }
    }
    t1 = now_ns();
    printf("mix(4 streams): %.1f MiB/s output (10 x %u stereo frames, "
           "%llu ns)\n",
           mbytes_per_second(sizeof(out) * 10u, t1 - t0), FRAMES,
           (unsigned long long)(t1 - t0));
#endif

    static uint8_t wav[64u + FRAMES * 4u];
    static uint8_t wav_data[FRAMES * 4u];
    for (size_t i = 0u; i < sizeof(wav_data); ++i) {
        wav_data[i] = (uint8_t)(i * 7u);
    }
    const size_t wav_size = build_wav(wav, wav_data, sizeof(wav_data));
    bh_wav_decoder_t decoder;
    t0 = now_ns();
    size_t total_frames = 0u;
    for (uint32_t i = 0u; i < 20u; ++i) {
        if (bh_wav_decoder_init(&decoder) != BH_AUDIO_OK) {
            return 1;
        }
        size_t pos = 0u;
        while (pos < wav_size) {
            size_t chunk = wav_size - pos;
            if (chunk > 4096u) {
                chunk = 4096u;
            }
            const size_t cap = (FRAMES * 2u) - (total_frames % (FRAMES * 2u));
            size_t consumed = 0u;
            size_t produced = 0u;
            const bh_audio_status_t status = bh_wav_decoder_write(
                &decoder, wav + pos, chunk, &consumed, out,
                cap > 4096u ? 4096u : cap, &produced,
                pos + chunk == wav_size);
            if (status != BH_AUDIO_OK && status != BH_AUDIO_ERR_EOF) {
                return 1;
            }
            pos += consumed;
            total_frames += produced;
            if (consumed == 0u && produced == 0u) {
                break;
            }
        }
    }
    t1 = now_ns();
    printf("wav decode: %.1f MiB/s input (20 x %zu bytes, %llu ns, "
           "%zu frames)\n",
           mbytes_per_second(wav_size * 20u, t1 - t0), wav_size,
           (unsigned long long)(t1 - t0), total_frames);

    printf("struct sizes: wav_decoder=%zu playback=%zu sink_sim=%zu\n",
           sizeof(bh_wav_decoder_t), sizeof(bh_audio_playback_t),
           sizeof(bh_audio_sink_sim_t));
    puts("bench: audio processing measurements complete");
    return 0;
}
