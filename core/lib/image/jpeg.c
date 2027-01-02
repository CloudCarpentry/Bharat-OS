/* SPDX-License-Identifier: MIT */
/* Minimal baseline sequential JPEG decoder for Bharat-OS.
   Fixed-point only, no heap allocation, no global mutable state. */
#include "jpeg.h"

#define JPEG_MARKER_SOF0 0xC0u
#define JPEG_MARKER_SOF1 0xC1u
#define JPEG_MARKER_SOF2 0xC2u
#define JPEG_MARKER_SOF3 0xC3u
#define JPEG_MARKER_DHT  0xC4u
#define JPEG_MARKER_SOF5 0xC5u
#define JPEG_MARKER_SOF6 0xC6u
#define JPEG_MARKER_SOF7 0xC7u
#define JPEG_MARKER_JPG  0xC8u
#define JPEG_MARKER_SOF9 0xC9u
#define JPEG_MARKER_SOF10 0xCAu
#define JPEG_MARKER_SOF11 0xCBu
#define JPEG_MARKER_DAC  0xCCu
#define JPEG_MARKER_SOF13 0xCDu
#define JPEG_MARKER_SOF14 0xCEu
#define JPEG_MARKER_SOF15 0xCFu
#define JPEG_MARKER_RST0 0xD0u
#define JPEG_MARKER_RST7 0xD7u
#define JPEG_MARKER_SOI  0xD8u
#define JPEG_MARKER_EOI  0xD9u
#define JPEG_MARKER_SOS  0xDAu
#define JPEG_MARKER_DQT  0xDBu
#define JPEG_MARKER_DNL  0xDCu
#define JPEG_MARKER_DRI  0xDDu
#define JPEG_MARKER_APP0 0xE0u
#define JPEG_MARKER_APP15 0xEFu
#define JPEG_MARKER_COM  0xFEu

#define JPEG_MAX_HUFF_SYMBOLS 256u
#define JPEG_MAX_MCU_BLOCKS 6u

typedef struct {
    uint8_t bits[17];
    uint8_t symbols[JPEG_MAX_HUFF_SYMBOLS];
} jpeg_huff_t;

typedef struct {
    uint8_t id;
    uint8_t h;
    uint8_t v;
    uint8_t tq;
    uint8_t td;
    uint8_t ta;
    int32_t pred;
} jpeg_component_t;

typedef struct {
    int32_t coeff[64];
    uint16_t quant[4][64];
    uint8_t quant_defined[4];
    uint8_t dc_defined[4];
    uint8_t ac_defined[4];
    jpeg_huff_t dc[4];
    jpeg_huff_t ac[4];
    jpeg_component_t comp[BH_JPEG_MAX_COMPONENTS];

    const uint8_t *data;
    size_t size;
    size_t pos;
    uint32_t width;
    uint32_t height;
    uint32_t ncomp;
    uint32_t max_h;
    uint32_t max_v;
    uint32_t mcu_cols;
    uint32_t mcu_rows;
    uint32_t restart_interval;
    uint32_t mcus_decoded;
    uint32_t next_rst;
    uint32_t bitbuf;
    uint8_t bitcnt;
    uint8_t scan_active;
    uint8_t seen_sof;
    uint8_t seen_sos;
    uint8_t seen_eoi;
    bh_image_pixel_format_t out_format;
    bh_jpeg_options_t opts;
    uint8_t *arena;
    size_t arena_size;
    bh_image_status_t err;
} jpeg_decoder_t;

/* IDFT cosine basis scaled by 4096: K[u][x] = round(C(u) cos((2x+1)u*pi/16) * 4096) */
static const int16_t jpeg_idct_k[8][8] = {
    {2896, 2896, 2896, 2896, 2896, 2896, 2896, 2896},
    {4017, 3406, 2276, 799, -799, -2276, -3406, -4017},
    {3784, 1567, -1567, -3784, -3784, -1567, 1567, 3784},
    {3406, -799, -4017, -2276, 2276, 4017, 799, -3406},
    {2896, -2896, -2896, 2896, 2896, -2896, -2896, 2896},
    {2276, -4017, 799, 3406, -3406, -799, 4017, -2276},
    {1567, -3784, 3784, -1567, -1567, 3784, -3784, 1567},
    {799, -2276, 3406, -4017, 4017, -3406, 2276, -799}
};

/* Zigzag scan order to natural row-major coefficient index. */
static const uint8_t jpeg_zigzag[64] = {
    0, 1, 8, 16, 9, 2, 3, 10,
    17, 24, 32, 25, 18, 11, 4, 5,
    12, 19, 26, 33, 40, 48, 41, 34,
    27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36,
    29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46,
    53, 60, 61, 54, 47, 55, 62, 63
};

static int32_t jpeg_clamp_u8(int64_t v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (int32_t)v;
}

static int64_t jpeg_round_shift(int64_t v, unsigned shift) {
    const int64_t half = (int64_t)1 << (shift - 1U);
    if (v >= 0) return (v + half) >> shift;
    return -(((-v) + half) >> shift);
}

/* ---------- reusable YCbCr conversion ---------- */

void bh_jpeg_ycbcr_to_rgb(uint8_t y, uint8_t cb, uint8_t cr,
                          uint8_t *out_r, uint8_t *out_g, uint8_t *out_b) {
    int yy = (int)y;
    int cbb = (int)cb - 128;
    int crr = (int)cr - 128;
    int r = yy + ((91881 * crr + 32768) >> 16);
    int g = yy - ((22554 * cbb + 46802 * crr + 32768) >> 16);
    int b = yy + ((116130 * cbb + 32768) >> 16);
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    *out_r = (uint8_t)r;
    *out_g = (uint8_t)g;
    *out_b = (uint8_t)b;
}

void bh_jpeg_ycbcr_row_to_rgb(const uint8_t *y, const uint8_t *cb,
                              const uint8_t *cr, uint32_t count,
                              uint8_t *out_rgb) {
    if (y == NULL || cb == NULL || cr == NULL || out_rgb == NULL) return;
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t r, g, b;
        bh_jpeg_ycbcr_to_rgb(y[i], cb[i], cr[i], &r, &g, &b);
        out_rgb[i * 3u + 0u] = r;
        out_rgb[i * 3u + 1u] = g;
        out_rgb[i * 3u + 2u] = b;
    }
}

/* ---------- options and error helpers ---------- */

