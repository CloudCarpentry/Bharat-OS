/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "jpeg.h"

static uint8_t *read_file(const char *path, size_t *out_size) {
    FILE *f = fopen(path, "rb");
    assert(f != NULL);
    assert(fseek(f, 0, SEEK_END) == 0);
    long sz = ftell(f);
    assert(sz > 0);
    assert(fseek(f, 0, SEEK_SET) == 0);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    assert(buf != NULL);
    assert(fread(buf, 1, (size_t)sz, f) == (size_t)sz);
    fclose(f);
    *out_size = (size_t)sz;
    return buf;
}

/* Find a marker code byte (not including the leading 0xFF) before SOS. */
static int find_marker_offset(const uint8_t *data, size_t size, uint8_t marker,
                              size_t *out) {
    size_t pos = 2;
    while (pos + 1 < size) {
        if (data[pos] != 0xFF) return 0;
        while (pos < size && data[pos] == 0xFF) pos++;
        if (pos >= size) return 0;
        uint8_t m = data[pos];
        size_t mpos = pos;
        pos++;
        if (m == marker) { *out = mpos; return 1; }
        if (m == 0xD8 || m == 0xD9) continue;
        if (m == 0xDA) return 0;
        if (pos + 2 > size) return 0;
        uint16_t len = (uint16_t)(((uint16_t)data[pos] << 8) | data[pos + 1]);
        if (len < 2 || pos + len > size) return 0;
        pos += len;
    }
    return 0;
}

static size_t find_sos_scan_start(const uint8_t *data, size_t size) {
    size_t off = 0;
    assert(find_marker_offset(data, size, 0xDA, &off));
    uint16_t len = (uint16_t)(((uint16_t)data[off + 1] << 8) | data[off + 2]);
    return off + 1 + (size_t)len;
}

typedef struct {
    const char *name;
    uint32_t w;
    uint32_t h;
    bh_image_pixel_format_t native_fmt;
    int rgb_tol;
} fixture_t;

static const fixture_t fixtures[] = {
    {"jpeg_gray_17x13", 17, 13, BH_IMAGE_FMT_GRAY8, 2},
    {"jpeg_gray_17x13_restart", 17, 13, BH_IMAGE_FMT_GRAY8, 2},
    {"jpeg_rgb_4x3_444", 4, 3, BH_IMAGE_FMT_RGB888, 2},
    {"jpeg_rgb_17x13_422", 17, 13, BH_IMAGE_FMT_RGB888, 8},
    {"jpeg_rgb_19x17_420", 19, 17, BH_IMAGE_FMT_RGB888, 8},
    {"jpeg_rgb_32x24_q10", 32, 24, BH_IMAGE_FMT_RGB888, 8},
    {"jpeg_rgb_32x24_q95", 32, 24, BH_IMAGE_FMT_RGB888, 8},
    {"jpeg_rgb_33x17_restart", 33, 17, BH_IMAGE_FMT_RGB888, 8},
    {"jpeg_rgb_9x7_comment", 9, 7, BH_IMAGE_FMT_RGB888, 2}
};

static void check_rgb_error(const uint8_t *got, const uint8_t *ref,
                            size_t count, int tolerance, const char *label) {
    int max_err = 0;
    for (size_t i = 0; i < count; ++i) {
        int e = abs((int)got[i] - (int)ref[i]);
        if (e > max_err) max_err = e;
    }
    if (max_err > tolerance) {
        fprintf(stderr, "%s max RGB error %d > %d\n", label, max_err, tolerance);
        assert(0);
    }
}

