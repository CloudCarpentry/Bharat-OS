#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bharat/stacks/media/audio/bh_pcm.h"

static void test_desc_and_sizes(void) {
    bh_pcm_desc_t d = {48000u, 2u, BH_PCM_FORMAT_S16_LE};
    assert(bh_pcm_desc_is_valid(&d));
    assert(bh_pcm_frame_bytes(d.format, d.channels) == 4u);

    d.format = BH_PCM_FORMAT_U8;
    assert(bh_pcm_desc_is_valid(&d));
    assert(bh_pcm_frame_bytes(d.format, d.channels) == 2u);
    assert(bh_pcm_frame_bytes(BH_PCM_FORMAT_U8, 1u) == 1u);
    assert(bh_pcm_frame_bytes(BH_PCM_FORMAT_S16_LE, 1u) == 2u);
    assert(bh_pcm_bytes_per_sample(BH_PCM_FORMAT_U8) == 1u);
    assert(bh_pcm_bytes_per_sample(BH_PCM_FORMAT_S16_LE) == 2u);
    assert(bh_pcm_bytes_per_sample((bh_pcm_format_t)99) == 0u);

    d = (bh_pcm_desc_t){16000u, 1u, BH_PCM_FORMAT_S16_LE};
    assert(bh_pcm_desc_is_valid(&d));
    d.sample_rate = 44100u;
    d.channels = 2u;
    assert(bh_pcm_desc_is_valid(&d));

    assert(!bh_pcm_desc_is_valid(NULL));
    d.sample_rate = 7999u;
    assert(!bh_pcm_desc_is_valid(&d));
    d.sample_rate = 192001u;
    assert(!bh_pcm_desc_is_valid(&d));
    d.sample_rate = 0u;
    assert(!bh_pcm_desc_is_valid(&d));
    d.sample_rate = 48000u;
    d.channels = 0u;
    assert(!bh_pcm_desc_is_valid(&d));
    d.channels = 3u;
    assert(!bh_pcm_desc_is_valid(&d));
    d.channels = 1u;
    d.format = (bh_pcm_format_t)7;
    assert(!bh_pcm_desc_is_valid(&d));
}

static void test_saturating_arithmetic(void) {
    assert(bh_pcm_saturate_s16(0) == 0);
    assert(bh_pcm_saturate_s16(32767) == 32767);
    assert(bh_pcm_saturate_s16(32768) == 32767);
    assert(bh_pcm_saturate_s16(-32768) == -32768);
    assert(bh_pcm_saturate_s16(-32769) == -32768);
    assert(bh_pcm_saturate_s16(INT32_MAX) == 32767);
    assert(bh_pcm_saturate_s16(INT32_MIN) == -32768);
    assert(bh_pcm_saturate_s32(INT64_MAX) == INT32_MAX);
    assert(bh_pcm_saturate_s32(INT64_MIN) == INT32_MIN);
    assert(bh_pcm_add_saturating_s16(30000, 10000) == 32767);
    assert(bh_pcm_add_saturating_s16(-30000, -10000) == -32768);
    assert(bh_pcm_add_saturating_s16(1000, -2000) == -1000);
}