static void jpeg_options_default(bh_jpeg_options_t *o) {
    o->max_width = (uint32_t)BH_JPEG_MAX_DIMENSION;
    o->max_height = (uint32_t)BH_JPEG_MAX_DIMENSION;
    o->max_pixels = (uint64_t)BH_JPEG_MAX_PIXELS;
    o->max_decoded_bytes = (uint64_t)BH_JPEG_MAX_DECODED_BYTES;
    o->max_mcus = (uint32_t)BH_JPEG_MAX_MCUS;
    o->chroma_upsampling = BH_JPEG_CHROMA_BILINEAR;
}

static void jpeg_resolve_options(const bh_jpeg_options_t *in, bh_jpeg_options_t *out) {
    jpeg_options_default(out);
    if (in == NULL) return;
    if (in->max_width != 0U) out->max_width = in->max_width;
    if (in->max_height != 0U) out->max_height = in->max_height;
    if (in->max_pixels != 0U) out->max_pixels = in->max_pixels;
    if (in->max_decoded_bytes != 0U) out->max_decoded_bytes = in->max_decoded_bytes;
    if (in->max_mcus != 0U) out->max_mcus = in->max_mcus;
    if (in->chroma_upsampling == BH_JPEG_CHROMA_NEAREST ||
        in->chroma_upsampling == BH_JPEG_CHROMA_BILINEAR)
        out->chroma_upsampling = in->chroma_upsampling;
}

static void jpeg_fail(jpeg_decoder_t *d, bh_image_status_t st) {
    if (d->err == BH_IMAGE_OK) d->err = st;
}

/* ---------- markers and segments ---------- */

static bh_image_status_t jpeg_read_marker(jpeg_decoder_t *d, uint8_t *marker) {
    if (d->pos >= d->size) return BH_IMAGE_ERR_TRUNCATED;
    if (d->data[d->pos] != 0xFFu) return BH_IMAGE_ERR_MALFORMED;
    while (d->pos < d->size && d->data[d->pos] == 0xFFu) d->pos++;
    if (d->pos >= d->size) return BH_IMAGE_ERR_TRUNCATED;
    uint8_t m = d->data[d->pos++];
    if (m == 0x00u) return BH_IMAGE_ERR_MALFORMED;
    *marker = m;
    return BH_IMAGE_OK;
}

static bh_image_status_t jpeg_read_segment(jpeg_decoder_t *d,
                                           const uint8_t **payload,
                                           size_t *payload_len) {
    if (d->size - d->pos < 2u) return BH_IMAGE_ERR_TRUNCATED;
    uint16_t len = (uint16_t)(((uint16_t)d->data[d->pos] << 8) |
                              (uint16_t)d->data[d->pos + 1u]);
    d->pos += 2u;
    if (len < 2u) return BH_IMAGE_ERR_MALFORMED;
    size_t n = (size_t)len - 2u;
    if (n > d->size - d->pos) return BH_IMAGE_ERR_TRUNCATED;
    *payload = d->data + d->pos;
    *payload_len = n;
    d->pos += n;
    return BH_IMAGE_OK;
}

static uint16_t jpeg_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

/* ---------- header parsing ---------- */

static uint32_t jpeg_bytes_per_pixel(bh_image_pixel_format_t fmt) {
    switch (fmt) {
        case BH_IMAGE_FMT_RGB888: return 3u;
        case BH_IMAGE_FMT_XRGB8888:
        case BH_IMAGE_FMT_ARGB8888:
        case BH_IMAGE_FMT_RGBA8888: return 4u;
        case BH_IMAGE_FMT_RGB565: return 2u;
        case BH_IMAGE_FMT_GRAY8: return 1u;
        default: return 0u;
    }
}

static bh_image_status_t jpeg_build_huff(jpeg_huff_t *t, uint8_t table_class,
                                        const uint8_t counts[16],
                                        const uint8_t *syms, size_t nsyms) {
    uint32_t total = 0;
    t->bits[0] = 0;
    for (uint32_t i = 0; i < 16u; ++i) {
        t->bits[i + 1u] = counts[i];
        total += counts[i];
        if (total > JPEG_MAX_HUFF_SYMBOLS) return BH_IMAGE_ERR_MALFORMED;
    }
    if (total == 0u || total != (uint32_t)nsyms) return BH_IMAGE_ERR_MALFORMED;

    int code = 0;
    for (uint32_t len = 1; len <= 16u; ++len) {
        code += (int)t->bits[len];
        if (code > (1 << len)) return BH_IMAGE_ERR_MALFORMED;
        code <<= 1;
    }

    for (uint32_t i = 0; i < total; ++i) {
        uint8_t s = syms[i];
        if (table_class == 0u) {
            if (s > 11u) return BH_IMAGE_ERR_MALFORMED; /* 8-bit DC categories */
        } else {
            uint8_t run = (uint8_t)(s >> 4);
            uint8_t size = (uint8_t)(s & 15u);
            if (size > 10u) return BH_IMAGE_ERR_MALFORMED; /* 8-bit AC categories */
            if (size == 0u && run != 0u && run != 15u) return BH_IMAGE_ERR_MALFORMED;
        }
        t->symbols[i] = s;
    }
    return BH_IMAGE_OK;
}

static bh_image_status_t jpeg_parse_dqt(jpeg_decoder_t *d,
                                        const uint8_t *p, size_t n) {
    size_t off = 0;
    while (off < n) {
        uint8_t info = p[off++];
        uint8_t pq = (uint8_t)(info >> 4);
        uint8_t tq = (uint8_t)(info & 15u);
        if (pq > 1u || tq > 3u) return BH_IMAGE_ERR_MALFORMED;
        size_t need = 64u * (pq == 0u ? 1u : 2u);
        if (n - off < need) return BH_IMAGE_ERR_TRUNCATED;
        for (uint32_t i = 0; i < 64u; ++i) {
            uint16_t v;
            if (pq == 0u) {
                v = p[off++];
            } else {
                v = jpeg_be16(p + off);
                off += 2u;
            }
            d->quant[tq][jpeg_zigzag[i]] = v;
        }
        d->quant_defined[tq] = 1u;
    }
    return BH_IMAGE_OK;
}

