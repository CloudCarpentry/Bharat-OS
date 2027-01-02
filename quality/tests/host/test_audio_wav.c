#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bharat/stacks/media/audio/bh_wav.h"

#ifndef SIZE_MAX
#define SIZE_MAX ((size_t)-1)
#endif

#define WAV_BUF_CAP 512u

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
    if (size > 0u && body != NULL) {
        memcpy(out + offset, body, size);
    }
    offset += size;
    if ((size & 1u) != 0u) {
        out[offset] = 0u;
        offset++;
    }
    return offset;
}

static size_t build_wav(uint8_t *out, uint16_t tag, uint16_t channels,
                        uint32_t rate, uint16_t bits, const uint8_t *data,
                        uint32_t data_size, bool odd_junk) {
    memcpy(out, "RIFF", 4u);
    put_le32(out + 4u, 0u);
    memcpy(out + 8u, "WAVE", 4u);
    size_t offset = 12u;
    if (odd_junk) {
        static const uint8_t junk[3] = {0xAAu, 0xBBu, 0xCCu};
        offset = append_chunk(out, offset, "JUNK", junk, 3u);
    }
    uint8_t fmt[16];
    const uint16_t block_align =
        (uint16_t)(channels * (uint16_t)(bits / 8u));
    put_le16(fmt + 0u, tag);
    put_le16(fmt + 2u, channels);
    put_le32(fmt + 4u, rate);
    put_le32(fmt + 8u, rate * (uint32_t)block_align);
    put_le16(fmt + 12u, block_align);
    put_le16(fmt + 14u, bits);
    offset = append_chunk(out, offset, "fmt ", fmt, 16u);
    static const uint8_t list[5] = {1u, 2u, 3u, 4u, 5u};
    offset = append_chunk(out, offset, "LIST", list, 5u);
    offset = append_chunk(out, offset, "data", data, data_size);
    put_le32(out + 4u, (uint32_t)(offset - 8u));
    return offset;
}

static size_t find_chunk(const uint8_t *buf, size_t size, const char id[4]) {
    for (size_t i = 12u; i + 8u <= size; ++i) {
        if (memcmp(buf + i, id, 4u) == 0) {
            return i;
        }
    }
    return SIZE_MAX;
}

static bh_audio_status_t decode_stream(
    bh_wav_decoder_t *decoder, const uint8_t *stream, size_t size,
    size_t in_step, size_t out_cap, int16_t *out, size_t out_total_frames,
    size_t *out_frames) {
    assert(bh_wav_decoder_init(decoder) == BH_AUDIO_OK);
    *out_frames = 0u;
    size_t pos = 0u;
    bool done = false;
    bool called = false;
    while (!done && (pos < size || !called)) {
        called = true;
        size_t chunk = size - pos;
        if (chunk > in_step) {
            chunk = in_step;
        }
        const uint8_t *in = stream + pos;
        size_t remaining = chunk;
        const bool input_end = (pos + chunk == size);
        while (remaining > 0u || (pos == size && chunk == 0u)) {
            size_t cap = out_total_frames - *out_frames;
            if (cap > out_cap) {
                cap = out_cap;
            }
            const size_t channels = decoder->format.pcm.channels;
            size_t consumed = 0u;
            size_t produced = 0u;
            const bh_audio_status_t status = bh_wav_decoder_write(
                decoder, in, remaining, &consumed,
                out + (*out_frames) * channels, cap, &produced, input_end);
            *out_frames += produced;
            in += consumed;
            remaining -= consumed;
            if (status == BH_AUDIO_ERR_EOF) {
                done = true;
                break;
            }
            if (status != BH_AUDIO_OK) {
                return status;
            }
            if (chunk == 0u) {
                break;
            }
            if (consumed == 0u && produced == 0u) {
                if (cap == 0u) {
                    return BH_AUDIO_ERR_CAPACITY;
                }
                break;
            }
        }
        pos += chunk;
    }
    if (decoder->state != BH_WAV_STATE_DONE) {
        return decoder->last_error != BH_AUDIO_OK ? decoder->last_error
                                                  : BH_AUDIO_ERR_TRUNCATED;
    }
    return BH_AUDIO_OK;
}

