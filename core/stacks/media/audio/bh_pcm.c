#include "bharat/stacks/media/audio/bh_pcm.h"

/* Local byte copy helpers keep this file independent of a C library. */
static void bh_pcm_memzero(void *dst, size_t size) {
    uint8_t *bytes = (uint8_t *)dst;
    for (size_t i = 0u; i < size; ++i) {
        bytes[i] = 0u;
    }
}

static uint16_t bh_pcm_read_le16(const uint8_t *data) {
    return (uint16_t)((uint16_t)data[0] | ((uint16_t)data[1] << 8));
}

static void bh_pcm_write_le16(uint8_t *data, uint16_t value) {
    data[0] = (uint8_t)(value & 0xFFu);
    data[1] = (uint8_t)((value >> 8) & 0xFFu);
}

bool bh_pcm_desc_is_valid(const bh_pcm_desc_t *desc) {
    if (desc == NULL) {
        return false;
    }
    if (desc->channels != 1u && desc->channels != 2u) {
        return false;
    }
    if (desc->sample_rate < BH_AUDIO_MIN_SAMPLE_RATE ||
        desc->sample_rate > BH_AUDIO_MAX_SAMPLE_RATE) {
        return false;
    }
    if (desc->format != BH_PCM_FORMAT_U8 &&
        desc->format != BH_PCM_FORMAT_S16_LE) {
        return false;
    }
    return true;
}

size_t bh_pcm_bytes_per_sample(bh_pcm_format_t format) {
    switch (format) {
    case BH_PCM_FORMAT_U8:
        return 1u;
    case BH_PCM_FORMAT_S16_LE:
        return 2u;
    default:
        return 0u;
    }
}

size_t bh_pcm_frame_bytes(bh_pcm_format_t format, uint8_t channels) {
    size_t sample_bytes = bh_pcm_bytes_per_sample(format);
    if (sample_bytes == 0u || channels == 0u) {
        return 0u;
    }
    return sample_bytes * (size_t)channels;
}

int16_t bh_pcm_saturate_s16(int32_t value) {
    if (value > INT16_MAX) {
        return INT16_MAX;
    }
    if (value < INT16_MIN) {
        return INT16_MIN;
    }
    return (int16_t)value;
}

int32_t bh_pcm_saturate_s32(int64_t value) {
    if (value > INT32_MAX) {
        return INT32_MAX;
    }
    if (value < INT32_MIN) {
        return INT32_MIN;
    }
    return (int32_t)value;
}

int16_t bh_pcm_add_saturating_s16(int16_t a, int16_t b) {
    return bh_pcm_saturate_s16((int32_t)a + (int32_t)b);
}