static bh_image_status_t jpeg_parse_dht(jpeg_decoder_t *d,
                                        const uint8_t *p, size_t n) {
    size_t off = 0;
    while (off < n) {
        if (n - off < 17u) return BH_IMAGE_ERR_TRUNCATED;
        uint8_t info = p[off++];
        uint8_t tc = (uint8_t)(info >> 4);
        uint8_t th = (uint8_t)(info & 15u);
        if (tc > 1u || th > 3u) return BH_IMAGE_ERR_MALFORMED;
        const uint8_t *counts = p + off;
        off += 16u;
        uint32_t total = 0;
        for (uint32_t i = 0; i < 16u; ++i) total += counts[i];
        if (total > JPEG_MAX_HUFF_SYMBOLS) return BH_IMAGE_ERR_MALFORMED;
        if (n - off < total) return BH_IMAGE_ERR_TRUNCATED;
        bh_image_status_t st = jpeg_build_huff(tc == 0u ? &d->dc[th] : &d->ac[th],
                                               tc, counts, p + off, total);
        if (st != BH_IMAGE_OK) return st;
        if (tc == 0u) d->dc_defined[th] = 1u;
        else d->ac_defined[th] = 1u;
        off += total;
    }
    return BH_IMAGE_OK;
}

static bh_image_status_t jpeg_parse_sof0(jpeg_decoder_t *d,
                                         const uint8_t *p, size_t n) {
    if (d->seen_sof) return BH_IMAGE_ERR_MALFORMED;
    if (n < 6u) return BH_IMAGE_ERR_TRUNCATED;
    uint8_t precision = p[0];
    if (precision != 8u) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    uint32_t height = jpeg_be16(p + 1);
    uint32_t width = jpeg_be16(p + 3);
    uint32_t ncomp = p[5];
    if (ncomp != 1u && ncomp != 3u) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (n != 6u + 3u * ncomp) return BH_IMAGE_ERR_MALFORMED;
    if (width == 0u || height == 0u) return BH_IMAGE_ERR_DIMENSIONS;
    if (width > d->opts.max_width || height > d->opts.max_height)
        return BH_IMAGE_ERR_DIMENSIONS;
    uint64_t pixels = (uint64_t)width * (uint64_t)height;
    if (pixels > d->opts.max_pixels) return BH_IMAGE_ERR_BUDGET_EXCEEDED;

    d->width = width;
    d->height = height;
    d->ncomp = ncomp;
    for (uint32_t i = 0; i < ncomp; ++i) {
        const uint8_t *cp = p + 6u + 3u * i;
        jpeg_component_t *c = &d->comp[i];
        c->id = cp[0];
        c->h = (uint8_t)(cp[1] >> 4);
        c->v = (uint8_t)(cp[1] & 15u);
        c->tq = cp[2];
        c->td = 0u;
        c->ta = 0u;
        c->pred = 0;
        if (c->h == 0u || c->h > 4u || c->v == 0u || c->v > 4u)
            return BH_IMAGE_ERR_MALFORMED;
        if (c->tq > 3u) return BH_IMAGE_ERR_MALFORMED;
        for (uint32_t j = 0; j < i; ++j) {
            if (d->comp[j].id == c->id) return BH_IMAGE_ERR_MALFORMED;
        }
    }

    if (ncomp == 1u) {
        if (d->comp[0].h != 1u || d->comp[0].v != 1u)
            return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    } else {
        uint8_t yh = d->comp[0].h;
        uint8_t yv = d->comp[0].v;
        if (!((yh == 1u && yv == 1u) || (yh == 2u && yv == 1u) ||
              (yh == 2u && yv == 2u)))
            return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
        if (d->comp[1].h != 1u || d->comp[1].v != 1u ||
            d->comp[2].h != 1u || d->comp[2].v != 1u)
            return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    }

    d->max_h = 1u;
    d->max_v = 1u;
    for (uint32_t i = 0; i < ncomp; ++i) {
        if (d->comp[i].h > d->max_h) d->max_h = d->comp[i].h;
        if (d->comp[i].v > d->max_v) d->max_v = d->comp[i].v;
    }
    uint32_t mcu_pw = 8u * d->max_h;
    uint32_t mcu_ph = 8u * d->max_v;
    d->mcu_cols = (width + mcu_pw - 1u) / mcu_pw;
    d->mcu_rows = (height + mcu_ph - 1u) / mcu_ph;
    uint64_t mcus = (uint64_t)d->mcu_cols * (uint64_t)d->mcu_rows;
    if (mcus == 0u || mcus > (uint64_t)d->opts.max_mcus)
        return BH_IMAGE_ERR_BUDGET_EXCEEDED;

    bh_image_pixel_format_t fmt = d->out_format;
    if (fmt == BH_IMAGE_FMT_UNKNOWN)
        fmt = (ncomp == 1u) ? BH_IMAGE_FMT_GRAY8 : BH_IMAGE_FMT_RGB888;
    uint32_t bpp = jpeg_bytes_per_pixel(fmt);
    if (bpp == 0u) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    uint64_t out_bytes = pixels * (uint64_t)bpp;
    if (out_bytes > d->opts.max_decoded_bytes) return BH_IMAGE_ERR_BUDGET_EXCEEDED;
    d->out_format = fmt;
    d->seen_sof = 1u;
    return BH_IMAGE_OK;
}

/* ---------- entropy bit reader ---------- */

static int jpeg_fill_bits(jpeg_decoder_t *d, uint32_t need) {
    while (d->bitcnt < need) {
        if (d->pos >= d->size) {
            jpeg_fail(d, BH_IMAGE_ERR_TRUNCATED);
            return 0;
        }
        uint8_t b = d->data[d->pos++];
        if (b == 0xFFu) {
            if (d->pos >= d->size) {
                jpeg_fail(d, BH_IMAGE_ERR_TRUNCATED);
                return 0;
            }
            uint8_t next = d->data[d->pos];
            if (next == 0x00u) {
                d->pos++;
            } else {
                /* A marker interrupted the entropy-coded segment. */
                jpeg_fail(d, BH_IMAGE_ERR_MALFORMED);
                return 0;
            }
        }
        d->bitbuf = (d->bitbuf << 8) | (uint32_t)b;
        d->bitcnt = (uint8_t)(d->bitcnt + 8u);
    }
    return 1;
}

static int jpeg_get_bits(jpeg_decoder_t *d, uint32_t n, int32_t *out) {
    if (n == 0u) { *out = 0; return 1; }
    if (n > 16u) { jpeg_fail(d, BH_IMAGE_ERR_MALFORMED); return 0; }
    if (!jpeg_fill_bits(d, n)) return 0;
    uint32_t mask = (1u << n) - 1u;
    *out = (int32_t)((uint32_t)(d->bitbuf >> (d->bitcnt - n)) & mask);
    d->bitcnt = (uint8_t)(d->bitcnt - n);
    if (d->bitcnt == 0u) d->bitbuf = 0;
    return 1;
}