static void test_fixture(const fixture_t *fx) {
    char path[256], refpath[256];
    snprintf(path, sizeof(path), "quality/tests/fixtures/image/%s.jpg", fx->name);
    size_t jpg_size = 0, ref_size = 0;
    uint8_t *jpg = read_file(path, &jpg_size);

    bh_image_desc_t desc;
    assert(bh_image_identify(jpg, jpg_size, &desc) == BH_IMAGE_OK);
    assert(desc.width == fx->w && desc.height == fx->h);
    assert(desc.format == fx->native_fmt);

    size_t rgb_size = 0;
    assert(bh_image_required_bytes(fx->w, fx->h, BH_IMAGE_FMT_RGB888, &rgb_size) == BH_IMAGE_OK);
    uint8_t *rgb = (uint8_t *)malloc(rgb_size);
    assert(rgb != NULL);
    bh_image_desc_t out_desc;
    assert(bh_image_decode(jpg, jpg_size, BH_IMAGE_FMT_RGB888, rgb, rgb_size,
                           &out_desc) == BH_IMAGE_OK);
    assert(out_desc.width == fx->w && out_desc.height == fx->h);
    assert(out_desc.format == BH_IMAGE_FMT_RGB888);

    snprintf(refpath, sizeof(refpath), "quality/tests/fixtures/image/%s.rgb", fx->name);
    uint8_t *ref_rgb = read_file(refpath, &ref_size);
    assert(ref_size == rgb_size);
    check_rgb_error(rgb, ref_rgb, rgb_size, fx->rgb_tol, fx->name);

    /* Gray8 output must match the independent decoder's luma plane. */
    size_t gray_size = 0;
    assert(bh_image_required_bytes(fx->w, fx->h, BH_IMAGE_FMT_GRAY8, &gray_size) == BH_IMAGE_OK);
    uint8_t *gray = (uint8_t *)malloc(gray_size);
    assert(gray != NULL);
    assert(bh_image_decode(jpg, jpg_size, BH_IMAGE_FMT_GRAY8, gray, gray_size,
                           &out_desc) == BH_IMAGE_OK);
    snprintf(refpath, sizeof(refpath), "quality/tests/fixtures/image/%s.y", fx->name);
    uint8_t *ref_y = read_file(refpath, &ref_size);
    assert(ref_size == gray_size);
    check_rgb_error(gray, ref_y, gray_size, 2, fx->name);

    /* Every supported output contract. */
    const bh_image_pixel_format_t formats[] = {
        BH_IMAGE_FMT_RGBA8888, BH_IMAGE_FMT_ARGB8888,
        BH_IMAGE_FMT_XRGB8888, BH_IMAGE_FMT_RGB565
    };
    for (size_t fi = 0; fi < sizeof(formats) / sizeof(formats[0]); ++fi) {
        bh_image_pixel_format_t fmt = formats[fi];
        size_t nbytes = 0;
        assert(bh_image_required_bytes(fx->w, fx->h, fmt, &nbytes) == BH_IMAGE_OK);
        uint8_t *out = (uint8_t *)malloc(nbytes);
        uint8_t *back = (uint8_t *)malloc(rgb_size);
        assert(out != NULL && back != NULL);
        assert(bh_image_decode(jpg, jpg_size, fmt, out, nbytes, &out_desc) == BH_IMAGE_OK);
        assert(out_desc.format == fmt);
        uint32_t bpp = bh_image_format_bytes_per_pixel(fmt);
        if (fmt == BH_IMAGE_FMT_RGBA8888 || fmt == BH_IMAGE_FMT_ARGB8888) {
            for (size_t p = 0; p < (size_t)fx->w * fx->h; ++p)
                assert(out[p * 4u + 3u] == 255u);
        } else if (fmt == BH_IMAGE_FMT_XRGB8888) {
            for (size_t p = 0; p < (size_t)fx->w * fx->h; ++p)
                assert(out[p * 4u + 3u] == 0u);
        }
        assert(bh_image_convert(out, nbytes, fx->w, fx->h, fmt, (size_t)fx->w * bpp,
                                back, rgb_size, BH_IMAGE_FMT_RGB888,
                                (size_t)fx->w * 3u) == BH_IMAGE_OK);
        int tol = fx->rgb_tol + ((fmt == BH_IMAGE_FMT_RGB565) ? 8 : 0);
        check_rgb_error(back, ref_rgb, rgb_size, tol, fx->name);
        free(out);
        free(back);
    }

    /* Direct decoder API with caller-owned workspace and both upsamplers. */
    size_t ws_size = bh_jpeg_workspace_size(fx->w, fx->h);
    assert(ws_size > 0u);
    uint64_t *ws_raw = (uint64_t *)malloc(ws_size + 16u);
    assert(ws_raw != NULL);
    uint8_t *ws = (uint8_t *)ws_raw;
    uint8_t *direct = (uint8_t *)malloc(rgb_size);
    assert(direct != NULL);

    bh_jpeg_options_t opts;
    memset(&opts, 0, sizeof(opts));
    opts.chroma_upsampling = BH_JPEG_CHROMA_BILINEAR;
    assert(bh_jpeg_decode(jpg, jpg_size, BH_IMAGE_FMT_RGB888, direct, rgb_size,
                          ws, ws_size, &opts, &out_desc) == BH_IMAGE_OK);
    check_rgb_error(direct, rgb, rgb_size, 0, "direct-bilinear");
    check_rgb_error(direct, ref_rgb, rgb_size, fx->rgb_tol, fx->name);

    /* Nearest chroma is a valid selectable mode. */
    uint8_t *nearest = (uint8_t *)malloc(rgb_size);
    assert(nearest != NULL);
    opts.chroma_upsampling = BH_JPEG_CHROMA_NEAREST;
    assert(bh_jpeg_decode(jpg, jpg_size, BH_IMAGE_FMT_RGB888, nearest, rgb_size,
                          ws, ws_size, &opts, &out_desc) == BH_IMAGE_OK);
    if (fx->rgb_tol == 2) {
        assert(memcmp(nearest, direct, rgb_size) == 0);
    } else {
        assert(memcmp(nearest, direct, rgb_size) != 0);
    }

    /* Buffer and workspace checks. */
    assert(bh_image_decode(jpg, jpg_size, BH_IMAGE_FMT_RGB888, direct,
                           rgb_size - 1u, &out_desc) == BH_IMAGE_ERR_BUFFER_TOO_SMALL);
    assert(bh_jpeg_decode(jpg, jpg_size, BH_IMAGE_FMT_RGB888, direct, rgb_size,
                          ws, ws_size / 2u, NULL, &out_desc) == BH_IMAGE_ERR_BUFFER_TOO_SMALL);
    assert(bh_jpeg_decode(jpg, jpg_size, BH_IMAGE_FMT_RGB888, direct, rgb_size,
                          ws + 1u, ws_size, NULL, &out_desc) == BH_IMAGE_ERR_INVALID_ARGUMENT);
    assert(bh_jpeg_decode(NULL, jpg_size, BH_IMAGE_FMT_RGB888, direct, rgb_size,
                          ws, ws_size, NULL, &out_desc) == BH_IMAGE_ERR_INVALID_ARGUMENT);
    assert(bh_jpeg_decode(jpg, jpg_size, BH_IMAGE_FMT_RGB888, direct, rgb_size,
                          NULL, ws_size, NULL, &out_desc) == BH_IMAGE_ERR_INVALID_ARGUMENT);

    /* Truncations: no partial success and no crash. */
    const size_t cuts[] = {2u, 8u, jpg_size / 2u, jpg_size - 1u};
    for (size_t ci = 0; ci < sizeof(cuts) / sizeof(cuts[0]); ++ci) {
        if (cuts[ci] >= jpg_size) continue;
        bh_image_desc_t d2;
        bh_image_status_t st = bh_image_identify(jpg, cuts[ci], &d2);
        if (st == BH_IMAGE_OK) st = bh_image_decode(jpg, cuts[ci], BH_IMAGE_FMT_RGB888,
                                                    direct, rgb_size, &d2);
        assert(st != BH_IMAGE_OK);
    }
    size_t scan_start = find_sos_scan_start(jpg, jpg_size);
    assert(scan_start + 2u < jpg_size);
    assert(bh_image_decode(jpg, scan_start + 1u, BH_IMAGE_FMT_RGB888, direct,
                           rgb_size, &out_desc) == BH_IMAGE_ERR_TRUNCATED);

    free(nearest);
    free(direct);
    free(ws_raw);
    free(gray);
    free(ref_y);
    free(rgb);
    free(ref_rgb);
    free(jpg);
}