static void expect_error(const uint8_t *stream, size_t size,
                         bh_audio_status_t expected) {
    bh_wav_decoder_t decoder;
    int16_t out[16];
    size_t frames = 0u;
    const bh_audio_status_t status =
        decode_stream(&decoder, stream, size, 3u, 4u, out, 16u, &frames);
    assert(status == expected);
    assert(decoder.state == BH_WAV_STATE_ERROR);
    assert(frames == 0u);
    /* Error state is sticky until reset. */
    size_t consumed = 123u;
    size_t produced = 123u;
    assert(bh_wav_decoder_write(&decoder, stream, size, &consumed,
                                out, 4u, &produced, true) == expected);
    assert(consumed == 0u && produced == 0u);
    assert(bh_wav_decoder_reset(&decoder) == BH_AUDIO_OK);
    assert(bh_wav_decoder_state(&decoder) == BH_WAV_STATE_RIFF_HEADER);
}

static void test_valid_8bit_mono(void) {
    static const uint8_t data[6] = {128u, 128u, 0u, 255u, 64u, 192u};
    static const int16_t expected[6] = {0, 0, -32768, 32512, -16384, 16384};
    uint8_t wav[WAV_BUF_CAP];
    const size_t size = build_wav(wav, 1u, 1u, 16000u, 8u, data, 6u, true);

    for (size_t in_step = 1u; in_step <= 9u; in_step += 4u) {
        bh_wav_decoder_t decoder;
        int16_t out[6];
        size_t frames = 0u;
        memset(out, 0x5A, sizeof(out));
        assert(decode_stream(&decoder, wav, size, in_step, 1u, out, 6u,
                             &frames) == BH_AUDIO_OK);
        assert(frames == 6u);
        assert(memcmp(out, expected, sizeof(expected)) == 0);
        assert(decoder.state == BH_WAV_STATE_DONE);
        assert(decoder.have_fmt && decoder.have_data);
        bh_wav_format_t format;
        assert(bh_wav_decoder_format(&decoder, &format) == BH_AUDIO_OK);
        assert(format.pcm.sample_rate == 16000u);
        assert(format.pcm.channels == 1u);
        assert(format.pcm.format == BH_PCM_FORMAT_U8);
        assert(format.bits_per_sample == 8u);
        assert(format.block_align == 1u);
    }
}

static void test_valid_16bit_stereo_44k(void) {
    static const int16_t samples[6] = {-1000, 2000, 32767, -32768, 0, 12345};
    uint8_t data[12];
    for (size_t i = 0u; i < 6u; ++i) {
        put_le16(data + i * 2u, (uint16_t)samples[i]);
    }
    uint8_t wav[WAV_BUF_CAP];
    const size_t size = build_wav(wav, 1u, 2u, 44100u, 16u, data, 12u, false);

    bh_wav_decoder_t decoder;
    int16_t out[6];
    size_t frames = 0u;
    assert(decode_stream(&decoder, wav, size, 5u, 2u, out, 6u, &frames) ==
           BH_AUDIO_OK);
    assert(frames == 3u);
    assert(memcmp(out, samples, sizeof(samples)) == 0);
    bh_wav_format_t format;
    assert(bh_wav_decoder_format(&decoder, &format) == BH_AUDIO_OK);
    assert(format.pcm.sample_rate == 44100u);
    assert(format.pcm.channels == 2u);
    assert(format.pcm.format == BH_PCM_FORMAT_S16_LE);
    assert(format.bits_per_sample == 16u);
    assert(format.block_align == 4u);
}

