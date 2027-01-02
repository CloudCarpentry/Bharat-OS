#ifndef BHARAT_STACKS_MEDIA_AUDIO_BH_WAV_H
#define BHARAT_STACKS_MEDIA_AUDIO_BH_WAV_H

#include "bharat/stacks/media/audio/bh_pcm.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Bounded RIFF/WAVE decoder for linear PCM.
 *
 * The decoder is streaming: callers pass arbitrary input slices and a bounded
 * S16 output buffer. The decoder never stores the audio payload. Unknown
 * chunks are skipped with correct RIFF word alignment. Only uncompressed PCM
 * (format tag 1) with 8 or 16 bits per sample and 1 or 2 channels is accepted.
 */
typedef enum {
    BH_WAV_STATE_RIFF_HEADER = 0,
    BH_WAV_STATE_CHUNK_HEADER,
    BH_WAV_STATE_FMT,
    BH_WAV_STATE_SKIP,
    BH_WAV_STATE_PAD,
    BH_WAV_STATE_DATA,
    BH_WAV_STATE_DONE,
    BH_WAV_STATE_ERROR
} bh_wav_state_t;

typedef struct {
    bh_pcm_desc_t pcm;
    uint16_t bits_per_sample;
    uint16_t block_align;
} bh_wav_format_t;

#define BH_WAV_MAX_FRAME_BYTES 4u /* stereo 16-bit */

typedef struct {
    bh_wav_state_t state;
    bh_audio_status_t last_error;
    uint8_t header_buf[12];
    uint8_t header_fill;
    uint8_t chunk_buf[8];
    uint8_t chunk_fill;
    uint8_t fmt_buf[16];
    uint8_t fmt_fill;
    uint8_t frame_buf[BH_WAV_MAX_FRAME_BYTES];
    uint8_t frame_fill;
    uint8_t chunk_id[4];
    uint32_t chunk_size;
    uint32_t chunk_remaining;
    uint64_t offset;
    uint64_t riff_end;
    uint64_t data_remaining;
    bh_wav_format_t format;
    bool have_fmt;
    bool have_data;
} bh_wav_decoder_t;

bh_audio_status_t bh_wav_decoder_init(bh_wav_decoder_t *decoder);
bh_audio_status_t bh_wav_decoder_reset(bh_wav_decoder_t *decoder);

bh_wav_state_t bh_wav_decoder_state(const bh_wav_decoder_t *decoder);

/* Copies the parsed format; returns BH_AUDIO_ERR_STATE before fmt is seen. */
bh_audio_status_t bh_wav_decoder_format(const bh_wav_decoder_t *decoder,
                                        bh_wav_format_t *out_format);

/*
 * Advance the decoder.
 *
 * in/in_size: next slice of the RIFF stream. The slice may split headers,
 * chunks or sample frames at any byte boundary.
 * in_consumed: bytes consumed from in; the caller keeps the remainder for
 * the next call (the decoder never retains input pointers).
 * out_s16/out_frame_capacity/out_frames: bounded S16 interleaved output.
 * input_end: true when no more input will ever be supplied.
 *
 * Returns BH_AUDIO_OK when the call consumed input, produced frames, or
 * finalized the stream. Returns BH_AUDIO_ERR_EOF when the decoder is already
 * done. On malformed or truncated input the decoder enters the ERROR state
 * and returns the matching status permanently until reset.
 */
bh_audio_status_t bh_wav_decoder_write(bh_wav_decoder_t *decoder,
                                       const uint8_t *in, size_t in_size,
                                       size_t *in_consumed, int16_t *out_s16,
                                       size_t out_frame_capacity,
                                       size_t *out_frames, bool input_end);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_MEDIA_AUDIO_BH_WAV_H */
