#include "bharat/stacks/media/audio/bh_wav.h"

/* Local byte copy helpers keep this file independent of a C library. */
static void bh_wav_memcpy(void *dst, const void *src, size_t size) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0u; i < size; ++i) {
        d[i] = s[i];
    }
}

static void bh_wav_memzero(void *dst, size_t size) {
    uint8_t *bytes = (uint8_t *)dst;
    for (size_t i = 0u; i < size; ++i) {
        bytes[i] = 0u;
    }
}

static uint16_t bh_wav_le16(const uint8_t *data) {
    return (uint16_t)((uint16_t)data[0] | ((uint16_t)data[1] << 8));
}

static uint32_t bh_wav_le32(const uint8_t *data) {
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

static bool bh_wav_fourcc_eq(const uint8_t *id, const char *tag) {
    return id[0] == (uint8_t)tag[0] && id[1] == (uint8_t)tag[1] &&
           id[2] == (uint8_t)tag[2] && id[3] == (uint8_t)tag[3];
}

static bh_audio_status_t bh_wav_fail(bh_wav_decoder_t *decoder,
                                     bh_audio_status_t status) {
    decoder->state = BH_WAV_STATE_ERROR;
    decoder->last_error = status;
    return status;
}

bh_audio_status_t bh_wav_decoder_init(bh_wav_decoder_t *decoder) {
    if (decoder == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    bh_wav_memzero(decoder, sizeof(*decoder));
    decoder->state = BH_WAV_STATE_RIFF_HEADER;
    decoder->last_error = BH_AUDIO_OK;
    return BH_AUDIO_OK;
}

bh_audio_status_t bh_wav_decoder_reset(bh_wav_decoder_t *decoder) {
    return bh_wav_decoder_init(decoder);
}

bh_wav_state_t bh_wav_decoder_state(const bh_wav_decoder_t *decoder) {
    if (decoder == NULL) {
        return BH_WAV_STATE_ERROR;
    }
    return decoder->state;
}

bh_audio_status_t bh_wav_decoder_format(const bh_wav_decoder_t *decoder,
                                        bh_wav_format_t *out_format) {
    if (decoder == NULL || out_format == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (!decoder->have_fmt) {
        return BH_AUDIO_ERR_STATE;
    }
    *out_format = decoder->format;
    return BH_AUDIO_OK;
}

static bh_audio_status_t bh_wav_parse_fmt(bh_wav_decoder_t *decoder) {
    const uint8_t *fmt = decoder->fmt_buf;
    const uint16_t audio_format = bh_wav_le16(fmt + 0u);
    const uint16_t channels = bh_wav_le16(fmt + 2u);
    const uint32_t sample_rate = bh_wav_le32(fmt + 4u);
    const uint32_t byte_rate = bh_wav_le32(fmt + 8u);
    const uint16_t block_align = bh_wav_le16(fmt + 12u);
    const uint16_t bits = bh_wav_le16(fmt + 14u);

    if (audio_format != 1u) {
        return bh_wav_fail(decoder, BH_AUDIO_ERR_UNSUPPORTED);
    }
    if (channels == 0u) {
        return bh_wav_fail(decoder, BH_AUDIO_ERR_INVALID_FORMAT);
    }
    if (channels != 1u && channels != 2u) {
        return bh_wav_fail(decoder, BH_AUDIO_ERR_UNSUPPORTED);
    }
    if (sample_rate == 0u) {
        return bh_wav_fail(decoder, BH_AUDIO_ERR_INVALID_FORMAT);
    }
    if (sample_rate < BH_AUDIO_MIN_SAMPLE_RATE ||
        sample_rate > BH_AUDIO_MAX_SAMPLE_RATE) {
        return bh_wav_fail(decoder, BH_AUDIO_ERR_UNSUPPORTED);
    }
    if (bits == 0u) {
        return bh_wav_fail(decoder, BH_AUDIO_ERR_INVALID_FORMAT);
    }
    if (bits != 8u && bits != 16u) {
        return bh_wav_fail(decoder, BH_AUDIO_ERR_UNSUPPORTED);
    }
    const uint16_t expected_align =
        (uint16_t)(channels * (uint16_t)(bits / 8u));
    if (block_align != expected_align) {
        return bh_wav_fail(decoder, BH_AUDIO_ERR_INVALID_FORMAT);
    }
    if ((uint64_t)byte_rate !=
        (uint64_t)sample_rate * (uint64_t)block_align) {
        return bh_wav_fail(decoder, BH_AUDIO_ERR_INVALID_FORMAT);
    }

    decoder->format.pcm.sample_rate = sample_rate;
    decoder->format.pcm.channels = (uint8_t)channels;
    decoder->format.pcm.format =
        bits == 8u ? BH_PCM_FORMAT_U8 : BH_PCM_FORMAT_S16_LE;
    decoder->format.bits_per_sample = bits;
    decoder->format.block_align = block_align;
    return BH_AUDIO_OK;
}

static void bh_wav_decode_frame(const bh_wav_decoder_t *decoder,
                                const uint8_t *frame, int16_t *out) {
    const size_t channels = (size_t)decoder->format.pcm.channels;
    if (decoder->format.bits_per_sample == 8u) {
        for (size_t c = 0u; c < channels; ++c) {
            out[c] = (int16_t)(((int32_t)frame[c] - 128) * 256);
        }
    } else {
        for (size_t c = 0u; c < channels; ++c) {
            out[c] = (int16_t)bh_wav_le16(frame + c * 2u);
        }
    }
}

bh_audio_status_t bh_wav_decoder_write(bh_wav_decoder_t *decoder,
                                       const uint8_t *in, size_t in_size,
                                       size_t *in_consumed, int16_t *out_s16,
                                       size_t out_frame_capacity,
                                       size_t *out_frames, bool input_end) {
    if (in_consumed == NULL || out_frames == NULL) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    *in_consumed = 0u;
    *out_frames = 0u;
    if (decoder == NULL || (in == NULL && in_size > 0u) ||
        (out_s16 == NULL && out_frame_capacity > 0u)) {
        return BH_AUDIO_ERR_INVALID_ARGUMENT;
    }
    if (decoder->state == BH_WAV_STATE_ERROR) {
        return decoder->last_error;
    }
    if (decoder->state == BH_WAV_STATE_DONE) {
        return BH_AUDIO_ERR_EOF;
    }

    size_t pos = 0u;
    size_t produced = 0u;
    bool output_blocked = false;

    for (;;) {
        if (decoder->state == BH_WAV_STATE_DONE ||
            decoder->state == BH_WAV_STATE_ERROR) {
            break;
        }
        switch (decoder->state) {
        case BH_WAV_STATE_RIFF_HEADER: {
            const size_t need = 12u - (size_t)decoder->header_fill;
            size_t take = in_size - pos;
            if (take > need) {
                take = need;
            }
            if (take > 0u) {
                bh_wav_memcpy(decoder->header_buf + decoder->header_fill,
                              in + pos, take);
                decoder->header_fill =
                    (uint8_t)(decoder->header_fill + take);
                pos += take;
                decoder->offset += take;
            }
            if (decoder->header_fill < 12u) {
                goto finish;
            }
            if (!bh_wav_fourcc_eq(decoder->header_buf, "RIFF") ||
                !bh_wav_fourcc_eq(decoder->header_buf + 8u, "WAVE")) {
                return bh_wav_fail(decoder, BH_AUDIO_ERR_INVALID_FORMAT);
            }
            const uint32_t riff_size = bh_wav_le32(decoder->header_buf + 4u);
            if (riff_size < 4u) {
                return bh_wav_fail(decoder, BH_AUDIO_ERR_INVALID_FORMAT);
            }
            decoder->riff_end = 8u + (uint64_t)riff_size;
            decoder->state = BH_WAV_STATE_CHUNK_HEADER;
            decoder->chunk_fill = 0u;
            break;
        }
        case BH_WAV_STATE_CHUNK_HEADER: {
            const uint64_t header_start =
                decoder->offset - (uint64_t)decoder->chunk_fill;
            if (header_start > decoder->riff_end ||
                (decoder->riff_end - header_start) < 8u) {
                return bh_wav_fail(decoder, BH_AUDIO_ERR_INVALID_FORMAT);
            }
            const size_t need = 8u - (size_t)decoder->chunk_fill;
            size_t take = in_size - pos;
            if (take > need) {
                take = need;
            }
            if (take > 0u) {
                bh_wav_memcpy(decoder->chunk_buf + decoder->chunk_fill,
                              in + pos, take);
                decoder->chunk_fill =
                    (uint8_t)(decoder->chunk_fill + take);
                pos += take;
                decoder->offset += take;
            }
            if (decoder->chunk_fill < 8u) {
                goto finish;
            }
            bh_wav_memcpy(decoder->chunk_id, decoder->chunk_buf, 4u);
            const uint32_t chunk_size =
                bh_wav_le32(decoder->chunk_buf + 4u);
            if ((uint64_t)chunk_size >
                (decoder->riff_end - decoder->offset)) {
                return bh_wav_fail(decoder, BH_AUDIO_ERR_INVALID_FORMAT);
            }
            decoder->chunk_size = chunk_size;
            decoder->chunk_remaining = chunk_size;
            decoder->chunk_fill = 0u;
            if (bh_wav_fourcc_eq(decoder->chunk_id, "fmt ")) {
                if (decoder->have_fmt || chunk_size < 16u) {
                    return bh_wav_fail(decoder,
                                       BH_AUDIO_ERR_INVALID_FORMAT);
                }
                decoder->fmt_fill = 0u;
                decoder->state = BH_WAV_STATE_FMT;
            } else if (bh_wav_fourcc_eq(decoder->chunk_id, "data")) {
                if (!decoder->have_fmt) {
                    return bh_wav_fail(decoder,
                                       BH_AUDIO_ERR_INVALID_FORMAT);
                }
                if ((chunk_size % decoder->format.block_align) != 0u) {
                    return bh_wav_fail(decoder,
                                       BH_AUDIO_ERR_INVALID_FORMAT);
                }
                if (chunk_size == 0u) {
                    decoder->have_data = true;
                    decoder->state = BH_WAV_STATE_DONE;
                } else {
                    decoder->data_remaining = chunk_size;
                    decoder->frame_fill = 0u;
                    decoder->state = BH_WAV_STATE_DATA;
                }
            } else {
                decoder->state = BH_WAV_STATE_SKIP;
            }
            break;
        }
        case BH_WAV_STATE_FMT: {
            if (decoder->fmt_fill < 16u && decoder->chunk_remaining > 0u) {
                size_t need = 16u - (size_t)decoder->fmt_fill;
                size_t take = in_size - pos;
                if (take > need) {
                    take = need;
                }
                if (take > (size_t)decoder->chunk_remaining) {
                    take = (size_t)decoder->chunk_remaining;
                }
                if (take > 0u) {
                    bh_wav_memcpy(decoder->fmt_buf + decoder->fmt_fill,
                                  in + pos, take);
                    decoder->fmt_fill =
                        (uint8_t)(decoder->fmt_fill + take);
                    pos += take;
                    decoder->offset += take;
                    decoder->chunk_remaining -= (uint32_t)take;
                }
            }
            if (decoder->chunk_remaining > 0u) {
                size_t take = in_size - pos;
                if (take > (size_t)decoder->chunk_remaining) {
                    take = (size_t)decoder->chunk_remaining;
                }
                if (take > 0u) {
                    pos += take;
                    decoder->offset += take;
                    decoder->chunk_remaining -= (uint32_t)take;
                }
            }
            if (decoder->chunk_remaining > 0u) {
                goto finish;
            }
            if (decoder->fmt_fill < 16u) {
                goto finish;
            }
            const bh_audio_status_t status = bh_wav_parse_fmt(decoder);
            if (status != BH_AUDIO_OK) {
                return status;
            }
            decoder->have_fmt = true;
            if ((decoder->chunk_size & 1u) != 0u) {
                decoder->state = BH_WAV_STATE_PAD;
            } else {
                decoder->state = BH_WAV_STATE_CHUNK_HEADER;
                decoder->chunk_fill = 0u;
            }
            break;
        }
        case BH_WAV_STATE_SKIP: {
            if (decoder->chunk_remaining > 0u) {
                size_t take = in_size - pos;
                if (take > (size_t)decoder->chunk_remaining) {
                    take = (size_t)decoder->chunk_remaining;
                }
                if (take > 0u) {
                    pos += take;
                    decoder->offset += take;
                    decoder->chunk_remaining -= (uint32_t)take;
                }
                if (decoder->chunk_remaining > 0u) {
                    goto finish;
                }
            }
            if ((decoder->chunk_size & 1u) != 0u) {
                decoder->state = BH_WAV_STATE_PAD;
            } else {
                decoder->state = BH_WAV_STATE_CHUNK_HEADER;
                decoder->chunk_fill = 0u;
            }
            break;
        }
        case BH_WAV_STATE_PAD: {
            if (decoder->offset >= decoder->riff_end) {
                return bh_wav_fail(decoder, BH_AUDIO_ERR_INVALID_FORMAT);
            }
            if (pos >= in_size) {
                goto finish;
            }
            pos++;
            decoder->offset++;
            decoder->state = BH_WAV_STATE_CHUNK_HEADER;
            decoder->chunk_fill = 0u;
            break;
        }
        case BH_WAV_STATE_DATA: {
            if (decoder->data_remaining == 0u) {
                decoder->have_data = true;
                decoder->state = BH_WAV_STATE_DONE;
                break;
            }
            if (produced >= out_frame_capacity) {
                output_blocked = true;
                goto finish;
            }
            if (pos >= in_size) {
                goto finish;
            }
            const size_t channels = (size_t)decoder->format.pcm.channels;
            while (pos < in_size && decoder->data_remaining > 0u) {
                decoder->frame_buf[decoder->frame_fill++] = in[pos++];
                decoder->offset++;
                decoder->data_remaining--;
                if (decoder->frame_fill == decoder->format.block_align) {
                    bh_wav_decode_frame(
                        decoder, decoder->frame_buf,
                        out_s16 + produced * channels);
                    produced++;
                    decoder->frame_fill = 0u;
                    if (produced >= out_frame_capacity) {
                        break;
                    }
                }
            }
            if (decoder->data_remaining == 0u) {
                if (decoder->frame_fill != 0u) {
                    return bh_wav_fail(decoder,
                                       BH_AUDIO_ERR_INVALID_FORMAT);
                }
                decoder->have_data = true;
                decoder->state = BH_WAV_STATE_DONE;
            } else if (produced >= out_frame_capacity) {
                output_blocked = true;
                goto finish;
            }
            break;
        }
        case BH_WAV_STATE_DONE:
        case BH_WAV_STATE_ERROR:
            break;
        }
    }

finish:
    *in_consumed = pos;
    *out_frames = produced;
    if (decoder->state == BH_WAV_STATE_ERROR) {
        return decoder->last_error;
    }
    if (decoder->state == BH_WAV_STATE_DONE) {
        return BH_AUDIO_OK;
    }
    if (input_end) {
        if (pos < in_size) {
            /* Output filled first; caller must resubmit the rest. */
            return BH_AUDIO_OK;
        }
        return bh_wav_fail(decoder, BH_AUDIO_ERR_TRUNCATED);
    }
    if (output_blocked && produced == 0u) {
        return BH_AUDIO_ERR_AGAIN;
    }
    return BH_AUDIO_OK;
}