static void test_valid_48k_impulse_ramp(void) {
    static const int16_t samples[4] = {0, 32767, -32768, 1000};
    uint8_t data[8];
    for (size_t i = 0u; i < 4u; ++i) {
        put_le16(data + i * 2u, (uint16_t)samples[i]);
    }
    uint8_t wav[WAV_BUF_CAP];
    const size_t size = build_wav(wav, 1u, 1u, 48000u, 16u, data, 8u, true);

    bh_wav_decoder_t decoder;
    int16_t out[4];
    size_t frames = 0u;
    assert(decode_stream(&decoder, wav, size, 7u, 3u, out, 4u, &frames) ==
           BH_AUDIO_OK);
    assert(frames == 4u);
    assert(memcmp(out, samples, sizeof(samples)) == 0);
    assert(decoder.format.pcm.sample_rate == 48000u);
}

static void test_extended_fmt_and_odd_data(void) {
    /* fmt chunk with 18 bytes (cbSize = 0) and odd-sized 8-bit data. */
    uint8_t wav[WAV_BUF_CAP];
    memcpy(wav, "RIFF", 4u);
    put_le32(wav + 4u, 0u);
    memcpy(wav + 8u, "WAVE", 4u);
    size_t offset = 12u;
    uint8_t fmt[18];
    memset(fmt, 0, sizeof(fmt));
    put_le16(fmt + 0u, 1u);
    put_le16(fmt + 2u, 1u);
    put_le32(fmt + 4u, 8000u);
    put_le32(fmt + 8u, 8000u);
    put_le16(fmt + 12u, 1u);
    put_le16(fmt + 14u, 8u);
    put_le16(fmt + 16u, 0u);
    offset = append_chunk(wav, offset, "fmt ", fmt, 18u);
    static const uint8_t data[3] = {0u, 128u, 255u};
    offset = append_chunk(wav, offset, "data", data, 3u);
    put_le32(wav + 4u, (uint32_t)(offset - 8u));

    bh_wav_decoder_t decoder;
    int16_t out[8];
    size_t frames = 0u;
    assert(decode_stream(&decoder, wav, offset, 1u, 2u, out, 8u, &frames) ==
           BH_AUDIO_OK);
    assert(frames == 3u);
    assert(out[0] == -32768 && out[1] == 0 && out[2] == 32512);
}

static void test_zero_length_data(void) {
    uint8_t wav[WAV_BUF_CAP];
    const size_t size = build_wav(wav, 1u, 1u, 16000u, 16u, NULL, 0u, false);
    bh_wav_decoder_t decoder;
    int16_t out[4];
    size_t frames = 0u;
    assert(decode_stream(&decoder, wav, size, 4u, 4u, out, 4u, &frames) ==
           BH_AUDIO_OK);
    assert(frames == 0u);
    assert(decoder.state == BH_WAV_STATE_DONE);
}