static int jpeg_get_bit(jpeg_decoder_t *d, int32_t *bit) {
    if (d->bitcnt == 0u) {
        if (!jpeg_fill_bits(d, 1u)) return 0;
    }
    d->bitcnt--;
    *bit = (int32_t)((d->bitbuf >> d->bitcnt) & 1u);
    if (d->bitcnt == 0u) d->bitbuf = 0;
    return 1;
}

static int jpeg_huffman_decode(jpeg_decoder_t *d, const jpeg_huff_t *t, uint8_t *sym) {
    int code = 0;
    int first = 0;
    int index = 0;
    for (uint32_t len = 1; len <= 16u; ++len) {
        int32_t bit = 0;
        if (!jpeg_get_bit(d, &bit)) return 0;
        code = (code << 1) | (int)bit;
        int count = (int)t->bits[len];
        if (code - first < count) {
            *sym = t->symbols[index + (code - first)];
            return 1;
        }
        index += count;
        first = (first + count) << 1;
    }
    jpeg_fail(d, BH_IMAGE_ERR_MALFORMED);
    return 0;
}

static int32_t jpeg_extend(int32_t v, uint32_t s) {
    if (s == 0u) return 0;
    int32_t vt = (int32_t)1 << (s - 1u);
    if (v < vt) v -= (((int32_t)1 << s) - 1);
    return v;
}

/* ---------- IDCT and block decode ---------- */

static void jpeg_idct_block(const int32_t coeff[64], uint8_t *plane,
                            uint32_t stride, uint32_t block_x, uint32_t block_y) {
    int64_t tmp[64];
    for (uint32_t v = 0; v < 8u; ++v) {
        for (uint32_t x = 0; x < 8u; ++x) {
            int64_t sum = 0;
            for (uint32_t u = 0; u < 8u; ++u) {
                sum += (int64_t)coeff[v * 8u + u] * (int64_t)jpeg_idct_k[u][x];
            }
            tmp[v * 8u + x] = sum;
        }
    }
    for (uint32_t y = 0; y < 8u; ++y) {
        for (uint32_t x = 0; x < 8u; ++x) {
            int64_t sum = 0;
            for (uint32_t v = 0; v < 8u; ++v) {
                sum += tmp[v * 8u + x] * (int64_t)jpeg_idct_k[v][y];
            }
            int64_t val = jpeg_round_shift(sum, 26u) + 128;
            plane[(block_y + y) * stride + (block_x + x)] =
                (uint8_t)jpeg_clamp_u8(val);
        }
    }
}

static int jpeg_decode_block(jpeg_decoder_t *d, jpeg_component_t *c,
                             uint8_t *plane, uint32_t stride,
                             uint32_t block_x, uint32_t block_y) {
    for (uint32_t zi = 0; zi < 64u; ++zi) d->coeff[zi] = 0;

    uint8_t sym = 0;
    if (!jpeg_huffman_decode(d, &d->dc[c->td], &sym)) return 0;
    if (sym > 11u) { jpeg_fail(d, BH_IMAGE_ERR_MALFORMED); return 0; }
    int32_t diff_bits = 0;
    if (!jpeg_get_bits(d, sym, &diff_bits)) return 0;
    int32_t diff = jpeg_extend(diff_bits, sym);
    int64_t pred = (int64_t)c->pred + (int64_t)diff;
    if (pred < -32768 || pred > 32767) {
        jpeg_fail(d, BH_IMAGE_ERR_OVERFLOW);
        return 0;
    }
    c->pred = (int32_t)pred;
    uint32_t dq = (uint32_t)d->quant[c->tq][0];
    int64_t dc = (int64_t)c->pred * (int64_t)dq;
    if (dc > 2147483647LL || dc < -2147483648LL) {
        jpeg_fail(d, BH_IMAGE_ERR_OVERFLOW);
        return 0;
    }
    d->coeff[0] = (int32_t)dc;

    uint32_t k = 1u;
    while (k < 64u) {
        if (!jpeg_huffman_decode(d, &d->ac[c->ta], &sym)) return 0;
        uint32_t run = (uint32_t)(sym >> 4);
        uint32_t size = (uint32_t)(sym & 15u);
        if (size == 0u) {
            if (run == 0u) break; /* EOB */
            if (run != 15u) { jpeg_fail(d, BH_IMAGE_ERR_MALFORMED); return 0; }
            k += 16u;
            if (k > 64u) { jpeg_fail(d, BH_IMAGE_ERR_MALFORMED); return 0; }
        } else {
            k += run;
            if (k > 63u) { jpeg_fail(d, BH_IMAGE_ERR_MALFORMED); return 0; }
            int32_t valbits = 0;
            if (!jpeg_get_bits(d, size, &valbits)) return 0;
            int32_t val = jpeg_extend(valbits, size);
            uint32_t nat = jpeg_zigzag[k];
            uint32_t qv = (uint32_t)d->quant[c->tq][nat];
            int64_t prod = (int64_t)val * (int64_t)qv;
            if (prod > 2147483647LL || prod < -2147483648LL) {
                jpeg_fail(d, BH_IMAGE_ERR_OVERFLOW);
                return 0;
            }
            d->coeff[nat] = (int32_t)prod;
            k++;
        }
    }

    jpeg_idct_block(d->coeff, plane, stride, block_x, block_y);
    return 1;
}

/* ---------- pixel output ---------- */

static void jpeg_write_pixel(bh_image_pixel_format_t fmt, uint8_t *p,
                             uint8_t r, uint8_t g, uint8_t b) {
    switch (fmt) {
        case BH_IMAGE_FMT_RGB888:
            p[0] = r; p[1] = g; p[2] = b;
            break;
        case BH_IMAGE_FMT_XRGB8888:
            p[0] = b; p[1] = g; p[2] = r; p[3] = 0u;
            break;
        case BH_IMAGE_FMT_ARGB8888:
        case BH_IMAGE_FMT_RGBA8888:
            if (fmt == BH_IMAGE_FMT_RGBA8888) {
                p[0] = r; p[1] = g; p[2] = b; p[3] = 255u;
            } else {
                p[0] = b; p[1] = g; p[2] = r; p[3] = 255u;
            }
            break;
        case BH_IMAGE_FMT_RGB565: {
            uint16_t v = (uint16_t)(((uint16_t)(r >> 3) << 11) |
                                    ((uint16_t)(g >> 2) << 5) |
                                    (uint16_t)(b >> 3));
            p[0] = (uint8_t)(v & 0xFFu);
            p[1] = (uint8_t)(v >> 8);
            break;
        }
        case BH_IMAGE_FMT_GRAY8: {
            uint16_t y = (uint16_t)((r * 77u + g * 150u + b * 29u) >> 8);
            p[0] = (uint8_t)y;
            break;
        }
        default:
            break;
    }
}

