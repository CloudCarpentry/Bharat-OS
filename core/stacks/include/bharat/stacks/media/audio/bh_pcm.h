#ifndef BHARAT_STACKS_MEDIA_AUDIO_BH_PCM_H
#define BHARAT_STACKS_MEDIA_AUDIO_BH_PCM_H

#include "bharat/stacks/media/audio/bh_audio_common.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Supported PCM sample encodings. All multi-byte samples are little-endian
 * in memory and are decoded byte-wise so unaligned buffers are safe on all
 * architectures.
 */
typedef enum {
    BH_PCM_FORMAT_U8 = 0,    /* unsigned 8-bit, 0 is silence at 128 */
    BH_PCM_FORMAT_S16_LE = 1 /* signed 16-bit little-endian */
} bh_pcm_format_t;

typedef struct {
    uint32_t sample_rate; /* Hz, 8000..192000 */
    uint8_t channels;     /* 1 (mono) or 2 (stereo) */
    bh_pcm_format_t format;
} bh_pcm_desc_t;

/* Fixed-point Q16 volume: 65536 is unity gain. */
#define BH_PCM_VOLUME_Q16_ONE 65536u
#define BH_PCM_VOLUME_Q16_MAX (BH_PCM_VOLUME_Q16_ONE * 4u)

/* Hard limit for the number of simultaneously mixed streams. */
#ifndef BH_PCM_MIX_MAX_STREAMS
#define BH_PCM_MIX_MAX_STREAMS 8u
#endif

bool bh_pcm_desc_is_valid(const bh_pcm_desc_t *desc);
size_t bh_pcm_bytes_per_sample(bh_pcm_format_t format);
size_t bh_pcm_frame_bytes(bh_pcm_format_t format, uint8_t channels);

/* Saturating arithmetic helpers shared by the processing path. */
int16_t bh_pcm_saturate_s16(int32_t value);
int32_t bh_pcm_saturate_s32(int64_t value);
int16_t bh_pcm_add_saturating_s16(int16_t a, int16_t b);

/*
 * Convert a byte buffer of interleaved PCM into signed 16-bit samples.
 * src_bytes must be a multiple of the source frame size.
 */
bh_audio_status_t bh_pcm_convert_to_s16(const void *src, size_t src_bytes,
                                        const bh_pcm_desc_t *src_desc,
                                        int16_t *dst,
                                        size_t dst_capacity_frames,
                                        size_t *out_frames);

/*
 * Convert signed 16-bit samples into interleaved bytes of dst_desc->format.
 */
bh_audio_status_t bh_pcm_convert_from_s16(const int16_t *src,
                                          size_t src_frames,
                                          const bh_pcm_desc_t *dst_desc,
                                          void *dst,
                                          size_t dst_capacity_bytes,
                                          size_t *out_bytes);

bh_audio_status_t bh_pcm_mono_to_stereo(const int16_t *src, size_t src_frames,
                                        int16_t *dst,
                                        size_t dst_capacity_frames,
                                        size_t *out_frames);

bh_audio_status_t bh_pcm_stereo_to_mono(const int16_t *src, size_t src_frames,
                                        int16_t *dst,
                                        size_t dst_capacity_frames,
                                        size_t *out_frames);

/*
 * Apply a fixed-point Q16 gain in place. Results are saturated to the
 * signed 16-bit range. 0 produces silence; BH_PCM_VOLUME_Q16_ONE leaves the
 * samples unchanged.
 */
bh_audio_status_t bh_pcm_apply_volume(int16_t *samples, size_t sample_count,
                                      uint32_t volume_q16);

/* Fill sample_count signed 16-bit samples with zero. */
void bh_pcm_mute(int16_t *samples, size_t sample_count);

#if BH_AUDIO_ENABLE_MIX
typedef struct {
    const int16_t *samples; /* interleaved S16, same channel count as mix */
    size_t frame_count;
    uint8_t channels;
    uint32_t volume_q16;
    bool muted;
} bh_pcm_mix_source_t;

typedef struct {
    uint8_t channels;    /* output channel count: 1 or 2 */
    size_t max_streams;  /* 0 selects BH_PCM_MIX_MAX_STREAMS */
} bh_pcm_mix_config_t;

/*
 * Mix one or more streams into dst. Output length is the longest source.
 * Shorter sources contribute silence after their last frame. Every source
 * sample is scaled by its own Q16 volume, summed in a wider accumulator and
 * saturated to S16. dst must hold at least out_frames frames. Output is
 * zeroed before mixing, so this function is deterministic.
 */
bh_audio_status_t bh_pcm_mix(int16_t *dst, size_t dst_capacity_frames,
                             const bh_pcm_mix_config_t *config,
                             const bh_pcm_mix_source_t *sources,
                             size_t source_count, size_t *out_frames);
#endif /* BH_AUDIO_ENABLE_MIX */

#if BH_AUDIO_ENABLE_RESAMPLE
/* Number of output frames produced by linear resampling. */
size_t bh_pcm_resample_output_frames(size_t src_frames, uint32_t src_rate,
                                     uint32_t dst_rate);

/*
 * Lightweight linear sample-rate conversion for interleaved S16 audio.
 * Uses a 16-bit fractional phase accumulator and no floating point.
 */
bh_audio_status_t bh_pcm_resample_linear(const int16_t *src,
                                         size_t src_frames, uint8_t channels,
                                         uint32_t src_rate, int16_t *dst,
                                         size_t dst_capacity_frames,
                                         uint32_t dst_rate,
                                         size_t *out_frames);
#endif /* BH_AUDIO_ENABLE_RESAMPLE */

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_MEDIA_AUDIO_BH_PCM_H */