static void test_format_access_and_consumption(void) {
    static const uint8_t data[4] = {0x00u, 0x00u, 0x10u, 0x00u};
    uint8_t wav[WAV_BUF_CAP];
    const size_t size = build_wav(wav, 1u, 1u, 48000u, 16u, data, 4u, false);

    bh_wav_decoder_t decoder;
    bh_wav_format_t format;
    assert(bh_wav_decoder_format(NULL, &format) ==
           BH_AUDIO_ERR_INVALID_ARGUMENT);
    assert(bh_wav_decoder_init(&decoder) == BH_AUDIO_OK);
    assert(bh_wav_decoder_format(&decoder, &format) == BH_AUDIO_ERR_STATE);
    assert(bh_wav_decoder_state(NULL) == BH_WAV_STATE_ERROR);
    assert(bh_wav_decoder_init(NULL) == BH_AUDIO_ERR_INVALID_ARGUMENT);

    /* One call with a one-frame output buffer stops at the first frame. */
    int16_t out[8];
    size_t consumed = 0u;
    size_t produced = 0u;
    assert(bh_wav_decoder_write(&decoder, wav, size, &consumed, out, 1u,
                                &produced, true) == BH_AUDIO_OK);
    assert(produced == 1u);
    assert(consumed < size);
    assert(consumed > 44u);
    assert(out[0] == 0);
    assert(decoder.state == BH_WAV_STATE_DATA);

    /* The caller resubmits the unconsumed remainder. */
    size_t consumed2 = 0u;
    size_t produced2 = 0u;
    assert(bh_wav_decoder_write(&decoder, wav + consumed, size - consumed,
                                &consumed2, out + 1, 1u, &produced2,
                                true) == BH_AUDIO_OK);
    assert(produced2 == 1u);
    assert(decoder.state == BH_WAV_STATE_DONE);
    assert(consumed + consumed2 == size);

    consumed = 0u;
    produced = 0u;
    assert(bh_wav_decoder_write(&decoder, wav, size, &consumed, out, 4u,
                                &produced, true) == BH_AUDIO_ERR_EOF);
    assert(consumed == 0u && produced == 0u);

    consumed = 0u;
    produced = 0u;
    assert(bh_wav_decoder_write(&decoder, wav, size, &consumed, out, 4u,
                                &produced, true) == BH_AUDIO_ERR_EOF);
    assert(consumed == 0u && produced == 0u);
}

static void test_malformed_headers(void) {
    static const uint8_t data[4] = {0x00u, 0x00u, 0x10u, 0x00u};
    uint8_t wav[WAV_BUF_CAP];
    size_t size;

    size = build_wav(wav, 1u, 1u, 48000u, 16u, data, 4u, false);
    wav[0] = 'X';
    expect_error(wav, size, BH_AUDIO_ERR_INVALID_FORMAT);
    size = build_wav(wav, 1u, 1u, 48000u, 16u, data, 4u, false);
    wav[8] = 'X';
    expect_error(wav, size, BH_AUDIO_ERR_INVALID_FORMAT);
    size = build_wav(wav, 1u, 1u, 48000u, 16u, data, 4u, false);
    put_le32(wav + 4u, 0u);
    expect_error(wav, size, BH_AUDIO_ERR_INVALID_FORMAT);
    put_le32(wav + 4u, 3u);
    expect_error(wav, size, BH_AUDIO_ERR_INVALID_FORMAT);
    put_le32(wav + 4u, (uint32_t)(size - 8u) - 4u);
    expect_error(wav, size, BH_AUDIO_ERR_INVALID_FORMAT);

    /* Chunk size that would overflow 32-bit offset arithmetic. */
    size = build_wav(wav, 1u, 1u, 48000u, 16u, data, 4u, false);
    const size_t data_off = find_chunk(wav, size, "data");
    assert(data_off != SIZE_MAX);
    put_le32(wav + data_off + 4u, UINT32_MAX);
    expect_error(wav, size, BH_AUDIO_ERR_INVALID_FORMAT);

    size = build_wav(wav, 1u, 1u, 48000u, 16u, data, 4u, false);
    put_le32(wav + 4u, UINT32_MAX);
    put_le32(wav + find_chunk(wav, size, "data") + 4u, UINT32_MAX - 16u);
    expect_error(wav, size, BH_AUDIO_ERR_INVALID_FORMAT);

    /* fmt chunk shorter than the mandatory 16 bytes. */
    memcpy(wav, "RIFF", 4u);
    put_le32(wav + 4u, 0u);
    memcpy(wav + 8u, "WAVE", 4u);
    uint8_t short_fmt[14];
    memset(short_fmt, 0, sizeof(short_fmt));
    size_t off = append_chunk(wav, 12u, "fmt ", short_fmt, 14u);
    off = append_chunk(wav, off, "data", data, 4u);
    put_le32(wav + 4u, (uint32_t)(off - 8u));
    expect_error(wav, off, BH_AUDIO_ERR_INVALID_FORMAT);

    /* Data before fmt. */
    memcpy(wav, "RIFF", 4u);
    put_le32(wav + 4u, 0u);
    memcpy(wav + 8u, "WAVE", 4u);
    off = append_chunk(wav, 12u, "data", data, 4u);
    uint8_t fmt[16] = {1u, 0u, 1u, 0u, 0x80u, 0xBBu, 0u, 0u,
                       0u, 0x77u, 1u, 0u, 2u, 0u, 16u, 0u};
    off = append_chunk(wav, off, "fmt ", fmt, 16u);
    put_le32(wav + 4u, (uint32_t)(off - 8u));
    expect_error(wav, off, BH_AUDIO_ERR_INVALID_FORMAT);

    /* Duplicate fmt chunk. */
    memcpy(wav, "RIFF", 4u);
    put_le32(wav + 4u, 0u);
    memcpy(wav + 8u, "WAVE", 4u);
    off = append_chunk(wav, 12u, "fmt ", fmt, 16u);
    off = append_chunk(wav, off, "fmt ", fmt, 16u);
    off = append_chunk(wav, off, "data", data, 4u);
    put_le32(wav + 4u, (uint32_t)(off - 8u));
    expect_error(wav, off, BH_AUDIO_ERR_INVALID_FORMAT);
}