static void test_invalid_and_limits(void) {
    size_t sz = 0;
    uint8_t *jpg = read_file("quality/tests/fixtures/image/jpeg_rgb_4x3_444.jpg", &sz);
    assert(bh_image_identify(jpg, sz, NULL) == BH_IMAGE_ERR_INVALID_ARGUMENT);
    bh_image_desc_t desc;
    assert(bh_image_identify(jpg, sz, &desc) == BH_IMAGE_OK);

    /* Progressive and other variants are rejected explicitly. */
    size_t prog_sz = 0;
    uint8_t *prog = read_file("quality/tests/fixtures/image/jpeg_progressive_16x16.jpg", &prog_sz);
    assert(bh_image_identify(prog, prog_sz, &desc) == BH_IMAGE_ERR_UNSUPPORTED_FORMAT);
    uint8_t out[4096];
    assert(bh_image_decode(prog, prog_sz, BH_IMAGE_FMT_RGB888, out, sizeof(out),
                           &desc) == BH_IMAGE_ERR_UNSUPPORTED_FORMAT);
    free(prog);

    size_t sof_off = 0;
    assert(find_marker_offset(jpg, sz, 0xC0, &sof_off));
    const uint8_t unsupported_sof[] = {0xC1, 0xC2, 0xC3, 0xC5, 0xC6, 0xC7,
                                       0xC9, 0xCA, 0xCB, 0xCD, 0xCE, 0xCF};
    for (size_t i = 0; i < sizeof(unsupported_sof); ++i) {
        uint8_t *tmp = (uint8_t *)malloc(sz);
        assert(tmp != NULL);
        memcpy(tmp, jpg, sz);
        tmp[sof_off] = unsupported_sof[i];
        assert(bh_image_identify(tmp, sz, &desc) == BH_IMAGE_ERR_UNSUPPORTED_FORMAT);
        assert(bh_image_decode(tmp, sz, BH_IMAGE_FMT_RGB888, out, sizeof(out),
                               &desc) == BH_IMAGE_ERR_UNSUPPORTED_FORMAT);
        free(tmp);
    }

    /* Arithmetic coding marker. */
    {
        const uint8_t dac[] = {0xFF, 0xD8, 0xFF, 0xCC, 0x00, 0x02, 0xFF, 0xD9};
        assert(bh_image_identify(dac, sizeof(dac), &desc) == BH_IMAGE_ERR_UNSUPPORTED_FORMAT);
        assert(bh_image_decode(dac, sizeof(dac), BH_IMAGE_FMT_RGB888, out, sizeof(out),
                               &desc) == BH_IMAGE_ERR_UNSUPPORTED_FORMAT);
    }

    /* Invalid marker framing and segment length. */
    {
        const uint8_t bad_marker[] = {0xFF, 0xD8, 0x00, 0xFF, 0xD9};
        assert(bh_image_identify(bad_marker, sizeof(bad_marker), &desc) == BH_IMAGE_ERR_MALFORMED);
    }
    {
        const uint8_t bad_len[] = {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x00, 0xFF, 0xD9};
        assert(bh_image_identify(bad_len, sizeof(bad_len), &desc) == BH_IMAGE_ERR_MALFORMED);
    }
    {
        const uint8_t zero_dim[] = {0xFF, 0xD8, 0xFF, 0xC0, 0x00, 0x0B, 0x08,
                                    0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x11, 0x00,
                                    0xFF, 0xD9};
        assert(bh_image_identify(zero_dim, sizeof(zero_dim), &desc) == BH_IMAGE_ERR_DIMENSIONS);
    }

    /* Oversized dimensions in SOF0. */
    {
        uint8_t *tmp = (uint8_t *)malloc(sz);
        assert(tmp != NULL);
        memcpy(tmp, jpg, sz);
        /* height at sof_off + 4..5, width at sof_off + 6..7 */
        tmp[sof_off + 4] = 0xFF; tmp[sof_off + 5] = 0xFF;
        assert(bh_image_identify(tmp, sz, &desc) == BH_IMAGE_ERR_DIMENSIONS);
        assert(bh_image_decode(tmp, sz, BH_IMAGE_FMT_RGB888, out, sizeof(out),
                               &desc) == BH_IMAGE_ERR_DIMENSIONS);
        memcpy(tmp, jpg, sz);
        tmp[sof_off + 6] = 0x80; tmp[sof_off + 7] = 0x00; /* width 32768 */
        assert(bh_image_identify(tmp, sz, &desc) == BH_IMAGE_ERR_DIMENSIONS);
        free(tmp);
    }

    /* Oversubscribed Huffman tree: counts[0] = 3 one-bit codes. */
    {
        size_t dht_off = 0;
        assert(find_marker_offset(jpg, sz, 0xC4, &dht_off));
        uint8_t *tmp = (uint8_t *)malloc(sz);
        assert(tmp != NULL);
        memcpy(tmp, jpg, sz);
        /* payload starts at dht_off + 3; counts start after Tc/Th byte. */
        tmp[dht_off + 4] = 3;
        for (size_t i = 1; i < 16; ++i) tmp[dht_off + 4 + i] = 0;
        assert(bh_image_decode(tmp, sz, BH_IMAGE_FMT_RGB888, out, sizeof(out),
                               &desc) == BH_IMAGE_ERR_MALFORMED);
        free(tmp);
    }
    /* Invalid DC symbol category in Huffman table. */
    {
        size_t dht_off = 0;
        assert(find_marker_offset(jpg, sz, 0xC4, &dht_off));
        uint8_t *tmp = (uint8_t *)malloc(sz);
        assert(tmp != NULL);
        memcpy(tmp, jpg, sz);
        /* First DHT is a 31-byte DC table: payload 29 bytes, info +16 counts + symbols. */
        assert(tmp[dht_off + 1] == 0x00 && tmp[dht_off + 2] == 0x1F);
        tmp[dht_off + 20] = 0xFF; /* first DC symbol */
        assert(bh_image_decode(tmp, sz, BH_IMAGE_FMT_RGB888, out, sizeof(out),
                               &desc) == BH_IMAGE_ERR_MALFORMED);
        free(tmp);
    }

    /* Invalid restart sequence: corrupt RST0 marker code. */
    {
        size_t rsz = 0;
        uint8_t *rst = read_file("quality/tests/fixtures/image/jpeg_gray_17x13_restart.jpg", &rsz);
        size_t rst_pos = 0;
        int found = 0;
        for (size_t i = find_sos_scan_start(rst, rsz); i + 1 < rsz; ++i) {
            if (rst[i] == 0xFF && rst[i + 1] >= 0xD0 && rst[i + 1] <= 0xD7) {
                rst_pos = i + 1;
                found = 1;
                break;
            }
        }
        assert(found);
        rst[rst_pos] = 0xD5;
        assert(bh_image_decode(rst, rsz, BH_IMAGE_FMT_GRAY8, out, sizeof(out),
                               &desc) == BH_IMAGE_ERR_MALFORMED);
        free(rst);
    }

    /* Marker inside entropy stream (invalid byte stuffing / truncated scan). */
    {
        uint8_t *tmp = (uint8_t *)malloc(sz);
        assert(tmp != NULL);
        memcpy(tmp, jpg, sz);
        size_t scan = find_sos_scan_start(tmp, sz);
        assert(scan + 1 < sz);
        tmp[scan] = 0xFF;
        tmp[scan + 1] = 0x01;
        bh_image_status_t st = bh_image_decode(tmp, sz, BH_IMAGE_FMT_RGB888, out,
                                               sizeof(out), &desc);
        assert(st == BH_IMAGE_ERR_MALFORMED || st == BH_IMAGE_ERR_TRUNCATED);
        free(tmp);
    }

    /* Configurable limits. */
    {
        size_t ws_size = bh_jpeg_workspace_size(desc.width, desc.height);
        uint64_t *ws_raw = (uint64_t *)malloc(ws_size + 16u);
        assert(ws_raw != NULL);
        uint8_t *rgb = (uint8_t *)malloc(desc.width * desc.height * 3u);
        assert(rgb != NULL);
        bh_jpeg_options_t opts;
        memset(&opts, 0, sizeof(opts));
        opts.max_width = desc.width - 1u;
        assert(bh_jpeg_decode(jpg, sz, BH_IMAGE_FMT_RGB888, rgb,
                              desc.width * desc.height * 3u,
                              ws_raw, ws_size, &opts, &desc) == BH_IMAGE_ERR_DIMENSIONS);
        memset(&opts, 0, sizeof(opts));
        opts.max_height = desc.height - 1u;
        assert(bh_jpeg_decode(jpg, sz, BH_IMAGE_FMT_RGB888, rgb,
                              desc.width * desc.height * 3u,
                              ws_raw, ws_size, &opts, &desc) == BH_IMAGE_ERR_DIMENSIONS);
        memset(&opts, 0, sizeof(opts));
        opts.max_pixels = 4;
        assert(bh_jpeg_decode(jpg, sz, BH_IMAGE_FMT_RGB888, rgb,
                              desc.width * desc.height * 3u,
                              ws_raw, ws_size, &opts, &desc) == BH_IMAGE_ERR_BUDGET_EXCEEDED);
        memset(&opts, 0, sizeof(opts));
        opts.max_decoded_bytes = 8;
        assert(bh_jpeg_decode(jpg, sz, BH_IMAGE_FMT_RGB888, rgb,
                              desc.width * desc.height * 3u,
                              ws_raw, ws_size, &opts, &desc) == BH_IMAGE_ERR_BUDGET_EXCEEDED);
        memset(&opts, 0, sizeof(opts));
        opts.max_mcus = 1;

        size_t rsz = 0;
        uint8_t *rst = read_file("quality/tests/fixtures/image/jpeg_rgb_33x17_restart.jpg", &rsz);
        bh_image_desc_t rdesc;
        assert(bh_image_identify(rst, rsz, &rdesc) == BH_IMAGE_OK);
        size_t rws = bh_jpeg_workspace_size(rdesc.width, rdesc.height);
        uint64_t *rws_raw = (uint64_t *)malloc(rws + 16u);
        uint8_t *rrgb = (uint8_t *)malloc(rdesc.width * rdesc.height * 3u);
        assert(rws_raw != NULL && rrgb != NULL);
        assert(bh_jpeg_decode(rst, rsz, BH_IMAGE_FMT_RGB888, rrgb,
                              rdesc.width * rdesc.height * 3u,
                              rws_raw, rws, &opts, &rdesc) == BH_IMAGE_ERR_BUDGET_EXCEEDED);
        free(rws_raw);
        free(rrgb);
        free(rst);
        free(rgb);
        free(ws_raw);
    }

    free(jpg);
}