static uint8_t jpeg_hsample_nearest(const uint8_t *row, uint32_t plane_w,
                                    uint32_t x, uint32_t rx) {
    uint32_t sx = x / rx;
    if (sx >= plane_w) sx = plane_w - 1u;
    return row[sx];
}

static uint8_t jpeg_hsample(const uint8_t *row, uint32_t plane_w,
                            uint32_t x, uint32_t rx) {
    if (rx == 1u) {
        uint32_t sx = x;
        if (sx >= plane_w) sx = plane_w - 1u;
        return row[sx];
    }
    int32_t fx = (int32_t)((2 * (int64_t)x + 1 - (int64_t)rx) * 128) /
                 (int32_t)(2u * rx);
    if (fx < 0) fx = 0;
    uint32_t x0 = (uint32_t)fx >> 7;
    uint32_t ax = (uint32_t)fx & 127u;
    if (x0 >= plane_w) { x0 = plane_w - 1u; ax = 0u; }
    uint32_t x1 = (x0 + 1u < plane_w) ? x0 + 1u : x0;
    return (uint8_t)(((uint32_t)row[x0] * (128u - ax) +
                      (uint32_t)row[x1] * ax) >> 7);
}

/* ---------- scan decode ---------- */

static size_t jpeg_align8(size_t v) {
    return (v + 7u) & ~(size_t)7u;
}

size_t bh_jpeg_workspace_size(uint32_t width, uint32_t height) {
    if (width == 0u || height == 0u) return 0u;
    if (width > BH_JPEG_MAX_DIMENSION || height > BH_JPEG_MAX_DIMENSION) {
        /* Still report a bounded value; decode limits reject the frame. */
    }
    uint64_t padded = ((uint64_t)width + 15u) & ~(uint64_t)15u;
    uint64_t total = (uint64_t)jpeg_align8(sizeof(jpeg_decoder_t));
    total += padded * 25u; /* worst-case MCU-row band (4:2:0) + previous rows */
    total += (uint64_t)width; /* pending luma row */
    total += 64u;
    if (total > (uint64_t)(size_t)-1) return 0u;
    return (size_t)total;
}

static int jpeg_consume_restart(jpeg_decoder_t *d) {
    d->bitbuf = 0;
    d->bitcnt = 0;
    if (d->pos >= d->size) {
        jpeg_fail(d, BH_IMAGE_ERR_TRUNCATED);
        return 0;
    }
    while (d->pos + 1u < d->size &&
           d->data[d->pos] == 0xFFu && d->data[d->pos + 1u] == 0xFFu)
        d->pos++;
    if (d->size - d->pos < 2u) {
        jpeg_fail(d, BH_IMAGE_ERR_TRUNCATED);
        return 0;
    }
    if (d->data[d->pos] != 0xFFu) {
        jpeg_fail(d, BH_IMAGE_ERR_MALFORMED);
        return 0;
    }
    uint8_t marker = d->data[d->pos + 1u];
    d->pos += 2u;
    if (marker != (uint8_t)(JPEG_MARKER_RST0 + d->next_rst)) {
        jpeg_fail(d, BH_IMAGE_ERR_MALFORMED);
        return 0;
    }
    d->next_rst = (uint32_t)((d->next_rst + 1u) & 7u);
    for (uint32_t i = 0; i < d->ncomp; ++i) d->comp[i].pred = 0;
    return 1;
}

static void jpeg_emit_row(jpeg_decoder_t *d, uint8_t *out_pixels,
                          size_t out_stride, uint32_t out_bpp,
                          uint32_t gy, const uint8_t *luma_row,
                          const uint8_t *cb_a, const uint8_t *cb_b,
                          const uint8_t *cr_a, const uint8_t *cr_b,
                          uint32_t wy, uint32_t plane_w) {
    uint8_t *dst_row = out_pixels + (size_t)gy * out_stride;
    if (d->out_format == BH_IMAGE_FMT_GRAY8) {
        for (uint32_t x = 0; x < d->width; ++x) dst_row[x] = luma_row[x];
        return;
    }
    if (d->ncomp == 1u) {
        for (uint32_t x = 0; x < d->width; ++x) {
            uint8_t yy = luma_row[x];
            jpeg_write_pixel(d->out_format, dst_row + (size_t)x * out_bpp,
                             yy, yy, yy);
        }
        return;
    }
    uint32_t rx = (uint32_t)d->comp[0].h / (uint32_t)d->comp[1].h;
    int nearest = (d->opts.chroma_upsampling == BH_JPEG_CHROMA_NEAREST);
    for (uint32_t x = 0; x < d->width; ++x) {
        uint8_t yy = luma_row[x];
        uint32_t cba, cbb, cra, crb;
        if (nearest) {
            cba = cbb = jpeg_hsample_nearest(cb_a, plane_w, x, rx);
            cra = crb = jpeg_hsample_nearest(cr_a, plane_w, x, rx);
        } else {
            cba = jpeg_hsample(cb_a, plane_w, x, rx);
            cbb = jpeg_hsample(cb_b, plane_w, x, rx);
            cra = jpeg_hsample(cr_a, plane_w, x, rx);
            crb = jpeg_hsample(cr_b, plane_w, x, rx);
        }
        uint8_t cb = (uint8_t)((cba * (128u - wy) + cbb * wy) >> 7);
        uint8_t cr = (uint8_t)((cra * (128u - wy) + crb * wy) >> 7);
        uint8_t r, g, b;
        bh_jpeg_ycbcr_to_rgb(yy, cb, cr, &r, &g, &b);
        jpeg_write_pixel(d->out_format, dst_row + (size_t)x * out_bpp, r, g, b);
    }
}