static void test_unsupported_formats(void) {
    static const uint8_t data[8] = {0};
    uint8_t wav[WAV_BUF_CAP];
    size_t size;

    static const uint16_t bad_tags[] = {0u, 2u, 3u, 6u, 7u, 0x11u, 0xFFFEu};
    for (size_t i = 0u; i < sizeof(bad_tags) / sizeof(bad_tags[0]); ++i) {
        size = build_wav(wav, bad_tags[i], 1u, 48000u, 16u, data, 8u, false);
        expect_error(wav, size, BH_AUDIO_ERR_UNSUPPORTED);
    }

    size = build_wav(wav, 1u, 0u, 48000u, 16u, data, 8u, false);
    expect_error(wav, size, BH_AUDIO_ERR_INVALID_FORMAT);
    size = build_wav(wav, 1u, 3u, 48000u, 16u, data, 8u, false);
    expect_error(wav, size, BH_AUDIO_ERR_UNSUPPORTED);
    size = build_wav(wav, 1u, 1u, 0u, 16u, data, 8u, false);
    expect_error(wav, size, BH_AUDIO_ERR_INVALID_FORMAT);
    size = build_wav(wav, 1u, 1u, 7999u, 16u, data, 8u, false);
    expect_error(wav, size, BH_AUDIO_ERR_UNSUPPORTED);
    size = build_wav(wav, 1u, 1u, 192001u, 16u, data, 8u, false);
    expect_error(wav, size, BH_AUDIO_ERR_UNSUPPORTED);
    size = build_wav(wav, 1u, 1u, 48000u, 0u, data, 8u, false);
    expect_error(wav, size, BH_AUDIO_ERR_INVALID_FORMAT);
    size = build_wav(wav, 1u, 1u, 48000u, 12u, data, 8u, false);
    expect_error(wav, size, BH_AUDIO_ERR_UNSUPPORTED);
    size = build_wav(wav, 1u, 1u, 48000u, 24u, data, 8u, false);
    expect_error(wav, size, BH_AUDIO_ERR_UNSUPPORTED);
    size = build_wav(wav, 1u, 2u, 48000u, 32u, data, 8u, false);
    expect_error(wav, size, BH_AUDIO_ERR_UNSUPPORTED);
}