static uint32_t rng_state = 0x5EED1234u;
static uint32_t rng_next(void) {
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state;
}

static void test_jpeg_fuzz_100k(void) {
    const char *seed_names[] = {
        "quality/tests/fixtures/image/jpeg_gray_17x13.jpg",
        "quality/tests/fixtures/image/jpeg_gray_17x13_restart.jpg",
        "quality/tests/fixtures/image/jpeg_rgb_4x3_444.jpg",
        "quality/tests/fixtures/image/jpeg_rgb_17x13_422.jpg",
        "quality/tests/fixtures/image/jpeg_rgb_19x17_420.jpg",
        "quality/tests/fixtures/image/jpeg_rgb_32x24_q10.jpg",
        "quality/tests/fixtures/image/jpeg_rgb_32x24_q95.jpg",
        "quality/tests/fixtures/image/jpeg_rgb_33x17_restart.jpg",
        "quality/tests/fixtures/image/jpeg_rgb_9x7_comment.jpg"
    };
    enum { SEED_COUNT = (int)(sizeof(seed_names) / sizeof(seed_names[0])) };
    uint8_t *seeds[SEED_COUNT];
    size_t seed_sizes[SEED_COUNT];
    for (int i = 0; i < SEED_COUNT; ++i)
        seeds[i] = read_file(seed_names[i], &seed_sizes[i]);

    static _Alignas(8) uint8_t fuzz_ws[16384];
    static uint8_t fuzz_out[65536];
    static uint8_t fuzz_in[2048];
    const bh_image_pixel_format_t reqs[] = {
        BH_IMAGE_FMT_UNKNOWN, BH_IMAGE_FMT_RGB888, BH_IMAGE_FMT_RGBA8888,
        BH_IMAGE_FMT_RGB565, BH_IMAGE_FMT_GRAY8
    };
    const int CASES = 100000;
    for (int i = 0; i < CASES; ++i) {
        size_t len = 0;
        if (rng_next() % 4u == 0u) {
            len = rng_next() % 512u;
            for (size_t j = 0; j < len; ++j) fuzz_in[j] = (uint8_t)(rng_next() & 0xFFu);
            if (len >= 2u && (rng_next() & 1u)) {
                fuzz_in[0] = 0xFFu; fuzz_in[1] = 0xD8u;
            }
        } else {
            int si = (int)(rng_next() % (uint32_t)SEED_COUNT);
            len = seed_sizes[si];
            if (len > sizeof(fuzz_in)) len = sizeof(fuzz_in);
            memcpy(fuzz_in, seeds[si], len);
            uint32_t muts = 1u + (rng_next() % 8u);
            for (uint32_t m = 0; m < muts; ++m) {
                uint32_t kind = rng_next() % 10u;
                if (kind < 6u && len > 0u) {
                    size_t pos = rng_next() % len;
                    fuzz_in[pos] ^= (uint8_t)(1u << (rng_next() % 8u));
                } else if (kind < 8u && len > 3u) {
                    len = rng_next() % len;
                } else if (kind < 9u && len > 0u) {
                    size_t pos = rng_next() % len;
                    fuzz_in[pos] = (uint8_t)(rng_next() & 0xFFu);
                } else if (len > 2u) {
                    fuzz_in[rng_next() % len] = 0xFFu;
                }
            }
        }

        bh_jpeg_options_t opts;
        memset(&opts, 0, sizeof(opts));
        opts.max_width = 128u;
        opts.max_height = 128u;
        opts.max_pixels = 16384u;
        opts.max_decoded_bytes = 65536u;
        opts.max_mcus = 1024u;
        opts.chroma_upsampling = (rng_next() & 1u) ? BH_JPEG_CHROMA_BILINEAR
                                                   : BH_JPEG_CHROMA_NEAREST;
        bh_image_desc_t desc;
        bh_image_status_t ist = bh_jpeg_identify(fuzz_in, len, &opts, &desc);
        (void)bh_image_identify(fuzz_in, len, &desc);
        if (ist == BH_IMAGE_OK) {
            size_t ws_size = bh_jpeg_workspace_size(desc.width, desc.height);
            assert(ws_size <= sizeof(fuzz_ws));
            bh_image_desc_t out_desc;
            bh_image_pixel_format_t req = reqs[rng_next() % 5u];
            (void)bh_jpeg_decode(fuzz_in, len, req, fuzz_out, sizeof(fuzz_out),
                                 fuzz_ws, ws_size, &opts, &out_desc);
        }
    }

    for (int i = 0; i < SEED_COUNT; ++i) free(seeds[i]);
    printf("JPEG malformed-input fuzz passed (%d deterministic cases)\n", CASES);
}

int main(void) {
    for (size_t i = 0; i < sizeof(fixtures) / sizeof(fixtures[0]); ++i)
        test_fixture(&fixtures[i]);
    test_invalid_and_limits();
    test_jpeg_fuzz_100k();
    printf("ALL JPEG TESTS PASSED\n");
    return 0;
}