static void test_convert_u8_and_s16(void) {
    /* 8-bit unsigned ramp, expected values computed independently. */
    static const uint8_t u8_src[5] = {0u, 64u, 128u, 192u, 255u};
    static const int16_t u8_expected[5] = {-32768, -16384, 0, 16384, 32512};
    int16_t out[5];
    bh_pcm_desc_t desc = {16000u, 1u, BH_PCM_FORMAT_U8};
    size_t frames = 99u;
    assert(bh_pcm_convert_to_s16(u8_src, sizeof(u8_src), &desc, out, 5u,
                                 &frames) == BH_AUDIO_OK);
    assert(frames == 5u);
    assert(memcmp(out, u8_expected, sizeof(out)) == 0);

    /* Unaligned source bytes must be safe. */
    uint8_t misaligned[6];
    memcpy(misaligned + 1, u8_src, 5u);
    assert(bh_pcm_convert_to_s16(misaligned + 1, 5u, &desc, out, 5u,
                                 &frames) == BH_AUDIO_OK);
    assert(frames == 5u && out[2] == 0);

    /* 16-bit little-endian impulse/silence/ramp. */
    static const uint8_t s16_src[8] = {0x00u, 0x00u, 0xFFu, 0x7Fu,
                                       0x00u, 0x80u, 0x18u, 0xFCu};
    static const int16_t s16_expected[4] = {0, 32767, -32768, -1000};
    desc = (bh_pcm_desc_t){48000u, 1u, BH_PCM_FORMAT_S16_LE};
    assert(bh_pcm_convert_to_s16(s16_src, sizeof(s16_src), &desc, out, 4u,
                                 &frames) == BH_AUDIO_OK);
    assert(frames == 4u);
    assert(memcmp(out, s16_expected, sizeof(s16_expected)) == 0);

    /* Frame alignment error rejects instead of truncating samples. */
    assert(bh_pcm_convert_to_s16(s16_src, 7u, &desc, out, 4u, &frames) ==
           BH_AUDIO_ERR_INVALID_FORMAT);
    assert(frames == 0u);
    assert(bh_pcm_convert_to_s16(s16_src, 8u, &desc, out, 3u, &frames) ==
           BH_AUDIO_ERR_CAPACITY);
    assert(frames == 0u);
    assert(bh_pcm_convert_to_s16(NULL, 0u, &desc, out, 4u, &frames) ==
           BH_AUDIO_OK);
    assert(frames == 0u);

    /* S16 -> U8 mapping: floor((sample + 32768) / 256). */
    static const int16_t s16_in[5] = {-32768, -256, 0, 256, 32767};
    static const uint8_t u8_expected_out[5] = {0u, 127u, 128u, 129u, 255u};
    uint8_t u8_out[5];
    desc = (bh_pcm_desc_t){48000u, 1u, BH_PCM_FORMAT_U8};
    size_t bytes = 0u;
    assert(bh_pcm_convert_from_s16(s16_in, 5u, &desc, u8_out, sizeof(u8_out),
                                   &bytes) == BH_AUDIO_OK);
    assert(bytes == 5u);
    assert(memcmp(u8_out, u8_expected_out, sizeof(u8_out)) == 0);

    /* S16 -> S16 stereo byte layout. */
    static const int16_t stereo_in[4] = {0x1234, -2, 32767, -32768};
    static const uint8_t stereo_expected[8] = {0x34u, 0x12u, 0xFEu, 0xFFu,
                                              0xFFu, 0x7Fu, 0x00u, 0x80u};
    uint8_t stereo_out[8];
    desc = (bh_pcm_desc_t){44100u, 2u, BH_PCM_FORMAT_S16_LE};
    assert(bh_pcm_convert_from_s16(stereo_in, 2u, &desc, stereo_out,
                                   sizeof(stereo_out), &bytes) == BH_AUDIO_OK);
    assert(bytes == 8u);
    assert(memcmp(stereo_out, stereo_expected, sizeof(stereo_out)) == 0);
    assert(bh_pcm_convert_from_s16(stereo_in, 2u, &desc, stereo_out, 7u,
                                   &bytes) == BH_AUDIO_ERR_CAPACITY);
    assert(bytes == 0u);
}

static void test_mono_stereo(void) {
    static const int16_t mono[3] = {100, -200, 32767};
    int16_t stereo[6];
    size_t frames = 0u;
    assert(bh_pcm_mono_to_stereo(mono, 3u, stereo, 6u, &frames) ==
           BH_AUDIO_OK);
    assert(frames == 3u);
    static const int16_t expected_stereo[6] = {100, 100, -200, -200, 32767,
                                               32767};
    assert(memcmp(stereo, expected_stereo, sizeof(stereo)) == 0);
    assert(bh_pcm_mono_to_stereo(mono, 3u, stereo, 5u, &frames) ==
           BH_AUDIO_ERR_CAPACITY);
    assert(frames == 0u);

    static const int16_t stereo_in[8] = {100, 200, 101, 100, -101, -100,
                                         -32768, -32768};
    static const int16_t expected_mono[4] = {150, 100, -100, -32768};
    int16_t mono_out[4];
    assert(bh_pcm_stereo_to_mono(stereo_in, 4u, mono_out, 4u, &frames) ==
           BH_AUDIO_OK);
    assert(frames == 4u);
    assert(memcmp(mono_out, expected_mono, sizeof(mono_out)) == 0);

    static const int16_t peak[4] = {32767, 32767, 0, 0};
    assert(bh_pcm_stereo_to_mono(peak, 2u, mono_out, 2u, &frames) ==
           BH_AUDIO_OK);
    assert(mono_out[0] == 32767 && mono_out[1] == 0);
}