static void test_bad_alignment_and_chunks(void) {
    static const uint8_t data[8] = {0};
    uint8_t wav[WAV_BUF_CAP];
    size_t size = build_wav(wav, 1u, 2u, 44100u, 16u, data, 8u, false);
    const size_t fmt_off = find_chunk(wav, size, "fmt ");
    assert(fmt_off != SIZE_MAX);
    const size_t body = fmt_off + 8u;

    /* block_align and byte_rate must match channels and bit depth. */
    size_t mutated = build_wav(wav, 1u, 2u, 44100u, 16u, data, 8u, false);
    put_le16(wav + body + 12u, 3u);
    expect_error(wav, mutated, BH_AUDIO_ERR_INVALID_FORMAT);

    mutated = build_wav(wav, 1u, 2u, 44100u, 16u, data, 8u, false);
    put_le32(wav + body + 8u, 44100u * 4u + 1u);
    expect_error(wav, mutated, BH_AUDIO_ERR_INVALID_FORMAT);

    /* data size must be a multiple of the frame size. */
    mutated = build_wav(wav, 1u, 1u, 48000u, 16u, data, 6u, false);
    const size_t data_off = find_chunk(wav, mutated, "data");
    assert(data_off != SIZE_MAX);
    put_le32(wav + data_off + 4u, 5u);
    expect_error(wav, mutated, BH_AUDIO_ERR_INVALID_FORMAT);

    /* Missing pad byte after an odd-sized unknown chunk. */
    memcpy(wav, "RIFF", 4u);
    put_le32(wav + 4u, 0u);
    memcpy(wav + 8u, "WAVE", 4u);
    size_t off = 12u;
    memcpy(wav + off, "JUNK", 4u);
    put_le32(wav + off + 4u, 3u);
    off += 8u;
    wav[off++] = 0xAAu;
    wav[off++] = 0xBBu;
    wav[off++] = 0xCCu; /* no padding byte */
    uint8_t fmt[16] = {1u, 0u, 1u, 0u, 0x80u, 0xBBu, 0u, 0u,
                       0u, 0x77u, 1u, 0u, 2u, 0u, 16u, 0u};
    off = append_chunk(wav, off, "fmt ", fmt, 16u);
    off = append_chunk(wav, off, "data", data, 8u);
    put_le32(wav + 4u, (uint32_t)(off - 8u));
    bh_wav_decoder_t decoder;
    int16_t out[8];
    size_t frames = 0u;
    const bh_audio_status_t status =
        decode_stream(&decoder, wav, off, 2u, 4u, out, 8u, &frames);
    assert(status != BH_AUDIO_OK);
    assert(decoder.state == BH_WAV_STATE_ERROR);
}

static void test_truncated_files(void) {
    static const uint8_t data[8] = {0x11u, 0x22u, 0x33u, 0x44u,
                                    0x55u, 0x66u, 0x77u, 0x88u};
    uint8_t wav[WAV_BUF_CAP];
    const size_t size = build_wav(wav, 1u, 2u, 44100u, 16u, data, 8u, false);
    bh_wav_decoder_t decoder;
    int16_t out[8];
    size_t frames = 0u;
    assert(decode_stream(&decoder, wav, 0u, 4u, 4u, out, 8u, &frames) ==
           BH_AUDIO_ERR_TRUNCATED);
    for (size_t cut = 1u; cut < size; ++cut) {
        const bh_audio_status_t status =
            decode_stream(&decoder, wav, cut, 4u, 4u, out, 8u, &frames);
        assert(status == BH_AUDIO_ERR_TRUNCATED);
        assert(decoder.state == BH_WAV_STATE_ERROR);
    }
    assert(decode_stream(&decoder, wav, size, 4u, 4u, out, 8u, &frames) ==
           BH_AUDIO_OK);
}

int main(void) {
    test_valid_8bit_mono();
    test_valid_16bit_stereo_44k();
    test_valid_48k_impulse_ramp();
    test_extended_fmt_and_odd_data();
    test_zero_length_data();
    test_format_access_and_consumption();
    test_malformed_headers();
    test_unsupported_formats();
    test_bad_alignment_and_chunks();
    test_truncated_files();
    puts("PASS: bounded incremental RIFF/WAVE PCM decoder");
    return 0;
}