bh_audio_status_t bh_pcm_convert_to_s16(const void *src, size_t src_bytes,
                                        const bh_pcm_desc_t *src_desc,
                                        int16_t *dst,
                                        size_t dst_capacity_frames,
                                        size_t *out_frames) {
    if (out_frames == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    *out_frames = 0u;
    if (src_desc == NULL || (src == NULL && src_bytes > 0u) ||
        dst == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (!bh_pcm_desc_is_valid(src_desc)) {
        return BH_AUDIO_ERR_INVALID_FORMAT;
    }
    const size_t frame_bytes =
        bh_pcm_frame_bytes(src_desc->format, src_desc->channels);
    if (frame_bytes == 0u || (src_bytes % frame_bytes) != 0u) {
        return BH_AUDIO_ERR_INVALID_FORMAT;
    }
    const size_t frames = src_bytes / frame_bytes;
    if (frames > dst_capacity_frames) {
        return BH_AUDIO_ERR_CAPACITY;
    }
    const uint8_t *bytes = (const uint8_t *)src;
    const size_t sample_count = frames * (size_t)src_desc->channels;
    if (src_desc->format == BH_PCM_FORMAT_U8) {
        for (size_t i = 0u; i < sample_count; ++i) {
            dst[i] = (int16_t)(((int32_t)bytes[i] - 128) * 256);
        }
    } else {
        for (size_t i = 0u; i < sample_count; ++i) {
            dst[i] = (int16_t)bh_pcm_read_le16(bytes + (i * 2u));
        }
    }
    *out_frames = frames;
    return BH_AUDIO_OK;
}

bh_audio_status_t bh_pcm_convert_from_s16(const int16_t *src,
                                          size_t src_frames,
                                          const bh_pcm_desc_t *dst_desc,
                                          void *dst,
                                          size_t dst_capacity_bytes,
                                          size_t *out_bytes) {
    if (out_bytes == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    *out_bytes = 0u;
    if (dst_desc == NULL || src == NULL || (dst == NULL && src_frames > 0u)) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (!bh_pcm_desc_is_valid(dst_desc)) {
        return BH_AUDIO_ERR_INVALID_FORMAT;
    }
    const size_t frame_bytes =
        bh_pcm_frame_bytes(dst_desc->format, dst_desc->channels);
    if (frame_bytes == 0u || src_frames > (((size_t)-1) / frame_bytes)) {
        return BH_AUDIO_ERR_OVERFLOW;
    }
    const size_t required = src_frames * frame_bytes;
    if (required > dst_capacity_bytes) {
        return BH_AUDIO_ERR_CAPACITY;
    }
    uint8_t *bytes = (uint8_t *)dst;
    const size_t sample_count = src_frames * (size_t)dst_desc->channels;
    if (dst_desc->format == BH_PCM_FORMAT_U8) {
        for (size_t i = 0u; i < sample_count; ++i) {
            const int32_t shifted = (int32_t)src[i] + 32768;
            bytes[i] = (uint8_t)((shifted >> 8) & 0xFF);
        }
    } else {
        for (size_t i = 0u; i < sample_count; ++i) {
            bh_pcm_write_le16(bytes + (i * 2u), (uint16_t)src[i]);
        }
    }
    *out_bytes = required;
    return BH_AUDIO_OK;
}

bh_audio_status_t bh_pcm_mono_to_stereo(const int16_t *src, size_t src_frames,
                                        int16_t *dst,
                                        size_t dst_capacity_frames,
                                        size_t *out_frames) {
    if (out_frames == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    *out_frames = 0u;
    if (src == NULL || dst == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (src_frames > (((size_t)-1) / 2u) ||
        (src_frames * 2u) > dst_capacity_frames) {
        return BH_AUDIO_ERR_CAPACITY;
    }
    for (size_t i = 0u; i < src_frames; ++i) {
        dst[i * 2u] = src[i];
        dst[i * 2u + 1u] = src[i];
    }
    *out_frames = src_frames;
    return BH_AUDIO_OK;
}

bh_audio_status_t bh_pcm_stereo_to_mono(const int16_t *src, size_t src_frames,
                                        int16_t *dst,
                                        size_t dst_capacity_frames,
                                        size_t *out_frames) {
    if (out_frames == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    *out_frames = 0u;
    if (src == NULL || dst == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (src_frames > dst_capacity_frames) {
        return BH_AUDIO_ERR_CAPACITY;
    }
    for (size_t i = 0u; i < src_frames; ++i) {
        const int32_t sum = (int32_t)src[i * 2u] + (int32_t)src[i * 2u + 1u];
        dst[i] = (int16_t)(sum / 2);
    }
    *out_frames = src_frames;
    return BH_AUDIO_OK;
}

bh_audio_status_t bh_pcm_apply_volume(int16_t *samples, size_t sample_count,
                                      uint32_t volume_q16) {
    if (samples == NULL && sample_count > 0u) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (volume_q16 > BH_PCM_VOLUME_Q16_MAX) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (sample_count == 0u) {
        return BH_AUDIO_OK;
    }
    for (size_t i = 0u; i < sample_count; ++i) {
        const int64_t scaled =
            ((int64_t)samples[i] * (int64_t)volume_q16) /
            (int64_t)BH_PCM_VOLUME_Q16_ONE;
        samples[i] = bh_pcm_saturate_s16(bh_pcm_saturate_s32(scaled));
    }
    return BH_AUDIO_OK;
}

void bh_pcm_mute(int16_t *samples, size_t sample_count) {
    if (samples == NULL) {
        return;
    }
    for (size_t i = 0u; i < sample_count; ++i) {
        samples[i] = 0;
    }
}

#if BH_AUDIO_ENABLE_MIX
static int16_t bh_pcm_scale_sample(int16_t sample, uint32_t volume_q16) {
    if (volume_q16 == 0u) {
        return 0;
    }
    if (volume_q16 == BH_PCM_VOLUME_Q16_ONE) {
        return sample;
    }
    const int64_t scaled =
        ((int64_t)sample * (int64_t)volume_q16) /
        (int64_t)BH_PCM_VOLUME_Q16_ONE;
    return bh_pcm_saturate_s16(bh_pcm_saturate_s32(scaled));
}

bh_audio_status_t bh_pcm_mix(int16_t *dst, size_t dst_capacity_frames,
                             const bh_pcm_mix_config_t *config,
                             const bh_pcm_mix_source_t *sources,
                             size_t source_count, size_t *out_frames) {
    if (out_frames == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    *out_frames = 0u;
    if (dst == NULL && dst_capacity_frames > 0u) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (config == NULL || (sources == NULL && source_count > 0u)) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (config->channels != 1u && config->channels != 2u) {
        return BH_AUDIO_ERR_INVALID_FORMAT;
    }
    const size_t limit =
        config->max_streams == 0u ? (size_t)BH_PCM_MIX_MAX_STREAMS
                                  : config->max_streams;
    if (limit > (size_t)BH_PCM_MIX_MAX_STREAMS) {
        return BH_AUDIO_ERR_CAPACITY;
    }
    if (source_count > limit) {
        return BH_AUDIO_ERR_CAPACITY;
    }
    if (source_count == 0u) {
        return BH_AUDIO_OK;
    }

    size_t frames = 0u;
    for (size_t s = 0u; s < source_count; ++s) {
        const bh_pcm_mix_source_t *src = &sources[s];
        if (src->channels != config->channels) {
            return BH_AUDIO_ERR_INVALID_FORMAT;
        }
        if (src->volume_q16 > BH_PCM_VOLUME_Q16_MAX) {
            return BH_AUDIO_ERR_INVALID_ARGUMENT;
        }
        if (src->frame_count > 0u && src->samples == NULL) {
            return BH_AUDIO_ERR_INVALID_ARGUMENT;
        }
        if (src->frame_count > frames) {
            frames = src->frame_count;
        }
    }
    if (frames > dst_capacity_frames) {
        return BH_AUDIO_ERR_CAPACITY;
    }
    if (dst == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }

    const size_t channels = (size_t)config->channels;
    bh_pcm_memzero(dst, frames * channels * sizeof(int16_t));
    for (size_t frame = 0u; frame < frames; ++frame) {
        for (size_t ch = 0u; ch < channels; ++ch) {
            int64_t sum = 0;
            for (size_t s = 0u; s < source_count; ++s) {
                const bh_pcm_mix_source_t *src = &sources[s];
                if (src->muted || frame >= src->frame_count) {
                    continue;
                }
                const int16_t sample = src->samples[frame * channels + ch];
                sum += (int64_t)bh_pcm_scale_sample(sample, src->volume_q16);
            }
            dst[frame * channels + ch] =
                bh_pcm_saturate_s16(bh_pcm_saturate_s32(sum));
        }
    }
    *out_frames = frames;
    return BH_AUDIO_OK;
}
#endif /* BH_AUDIO_ENABLE_MIX */

#if BH_AUDIO_ENABLE_RESAMPLE
static bool bh_pcm_rate_is_valid(uint32_t rate) {
    return rate >= BH_AUDIO_MIN_SAMPLE_RATE &&
           rate <= BH_AUDIO_MAX_SAMPLE_RATE;
}

size_t bh_pcm_resample_output_frames(size_t src_frames, uint32_t src_rate,
                                     uint32_t dst_rate) {
    if (src_frames == 0u || !bh_pcm_rate_is_valid(src_rate) ||
        !bh_pcm_rate_is_valid(dst_rate)) {
        return 0u;
    }
    const uint64_t numerator =
        (uint64_t)src_frames * (uint64_t)dst_rate + (uint64_t)src_rate - 1u;
    const uint64_t frames = numerator / (uint64_t)src_rate;
    if (frames > (uint64_t)(size_t)-1) {
        return 0u;
    }
    return (size_t)frames;
}

bh_audio_status_t bh_pcm_resample_linear(const int16_t *src,
                                         size_t src_frames, uint8_t channels,
                                         uint32_t src_rate, int16_t *dst,
                                         size_t dst_capacity_frames,
                                         uint32_t dst_rate,
                                         size_t *out_frames) {
    if (out_frames == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    *out_frames = 0u;
    if (channels != 1u && channels != 2u) {
        return BH_AUDIO_ERR_INVALID_FORMAT;
    }
    if (!bh_pcm_rate_is_valid(src_rate) || !bh_pcm_rate_is_valid(dst_rate)) {
        return BH_AUDIO_ERR_INVALID_FORMAT;
    }
    if (src == NULL || dst == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (src_frames == 0u) {
        return BH_AUDIO_OK;
    }
    const uint64_t out64 =
        ((uint64_t)src_frames * (uint64_t)dst_rate + (uint64_t)src_rate - 1u) /
        (uint64_t)src_rate;
    if (out64 > (uint64_t)(size_t)-1) {
        return BH_AUDIO_ERR_OVERFLOW;
    }
    const size_t out_count = (size_t)out64;
    if (out_count > dst_capacity_frames) {
        return BH_AUDIO_ERR_CAPACITY;
    }
    const uint64_t step =
        ((uint64_t)src_rate << 16) / (uint64_t)dst_rate;
    uint64_t phase = 0u;
    const size_t ch_count = (size_t)channels;
    for (size_t out = 0u; out < out_count; ++out) {
        size_t index = (size_t)(phase >> 16);
        const uint32_t frac = (uint32_t)(phase & 0xFFFFu);
        if (index >= src_frames - 1u) {
            for (size_t c = 0u; c < ch_count; ++c) {
                dst[out * ch_count + c] =
                    src[(src_frames - 1u) * ch_count + c];
            }
        } else {
            const int16_t *a = src + index * ch_count;
            const int16_t *b = src + (index + 1u) * ch_count;
            for (size_t c = 0u; c < ch_count; ++c) {
                const int32_t diff = (int32_t)b[c] - (int32_t)a[c];
                const int64_t delta =
                    ((int64_t)diff * (int64_t)frac) / 65536;
                dst[out * ch_count + c] =
                    bh_pcm_saturate_s16((int32_t)a[c] + (int32_t)delta);
            }
        }
        phase += step;
    }
    *out_frames = out_count;
    return BH_AUDIO_OK;
}
#endif /* BH_AUDIO_ENABLE_RESAMPLE */