static void test_volume_and_mute(void) {
    static const int16_t input[5] = {0, 1000, -1000, 32767, -32768};
    int16_t work[5];
    memcpy(work, input, sizeof(work));
    assert(bh_pcm_apply_volume(work, 5u, BH_PCM_VOLUME_Q16_ONE) ==
           BH_AUDIO_OK);
    assert(memcmp(work, input, sizeof(work)) == 0);

    memcpy(work, input, sizeof(work));
    assert(bh_pcm_apply_volume(work, 5u, BH_PCM_VOLUME_Q16_ONE / 2u) ==
           BH_AUDIO_OK);
    static const int16_t half_expected[5] = {0, 500, -500, 16383, -16384};
    assert(memcmp(work, half_expected, sizeof(work)) == 0);

    memcpy(work, input, sizeof(work));
    assert(bh_pcm_apply_volume(work, 5u, BH_PCM_VOLUME_Q16_ONE * 2u) ==
           BH_AUDIO_OK);
    static const int16_t double_expected[5] = {0, 2000, -2000, 32767,
                                               -32768};
    assert(memcmp(work, double_expected, sizeof(work)) == 0);

    memcpy(work, input, sizeof(work));
    assert(bh_pcm_apply_volume(work, 5u, 0u) == BH_AUDIO_OK);
    for (size_t i = 0u; i < 5u; ++i) {
        assert(work[i] == 0);
    }

    memcpy(work, input, sizeof(work));
    bh_pcm_mute(work, 5u);
    for (size_t i = 0u; i < 5u; ++i) {
        assert(work[i] == 0);
    }
    assert(bh_pcm_apply_volume(work, 5u, BH_PCM_VOLUME_Q16_MAX + 1u) ==
           BH_AUDIO_ERR_INVALID_ARGUMENT);
    assert(bh_pcm_apply_volume(NULL, 1u, BH_PCM_VOLUME_Q16_ONE) ==
           BH_AUDIO_ERR_INVALID_ARGUMENT);
    assert(bh_pcm_apply_volume(NULL, 0u, BH_PCM_VOLUME_Q16_ONE) ==
           BH_AUDIO_OK);
}

#if BH_AUDIO_ENABLE_MIX
static void test_mixing(void) {
    static const int16_t a[6] = {100, -100, 200, -200, 300, -300};
    static const int16_t b[6] = {50, 50, -100, -100, 1000, 1000};
    static const int16_t c[6] = {32000, -32000, 32000, -32000, 32000, -32000};
    bh_pcm_mix_source_t sources[3] = {
        {a, 3u, 2u, BH_PCM_VOLUME_Q16_ONE, false},
        {b, 3u, 2u, BH_PCM_VOLUME_Q16_ONE / 2u, false},
        {c, 3u, 2u, BH_PCM_VOLUME_Q16_ONE, true},
    };
    bh_pcm_mix_config_t config = {2u, 3u};
    int16_t out[6];
    size_t frames = 0u;
    assert(bh_pcm_mix(out, 3u, &config, sources, 3u, &frames) == BH_AUDIO_OK);
    assert(frames == 3u);
    static const int16_t expected[6] = {125, -75, 150, -250, 800, 200};
    assert(memcmp(out, expected, sizeof(out)) == 0);

    /* Saturation on the high and low sides. */
    static const int16_t loud[2] = {32767, -32768};
    bh_pcm_mix_source_t clip_src[2] = {
        {loud, 1u, 2u, BH_PCM_VOLUME_Q16_ONE, false},
        {loud, 1u, 2u, BH_PCM_VOLUME_Q16_ONE, false},
    };
    config.max_streams = 2u;
    assert(bh_pcm_mix(out, 1u, &config, clip_src, 2u, &frames) == BH_AUDIO_OK);
    assert(frames == 1u);
    assert(out[0] == 32767 && out[1] == -32768);

    /* Shorter sources are zero-padded to the longest stream. */
    static const int16_t short_src[2] = {400, -400};
    bh_pcm_mix_source_t pad_src[2] = {
        {short_src, 1u, 2u, BH_PCM_VOLUME_Q16_ONE, false},
        {a, 3u, 2u, BH_PCM_VOLUME_Q16_ONE, false},
    };
    config.max_streams = 0u;
    assert(bh_pcm_mix(out, 3u, &config, pad_src, 2u, &frames) == BH_AUDIO_OK);
    assert(frames == 3u);
    static const int16_t pad_expected[6] = {500, -500, 200, -200, 300, -300};
    assert(memcmp(out, pad_expected, sizeof(out)) == 0);

    /* Configured stream limit and channel mismatch reject the whole mix. */
    config.max_streams = 2u;
    assert(bh_pcm_mix(out, 3u, &config, sources, 3u, &frames) ==
           BH_AUDIO_ERR_CAPACITY);
    assert(frames == 0u);
    bh_pcm_mix_source_t wrong_ch = {a, 3u, 1u, BH_PCM_VOLUME_Q16_ONE, false};
    config.max_streams = 1u;
    assert(bh_pcm_mix(out, 3u, &config, &wrong_ch, 1u, &frames) ==
           BH_AUDIO_ERR_INVALID_FORMAT);
    assert(frames == 0u);

    /* Capacity and empty source list. */
    config.max_streams = 3u;
    assert(bh_pcm_mix(out, 2u, &config, sources, 1u, &frames) ==
           BH_AUDIO_ERR_CAPACITY);
    assert(bh_pcm_mix(out, 3u, &config, NULL, 0u, &frames) == BH_AUDIO_OK);
    assert(frames == 0u);
    assert(bh_pcm_mix(NULL, 3u, &config, sources, 1u, &frames) ==
           BH_AUDIO_ERR_INVALID_ARGUMENT);
}
#endif