static int jpeg_decode_scan(jpeg_decoder_t *d, void *out_pixels, size_t out_size) {
    uint32_t out_bpp = jpeg_bytes_per_pixel(d->out_format);
    if (out_bpp == 0u) { jpeg_fail(d, BH_IMAGE_ERR_UNSUPPORTED_FORMAT); return 0; }
    size_t out_stride = (size_t)d->width * (size_t)out_bpp;
    uint64_t out_total = (uint64_t)out_stride * (uint64_t)d->height;
    if (out_total > (uint64_t)out_size) {
        jpeg_fail(d, BH_IMAGE_ERR_BUFFER_TOO_SMALL);
        return 0;
    }

    uint32_t mcu_ph = 8u * d->max_v;
    uint32_t total_mcus = d->mcu_cols * d->mcu_rows;

    /* Carve MCU-row band planes and scanline helpers from caller workspace. */
    uint8_t *band[BH_JPEG_MAX_COMPONENTS] = {NULL, NULL, NULL};
    uint32_t stride[BH_JPEG_MAX_COMPONENTS] = {0u, 0u, 0u};
    uint32_t band_h[BH_JPEG_MAX_COMPONENTS] = {0u, 0u, 0u};
    size_t off = 0u;
    for (uint32_t ci = 0; ci < d->ncomp; ++ci) {
        stride[ci] = d->mcu_cols * 8u * (uint32_t)d->comp[ci].h;
        band_h[ci] = 8u * (uint32_t)d->comp[ci].v;
        size_t bytes = (size_t)stride[ci] * (size_t)band_h[ci];
        if (bytes > d->arena_size || off > d->arena_size - bytes) {
            jpeg_fail(d, BH_IMAGE_ERR_BUFFER_TOO_SMALL);
            return 0;
        }
        band[ci] = d->arena + off;
        off += bytes;
    }
    uint8_t *prev_cb = NULL, *prev_cr = NULL, *pending_y = NULL;
    uint32_t chroma_plane_w = 0u;
    uint32_t ratio_y = 1u;
    if (d->ncomp == 3u) {
        ratio_y = (uint32_t)d->comp[0].v / (uint32_t)d->comp[1].v;
        chroma_plane_w = stride[1];
        if (ratio_y == 2u) {
            size_t prev_bytes = (size_t)stride[1] + (size_t)stride[2];
            if (prev_bytes > d->arena_size || off > d->arena_size - prev_bytes) {
                jpeg_fail(d, BH_IMAGE_ERR_BUFFER_TOO_SMALL);
                return 0;
            }
            prev_cb = d->arena + off;
            off += (size_t)stride[1];
            prev_cr = d->arena + off;
            off += (size_t)stride[2];
            if ((size_t)d->width > d->arena_size || off > d->arena_size - (size_t)d->width) {
                jpeg_fail(d, BH_IMAGE_ERR_BUFFER_TOO_SMALL);
                return 0;
            }
            pending_y = d->arena + off;
            off += (size_t)d->width;
        }
    }

    uint32_t mcu_index = 0u;
    d->next_rst = 0u;
    int has_prev_chroma = 0;
    int has_pending_prev = 0;

    for (uint32_t mr = 0; mr < d->mcu_rows; ++mr) {
        for (uint32_t mc = 0; mc < d->mcu_cols; ++mc) {
            for (uint32_t ci = 0; ci < d->ncomp; ++ci) {
                jpeg_component_t *c = &d->comp[ci];
                for (uint32_t bv = 0; bv < c->v; ++bv) {
                    for (uint32_t bh = 0; bh < c->h; ++bh) {
                        uint32_t block_x = mc * 8u * (uint32_t)c->h + bh * 8u;
                        uint32_t block_y = bv * 8u;
                        if (!jpeg_decode_block(d, c, band[ci], stride[ci],
                                               block_x, block_y))
                            return 0;
                    }
                }
            }
            mcu_index++;
            d->mcus_decoded++;
            if (d->restart_interval != 0u &&
                (mcu_index % d->restart_interval) == 0u &&
                mcu_index < total_mcus) {
                if (!jpeg_consume_restart(d)) return 0;
            }
        }

        uint32_t base_y = mr * mcu_ph;

        if (d->ncomp == 1u) {
            for (uint32_t yl = 0; yl < mcu_ph; ++yl) {
                uint32_t gy = base_y + yl;
                if (gy >= d->height) break;
                const uint8_t *lrow = band[0] + (size_t)yl * stride[0];
                jpeg_emit_row(d, out_pixels, out_stride, out_bpp, gy, lrow,
                              NULL, NULL, NULL, NULL, 0u, 0u);
            }
        } else {
            int nearest = (d->opts.chroma_upsampling == BH_JPEG_CHROMA_NEAREST);
            if (ratio_y == 2u && has_pending_prev) {
                uint32_t gy = base_y - 1u;
                if (gy < d->height) {
                    jpeg_emit_row(d, out_pixels, out_stride, out_bpp, gy,
                                  pending_y,
                                  prev_cb, nearest ? prev_cb : band[1],
                                  prev_cr, nearest ? prev_cr : band[2],
                                  nearest ? 0u : 32u, chroma_plane_w);
                }
                has_pending_prev = 0;
            }
            for (uint32_t yl = 0; yl < mcu_ph; ++yl) {
                uint32_t gy = base_y + yl;
                if (gy >= d->height) break;
                if (ratio_y == 2u && yl == mcu_ph - 1u &&
                    (mr + 1u) < d->mcu_rows) {
                    const uint8_t *lrow = band[0] + (size_t)yl * stride[0];
                    for (uint32_t x = 0; x < d->width; ++x) pending_y[x] = lrow[x];
                    has_pending_prev = 1;
                    continue;
                }
                const uint8_t *lrow = band[0] + (size_t)yl * stride[0];
                const uint8_t *cb_a = NULL, *cb_b = NULL;
                const uint8_t *cr_a = NULL, *cr_b = NULL;
                uint32_t wy = 0u;
                if (nearest) {
                    uint32_t cr = yl / ratio_y;
                    if (cr >= band_h[1]) cr = band_h[1] - 1u;
                    cb_a = cb_b = band[1] + (size_t)cr * stride[1];
                    cr_a = cr_b = band[2] + (size_t)cr * stride[2];
                } else if (ratio_y == 1u) {
                    uint32_t cr = (yl < band_h[1]) ? yl : band_h[1] - 1u;
                    cb_a = cb_b = band[1] + (size_t)cr * stride[1];
                    cr_a = cr_b = band[2] + (size_t)cr * stride[2];
                } else if (yl == 0u) {
                    if (has_prev_chroma) {
                        cb_a = prev_cb; cb_b = band[1];
                        cr_a = prev_cr; cr_b = band[2];
                        wy = 96u;
                    } else {
                        cb_a = cb_b = band[1];
                        cr_a = cr_b = band[2];
                    }
                } else if ((yl & 1u) == 0u) {
                    uint32_t j = yl >> 1;
                    uint32_t rb = (j < band_h[1]) ? j : band_h[1] - 1u;
                    uint32_t ra = (rb > 0u) ? rb - 1u : 0u;
                    cb_a = band[1] + (size_t)ra * stride[1];
                    cb_b = band[1] + (size_t)rb * stride[1];
                    cr_a = band[2] + (size_t)ra * stride[2];
                    cr_b = band[2] + (size_t)rb * stride[2];
                    wy = 96u;
                } else {
                    uint32_t j = yl >> 1;
                    uint32_t ra = (j < band_h[1]) ? j : band_h[1] - 1u;
                    uint32_t rb = ra + 1u;
                    if (rb >= band_h[1]) { rb = ra; wy = 0u; }
                    else wy = 32u;
                    cb_a = band[1] + (size_t)ra * stride[1];
                    cb_b = band[1] + (size_t)rb * stride[1];
                    cr_a = band[2] + (size_t)ra * stride[2];
                    cr_b = band[2] + (size_t)rb * stride[2];
                }
                jpeg_emit_row(d, out_pixels, out_stride, out_bpp, gy, lrow,
                              cb_a, cb_b, cr_a, cr_b, wy, chroma_plane_w);
            }
            if (ratio_y == 2u) {
                uint32_t last_cr = band_h[1] - 1u;
                const uint8_t *src_cb = band[1] + (size_t)last_cr * stride[1];
                const uint8_t *src_cr = band[2] + (size_t)last_cr * stride[2];
                for (uint32_t x = 0; x < stride[1]; ++x) prev_cb[x] = src_cb[x];
                for (uint32_t x = 0; x < stride[2]; ++x) prev_cr[x] = src_cr[x];
                has_prev_chroma = 1;
            }
        }
    }
    return d->err == BH_IMAGE_OK;
}