#if BH_AUDIO_ENABLE_RESAMPLE
static void test_resample(void) {
    static const int16_t ramp[4] = {0, 1000, 2000, 3000};
    int16_t out[16];
    size_t frames = 0u;
    assert(bh_pcm_resample_output_frames(4u, 8000u, 16000u) == 8u);
    assert(bh_pcm_resample_output_frames(4u, 16000u, 8000u) == 2u);
    assert(bh_pcm_resample_output_frames(0u, 8000u, 16000u) == 0u);
    assert(bh_pcm_resample_output_frames(4u, 0u, 8000u) == 0u);

    assert(bh_pcm_resample_linear(ramp, 4u, 1u, 8000u, out, 16u, 16000u,
                                  &frames) == BH_AUDIO_OK);
    assert(frames == 8u);
    static const int16_t up_expected[8] = {0, 500, 1000, 1500,
                                           2000, 2500, 3000, 3000};
    assert(memcmp(out, up_expected, sizeof(up_expected)) == 0);

    assert(bh_pcm_resample_linear(ramp, 4u, 1u, 16000u, out, 16u, 8000u,
                                  &frames) == BH_AUDIO_OK);
    assert(frames == 2u);
    assert(out[0] == 0 && out[1] == 2000);

    static const int16_t stereo[4] = {0, 0, 1000, -1000};
    assert(bh_pcm_resample_linear(stereo, 2u, 2u, 8000u, out, 16u, 16000u,
                                  &frames) == BH_AUDIO_OK);
    assert(frames == 4u);
    static const int16_t stereo_expected[8] = {0, 0, 500, -500,
                                              1000, -1000, 1000, -1000};
    assert(memcmp(out, stereo_expected, sizeof(stereo_expected)) == 0);

    assert(bh_pcm_resample_linear(ramp, 4u, 1u, 8000u, out, 7u, 16000u,
                                  &frames) == BH_AUDIO_ERR_CAPACITY);
    assert(bh_pcm_resample_linear(ramp, 4u, 1u, 8000u, out, 16u, 16000u,
                                  &frames) == BH_AUDIO_OK);
}
#endif

int main(void) {
    test_desc_and_sizes();
    test_saturating_arithmetic();
    test_convert_u8_and_s16();
    test_mono_stereo();
    test_volume_and_mute();
#if BH_AUDIO_ENABLE_MIX
    test_mixing();
#endif
#if BH_AUDIO_ENABLE_RESAMPLE
    test_resample();
#endif
    puts("PASS: portable PCM processing (convert, volume, mute, mix, resample)");
    return 0;
}