static bh_image_status_t jpeg_parse_sos(jpeg_decoder_t *d, const uint8_t *p,
                                        size_t n, void *out_pixels,
                                        size_t out_size) {
    if (!d->seen_sof) return BH_IMAGE_ERR_MALFORMED;
    if (d->seen_sos) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (n < 1u) return BH_IMAGE_ERR_TRUNCATED;
    uint32_t ns = p[0];
    if (ns != d->ncomp) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (n != 4u + 2u * ns) return BH_IMAGE_ERR_MALFORMED;
    uint8_t seen[BH_JPEG_MAX_COMPONENTS] = {0u, 0u, 0u};
    for (uint32_t i = 0; i < ns; ++i) {
        uint8_t cid = p[1u + 2u * i];
        uint8_t tables = p[2u + 2u * i];
        uint8_t td = (uint8_t)(tables >> 4);
        uint8_t ta = (uint8_t)(tables & 15u);
        if (td > 3u || ta > 3u) return BH_IMAGE_ERR_MALFORMED;
        int found = -1;
        for (uint32_t j = 0; j < d->ncomp; ++j) {
            if (d->comp[j].id == cid) { found = (int)j; break; }
        }
        if (found < 0 || seen[found]) return BH_IMAGE_ERR_MALFORMED;
        seen[found] = 1u;
        d->comp[found].td = td;
        d->comp[found].ta = ta;
    }
    uint8_t ss = p[1u + 2u * ns];
    uint8_t se = p[2u + 2u * ns];
    uint8_t ahal = p[3u + 2u * ns];
    if (ss != 0u || se != 63u || ahal != 0u) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    for (uint32_t i = 0; i < d->ncomp; ++i) {
        jpeg_component_t *c = &d->comp[i];
        if (!d->quant_defined[c->tq]) return BH_IMAGE_ERR_MALFORMED;
        if (!d->dc_defined[c->td] || !d->ac_defined[c->ta]) return BH_IMAGE_ERR_MALFORMED;
    }
    d->scan_active = 1u;
    d->seen_sos = 1u;
    if (!jpeg_decode_scan(d, out_pixels, out_size)) {
        return d->err != BH_IMAGE_OK ? d->err : BH_IMAGE_ERR_MALFORMED;
    }
    d->scan_active = 0u;
    return BH_IMAGE_OK;
}

/* ---------- public decode ---------- */

bh_image_status_t bh_jpeg_decode(const uint8_t *data, size_t size,
                                 bh_image_pixel_format_t requested_format,
                                 void *out_pixels, size_t out_size,
                                 void *workspace, size_t workspace_size,
                                 const bh_jpeg_options_t *options,
                                 bh_image_desc_t *out_desc) {
    if (data == NULL || out_pixels == NULL || workspace == NULL)
        return BH_IMAGE_ERR_INVALID_ARGUMENT;
    if (((uintptr_t)workspace & 7u) != 0u) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    size_t state_size = jpeg_align8(sizeof(jpeg_decoder_t));
    if (workspace_size < state_size) return BH_IMAGE_ERR_BUFFER_TOO_SMALL;
    if (size < 2u) return BH_IMAGE_ERR_TRUNCATED;
    if (data[0] != 0xFFu || data[1] != JPEG_MARKER_SOI)
        return BH_IMAGE_ERR_MALFORMED;
    if (requested_format != BH_IMAGE_FMT_UNKNOWN &&
        jpeg_bytes_per_pixel(requested_format) == 0u)
        return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;

    jpeg_decoder_t *d = (jpeg_decoder_t *)workspace;
    for (size_t zi = 0; zi < sizeof(*d); ++zi) ((uint8_t *)d)[zi] = 0u;
    d->arena = (uint8_t *)workspace + state_size;
    d->arena_size = workspace_size - state_size;
    d->data = data;
    d->size = size;
    d->pos = 2u;
    d->out_format = requested_format;
    jpeg_resolve_options(options, &d->opts);

    while (d->pos < d->size && !d->seen_eoi) {
        uint8_t marker = 0;
        bh_image_status_t st = jpeg_read_marker(d, &marker);
        if (st != BH_IMAGE_OK) return st;
        if (d->seen_sos) {
            if (marker == JPEG_MARKER_EOI) { d->seen_eoi = 1u; break; }
            return BH_IMAGE_ERR_MALFORMED;
        }
        switch (marker) {
            case JPEG_MARKER_SOI:
                return BH_IMAGE_ERR_MALFORMED;
            case JPEG_MARKER_EOI:
                return BH_IMAGE_ERR_MALFORMED; /* EOI before scan */
            case JPEG_MARKER_SOF0: {
                const uint8_t *p = NULL;
                size_t n = 0;
                st = jpeg_read_segment(d, &p, &n);
                if (st != BH_IMAGE_OK) return st;
                st = jpeg_parse_sof0(d, p, n);
                if (st != BH_IMAGE_OK) return st;
                break;
            }
            case JPEG_MARKER_SOF1:
            case JPEG_MARKER_SOF2:
            case JPEG_MARKER_SOF3:
            case JPEG_MARKER_SOF5:
            case JPEG_MARKER_SOF6:
            case JPEG_MARKER_SOF7:
            case JPEG_MARKER_SOF9:
            case JPEG_MARKER_SOF10:
            case JPEG_MARKER_SOF11:
            case JPEG_MARKER_SOF13:
            case JPEG_MARKER_SOF14:
            case JPEG_MARKER_SOF15:
            case JPEG_MARKER_DAC:
            case JPEG_MARKER_JPG:
            case JPEG_MARKER_DNL:
                return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
            case JPEG_MARKER_DQT: {
                const uint8_t *p = NULL;
                size_t n = 0;
                st = jpeg_read_segment(d, &p, &n);
                if (st != BH_IMAGE_OK) return st;
                st = jpeg_parse_dqt(d, p, n);
                if (st != BH_IMAGE_OK) return st;
                break;
            }
            case JPEG_MARKER_DHT: {
                const uint8_t *p = NULL;
                size_t n = 0;
                st = jpeg_read_segment(d, &p, &n);
                if (st != BH_IMAGE_OK) return st;
                st = jpeg_parse_dht(d, p, n);
                if (st != BH_IMAGE_OK) return st;
                break;
            }
            case JPEG_MARKER_DRI: {
                const uint8_t *p = NULL;
                size_t n = 0;
                st = jpeg_read_segment(d, &p, &n);
                if (st != BH_IMAGE_OK) return st;
                if (n != 2u) return BH_IMAGE_ERR_MALFORMED;
                d->restart_interval = jpeg_be16(p);
                break;
            }
            case JPEG_MARKER_SOS: {
                const uint8_t *p = NULL;
                size_t n = 0;
                st = jpeg_read_segment(d, &p, &n);
                if (st != BH_IMAGE_OK) return st;
                st = jpeg_parse_sos(d, p, n, out_pixels, out_size);
                if (st != BH_IMAGE_OK) return st;
                break;
            }
            default:
                if ((marker >= JPEG_MARKER_APP0 && marker <= JPEG_MARKER_APP15) ||
                    marker == JPEG_MARKER_COM) {
                    const uint8_t *p = NULL;
                    size_t n = 0;
                    st = jpeg_read_segment(d, &p, &n);
                    if (st != BH_IMAGE_OK) return st;
                } else if (marker >= JPEG_MARKER_RST0 && marker <= JPEG_MARKER_RST7) {
                    return BH_IMAGE_ERR_MALFORMED;
                } else {
                    return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
                }
                break;
        }
    }

    if (!d->seen_eoi) return BH_IMAGE_ERR_TRUNCATED;
    if (!d->seen_sof || !d->seen_sos) return BH_IMAGE_ERR_MALFORMED;

    if (out_desc != NULL) {
        out_desc->width = d->width;
        out_desc->height = d->height;
        out_desc->format = d->out_format;
    }
    return BH_IMAGE_OK;
}

/* ---------- public identify ---------- */

bh_image_status_t bh_jpeg_identify(const uint8_t *data, size_t size,
                                   const bh_jpeg_options_t *options,
                                   bh_image_desc_t *out_desc) {
    if (data == NULL || out_desc == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    if (size < 2u) return BH_IMAGE_ERR_TRUNCATED;
    if (data[0] != 0xFFu || data[1] != JPEG_MARKER_SOI)
        return BH_IMAGE_ERR_MALFORMED;

    bh_jpeg_options_t opts;
    jpeg_resolve_options(options, &opts);
    jpeg_decoder_t d;
    for (size_t zi = 0; zi < sizeof(d); ++zi) ((uint8_t *)&d)[zi] = 0u;
    d.data = data;
    d.size = size;
    d.pos = 2u;
    d.opts = opts;
    d.out_format = BH_IMAGE_FMT_UNKNOWN;
    d.width = 0;
    d.height = 0;
    d.ncomp = 0;

    while (d.pos < d.size) {
        uint8_t marker = 0;
        bh_image_status_t st = jpeg_read_marker(&d, &marker);
        if (st != BH_IMAGE_OK) return st;
        switch (marker) {
            case JPEG_MARKER_SOF0: {
                const uint8_t *p = NULL;
                size_t n = 0;
                st = jpeg_read_segment(&d, &p, &n);
                if (st != BH_IMAGE_OK) return st;
                st = jpeg_parse_sof0(&d, p, n);
                if (st != BH_IMAGE_OK) return st;
                out_desc->width = d.width;
                out_desc->height = d.height;
                out_desc->format = (d.ncomp == 1u) ? BH_IMAGE_FMT_GRAY8 : BH_IMAGE_FMT_RGB888;
                return BH_IMAGE_OK;
            }
            case JPEG_MARKER_SOF1:
            case JPEG_MARKER_SOF2:
            case JPEG_MARKER_SOF3:
            case JPEG_MARKER_SOF5:
            case JPEG_MARKER_SOF6:
            case JPEG_MARKER_SOF7:
            case JPEG_MARKER_SOF9:
            case JPEG_MARKER_SOF10:
            case JPEG_MARKER_SOF11:
            case JPEG_MARKER_SOF13:
            case JPEG_MARKER_SOF14:
            case JPEG_MARKER_SOF15:
            case JPEG_MARKER_DAC:
            case JPEG_MARKER_JPG:
                return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
            case JPEG_MARKER_SOI:
            case JPEG_MARKER_EOI:
            case JPEG_MARKER_SOS:
                return BH_IMAGE_ERR_MALFORMED;
            default: {
                const uint8_t *p = NULL;
                size_t n = 0;
                st = jpeg_read_segment(&d, &p, &n);
                if (st != BH_IMAGE_OK) return st;
                (void)p;
                (void)n;
                break;
            }
        }
    }
    return BH_IMAGE_ERR_TRUNCATED;
}
