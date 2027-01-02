/* SPDX-License-Identifier: MIT */
#include "image.h"
#include "deflate.h"
#if BH_IMAGE_ENABLE_JPEG && !defined(BH_IMAGE_JPEG_COMPILE)
#include "jpeg.h"
#endif

/* The image library is freestanding; the program provides the heap. */
void *malloc(size_t size);
void free(void *ptr);

#if BH_IMAGE_ENABLE_PNG_DECODE
static bh_image_status_t decode_png(const uint8_t *data, size_t size,
                                   bh_image_pixel_format_t requested,
                                   void *out_pixels, size_t out_size,
                                   bh_image_desc_t *out_desc);
#endif

#if BH_IMAGE_ENABLE_JPEG
static bh_image_status_t decode_jpeg(const uint8_t *data, size_t size,
                                    bh_image_pixel_format_t requested,
                                    void *out_pixels, size_t out_size,
                                    bh_image_desc_t *out_desc) {
    bh_image_desc_t desc;
    bh_image_status_t st = bh_jpeg_identify(data, size, NULL, &desc);
    if (st != BH_IMAGE_OK) return st;
    size_t ws_size = bh_jpeg_workspace_size(desc.width, desc.height);
    if (ws_size == 0u) return BH_IMAGE_ERR_OVERFLOW;
    void *workspace = malloc(ws_size);
    if (workspace == NULL) return BH_IMAGE_ERR_BUFFER_TOO_SMALL;
    st = bh_jpeg_decode(data, size, requested, out_pixels, out_size,
                        workspace, ws_size, NULL, &desc);
    free(workspace);
    if (st == BH_IMAGE_OK && out_desc != NULL) *out_desc = desc;
    return st;
}
#endif

/* Freestanding-safe byte copy (avoids libc memcpy dependency). */
static inline void bh_image_copy(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (n-- != 0U) {
        *d++ = *s++;
    }
}

static int safe_checked_mul_size(size_t a, size_t b, size_t *out) {
    if (a != 0U && b > (size_t)-1 / a)
        return 0;
    *out = a * b;
    return 1;
}

uint32_t bh_image_format_bytes_per_pixel(bh_image_pixel_format_t format) {
    switch (format) {
        case BH_IMAGE_FMT_RGB888: return 3U;
        case BH_IMAGE_FMT_XRGB8888:
        case BH_IMAGE_FMT_ARGB8888:
        case BH_IMAGE_FMT_RGBA8888: return 4U;
        case BH_IMAGE_FMT_RGB565: return 2U;
        case BH_IMAGE_FMT_GRAY8: return 1U;
        default: return 0U;
    }
}

uint32_t bh_image_format_bits_per_pixel(bh_image_pixel_format_t format) {
    return bh_image_format_bytes_per_pixel(format) * 8U;
}

const char *bh_image_status_string(bh_image_status_t status) {
    switch (status) {
        case BH_IMAGE_OK: return "OK";
        case BH_IMAGE_ERR_INVALID_ARGUMENT: return "INVALID_ARGUMENT";
        case BH_IMAGE_ERR_UNSUPPORTED_FORMAT: return "UNSUPPORTED_FORMAT";
        case BH_IMAGE_ERR_TRUNCATED: return "TRUNCATED";
        case BH_IMAGE_ERR_MALFORMED: return "MALFORMED";
        case BH_IMAGE_ERR_DIMENSIONS: return "DIMENSIONS";
        case BH_IMAGE_ERR_OVERFLOW: return "OVERFLOW";
        case BH_IMAGE_ERR_BUFFER_TOO_SMALL: return "BUFFER_TOO_SMALL";
        case BH_IMAGE_ERR_BUDGET_EXCEEDED: return "BUDGET_EXCEEDED";
        case BH_IMAGE_ERR_UNSUPPORTED_OPERATION: return "UNSUPPORTED_OPERATION";
        case BH_IMAGE_ERR_OVERLAP: return "OVERLAP";
        default: return "UNKNOWN";
    }
}

bh_image_status_t bh_image_required_bytes(uint32_t width, uint32_t height,
                                         bh_image_pixel_format_t format,
                                         size_t *out_size) {
    if (out_size == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    uint32_t bpp = bh_image_format_bytes_per_pixel(format);
    if (bpp == 0U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (width == 0U || height == 0U) return BH_IMAGE_ERR_DIMENSIONS;
    if (width > BH_IMAGE_MAX_DIMENSION || height > BH_IMAGE_MAX_DIMENSION)
        return BH_IMAGE_ERR_DIMENSIONS;
    uint64_t pixels = (uint64_t)width * (uint64_t)height;
    if (pixels > BH_IMAGE_MAX_PIXELS) return BH_IMAGE_ERR_BUDGET_EXCEEDED;
    uint64_t bytes = pixels * (uint64_t)bpp;
    if (bytes > BH_IMAGE_MAX_DECODED_BYTES) return BH_IMAGE_ERR_BUDGET_EXCEEDED;
    if (bytes > (uint64_t)(size_t)-1) return BH_IMAGE_ERR_OVERFLOW;
    *out_size = (size_t)bytes;
    return BH_IMAGE_OK;
}

bh_image_status_t bh_image_validate_stride(uint32_t width,
                                          bh_image_pixel_format_t format,
                                          size_t stride) {
    uint32_t bpp = bh_image_format_bytes_per_pixel(format);
    if (bpp == 0U || width == 0U) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    size_t min_stride = 0;
    if (!safe_checked_mul_size(bpp, width, &min_stride)) return BH_IMAGE_ERR_OVERFLOW;
    if (stride < min_stride) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    return BH_IMAGE_OK;
}

bh_image_status_t bh_image_validate_buffer(uint32_t width, uint32_t height,
                                          bh_image_pixel_format_t format,
                                          size_t stride, size_t buffer_size) {
    bh_image_status_t st = bh_image_validate_stride(width, format, stride);
    if (st != BH_IMAGE_OK) return st;
    if (height == 0U) return BH_IMAGE_ERR_DIMENSIONS;
    uint32_t bpp = bh_image_format_bytes_per_pixel(format);
    size_t last_row = 0;
    if (!safe_checked_mul_size(bpp, width, &last_row)) return BH_IMAGE_ERR_OVERFLOW;
    size_t total = 0;
    if (!safe_checked_mul_size(stride, (size_t)(height - 1U), &total)) return BH_IMAGE_ERR_OVERFLOW;
    if (total > (size_t)-1 - last_row) return BH_IMAGE_ERR_OVERFLOW;
    total += last_row;
    if (buffer_size < total) return BH_IMAGE_ERR_BUFFER_TOO_SMALL;
    return BH_IMAGE_OK;
}

static int buffers_overlap(const void *a, size_t a_size, const void *b, size_t b_size) {
    if (a == NULL || b == NULL) return 0;
    uintptr_t as = (uintptr_t)a;
    uintptr_t ae = as + a_size;
    uintptr_t bs = (uintptr_t)b;
    uintptr_t be = bs + b_size;
    if (ae < as || be < bs) return 1;
    return as < be && bs < ae;
}

/* ---------- color helpers ---------- */

typedef struct { uint8_t r, g, b, a; } bh_color_t;

static void read_color(bh_image_pixel_format_t format, const uint8_t *p, bh_color_t *c) {
    switch (format) {
        case BH_IMAGE_FMT_RGB888:
            c->r = p[0]; c->g = p[1]; c->b = p[2]; c->a = 255U;
            break;
        case BH_IMAGE_FMT_XRGB8888:
            c->b = p[0]; c->g = p[1]; c->r = p[2]; c->a = 255U;
            break;
        case BH_IMAGE_FMT_ARGB8888:
            c->b = p[0]; c->g = p[1]; c->r = p[2]; c->a = p[3];
            break;
        case BH_IMAGE_FMT_RGBA8888:
            c->r = p[0]; c->g = p[1]; c->b = p[2]; c->a = p[3];
            break;
        case BH_IMAGE_FMT_RGB565: {
            uint16_t v = (uint16_t)p[0] | ((uint16_t)p[1] << 8);
            uint8_t r5 = (uint8_t)((v >> 11) & 0x1F);
            uint8_t g6 = (uint8_t)((v >> 5) & 0x3F);
            uint8_t b5 = (uint8_t)(v & 0x1F);
            c->r = (uint8_t)((r5 << 3) | (r5 >> 2));
            c->g = (uint8_t)((g6 << 2) | (g6 >> 4));
            c->b = (uint8_t)((b5 << 3) | (b5 >> 2));
            c->a = 255U;
            break;
        }
        case BH_IMAGE_FMT_GRAY8:
            c->r = c->g = c->b = p[0]; c->a = 255U;
            break;
        default:
            c->r = c->g = c->b = c->a = 0U;
            break;
    }
}

static void write_color(bh_image_pixel_format_t format, uint8_t *p, const bh_color_t *c) {
    switch (format) {
        case BH_IMAGE_FMT_RGB888:
            p[0] = c->r; p[1] = c->g; p[2] = c->b;
            break;
        case BH_IMAGE_FMT_XRGB8888:
            p[0] = c->b; p[1] = c->g; p[2] = c->r; p[3] = 0U;
            break;
        case BH_IMAGE_FMT_ARGB8888:
            p[0] = c->b; p[1] = c->g; p[2] = c->r; p[3] = c->a;
            break;
        case BH_IMAGE_FMT_RGBA8888:
            p[0] = c->r; p[1] = c->g; p[2] = c->b; p[3] = c->a;
            break;
        case BH_IMAGE_FMT_RGB565: {
            uint8_t r5 = (uint8_t)(c->r >> 3);
            uint8_t g6 = (uint8_t)(c->g >> 2);
            uint8_t b5 = (uint8_t)(c->b >> 3);
            uint16_t v = (uint16_t)((r5 << 11) | (g6 << 5) | b5);
            p[0] = (uint8_t)(v & 0xFFU);
            p[1] = (uint8_t)(v >> 8);
            break;
        }
        case BH_IMAGE_FMT_GRAY8: {
            uint16_t y = (uint16_t)((c->r * 77U + c->g * 150U + c->b * 29U) >> 8);
            p[0] = (uint8_t)y;
            break;
        }
        default:
            break;
    }
}

/* ---------- BMP ---------- */

static uint32_t read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint32_t read_u32_be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static uint16_t read_u16_le(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static bh_image_status_t decode_bmp(const uint8_t *data, size_t size,
                                   bh_image_pixel_format_t requested,
                                   void *out_pixels, size_t out_size,
                                   bh_image_desc_t *out_desc) {
    if (size < 54U) return BH_IMAGE_ERR_TRUNCATED;
    if (data[0] != 'B' || data[1] != 'M') return BH_IMAGE_ERR_MALFORMED;
    uint32_t pixel_offset = read_u32_le(data + 10);
    uint32_t dib_size = read_u32_le(data + 14);
    if (dib_size < 40U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    uint32_t uw = read_u32_le(data + 18);
    int32_t h_signed = (int32_t)read_u32_le(data + 22);
    uint16_t planes = read_u16_le(data + 26);
    uint16_t bpp = read_u16_le(data + 28);
    uint32_t compression = read_u32_le(data + 30);
    if (planes != 1U) return BH_IMAGE_ERR_MALFORMED;
    if (compression != 0U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (bpp != 24U && bpp != 32U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (uw == 0U || uw > BH_IMAGE_MAX_DIMENSION) return BH_IMAGE_ERR_DIMENSIONS;
    uint32_t height = (uint32_t)(h_signed < 0 ? -(int64_t)h_signed : h_signed);
    if (height == 0U || height > BH_IMAGE_MAX_DIMENSION) return BH_IMAGE_ERR_DIMENSIONS;
    uint32_t width = uw;
    int top_down = h_signed < 0;
    if (width > BH_IMAGE_MAX_DIMENSION || height > BH_IMAGE_MAX_DIMENSION)
        return BH_IMAGE_ERR_DIMENSIONS;
    uint64_t pixels = (uint64_t)width * (uint64_t)height;
    if (pixels > BH_IMAGE_MAX_PIXELS) return BH_IMAGE_ERR_BUDGET_EXCEEDED;

    uint32_t native_bpp = bpp / 8U;
    /* row stride padded to 4 bytes */
    uint32_t row_stride_native = (width * native_bpp + 3U) & ~3U;
    if (row_stride_native < width * native_bpp) return BH_IMAGE_ERR_OVERFLOW;
    uint64_t input_needed = (uint64_t)pixel_offset + (uint64_t)row_stride_native * (uint64_t)height;
    if (input_needed > size) return BH_IMAGE_ERR_TRUNCATED;
    if (pixel_offset > size) return BH_IMAGE_ERR_TRUNCATED;

    uint32_t out_bpp = bh_image_format_bytes_per_pixel(requested);
    if (out_bpp == 0U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    size_t out_stride = 0;
    if (!safe_checked_mul_size(out_bpp, width, &out_stride)) return BH_IMAGE_ERR_OVERFLOW;
    size_t out_total = 0;
    if (!safe_checked_mul_size(out_stride, height, &out_total)) return BH_IMAGE_ERR_OVERFLOW;
    if (out_size < out_total) return BH_IMAGE_ERR_BUFFER_TOO_SMALL;

    for (uint32_t y = 0; y < height; ++y) {
        uint32_t src_y = top_down ? y : (height - 1U - y);
        const uint8_t *src_row = data + pixel_offset + (size_t)src_y * row_stride_native;
        uint8_t *dst_row = (uint8_t *)out_pixels + (size_t)y * out_stride;
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t *sp = src_row + (size_t)x * native_bpp;
            bh_color_t c;
            if (bpp == 24U) {
                c.b = sp[0]; c.g = sp[1]; c.r = sp[2]; c.a = 255U;
            } else {
                c.b = sp[0]; c.g = sp[1]; c.r = sp[2]; c.a = sp[3];
            }
            write_color(requested, dst_row + (size_t)x * out_bpp, &c);
        }
    }

    if (out_desc) {
        out_desc->width = width;
        out_desc->height = height;
        out_desc->format = requested;
    }
    return BH_IMAGE_OK;
}

/* ---------- PPM ---------- */

static bh_image_status_t parse_ppm_header(const uint8_t *data, size_t size,
                                         uint32_t *w, uint32_t *h, uint32_t *maxval,
                                         size_t *pixel_offset) {
    /* Format: "P6" whitespace width whitespace height whitespace maxval whitespace(single) */
    size_t pos = 0;
    /* skip leading whitespace */
    while (pos < size && (data[pos] == ' ' || data[pos] == '\t' || data[pos] == '\n' || data[pos] == '\r' || data[pos] == '\f' || data[pos] == '\v'))
        ++pos;
    if (pos + 2 > size || data[pos] != 'P' || data[pos + 1] != '6')
        return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    pos += 2;
    /* skip whitespace */
    while (pos < size && (data[pos] == ' ' || data[pos] == '\t' || data[pos] == '\n' || data[pos] == '\r' || data[pos] == '\f' || data[pos] == '\v'))
        ++pos;
    /* parse width */
    if (pos >= size || data[pos] < '0' || data[pos] > '9') return BH_IMAGE_ERR_MALFORMED;
    uint64_t width = 0;
    while (pos < size && data[pos] >= '0' && data[pos] <= '9') {
        width = width * 10U + (uint64_t)(data[pos] - '0');
        ++pos;
        if (width > BH_IMAGE_MAX_DIMENSION) return BH_IMAGE_ERR_DIMENSIONS;
    }
    while (pos < size && (data[pos] == ' ' || data[pos] == '\t' || data[pos] == '\n' || data[pos] == '\r' || data[pos] == '\f' || data[pos] == '\v'))
        ++pos;
    if (pos >= size || data[pos] < '0' || data[pos] > '9') return BH_IMAGE_ERR_MALFORMED;
    uint64_t height = 0;
    while (pos < size && data[pos] >= '0' && data[pos] <= '9') {
        height = height * 10U + (uint64_t)(data[pos] - '0');
        ++pos;
        if (height > BH_IMAGE_MAX_DIMENSION) return BH_IMAGE_ERR_DIMENSIONS;
    }
    while (pos < size && (data[pos] == ' ' || data[pos] == '\t' || data[pos] == '\n' || data[pos] == '\r' || data[pos] == '\f' || data[pos] == '\v'))
        ++pos;
    if (pos >= size || data[pos] < '0' || data[pos] > '9') return BH_IMAGE_ERR_MALFORMED;
    uint64_t mv = 0;
    while (pos < size && data[pos] >= '0' && data[pos] <= '9') {
        mv = mv * 10U + (uint64_t)(data[pos] - '0');
        ++pos;
        if (mv > 65535U) return BH_IMAGE_ERR_MALFORMED;
    }
    /* one whitespace after maxval */
    if (pos >= size) return BH_IMAGE_ERR_TRUNCATED;
    if (!(data[pos] == ' ' || data[pos] == '\t' || data[pos] == '\n' || data[pos] == '\r' || data[pos] == '\f' || data[pos] == '\v'))
        return BH_IMAGE_ERR_MALFORMED;
    ++pos;
    if (width == 0U || height == 0U) return BH_IMAGE_ERR_DIMENSIONS;
    if (mv == 0U || mv > 255U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    *w = (uint32_t)width;
    *h = (uint32_t)height;
    *maxval = (uint32_t)mv;
    *pixel_offset = pos;
    return BH_IMAGE_OK;
}

static bh_image_status_t decode_ppm(const uint8_t *data, size_t size,
                                   bh_image_pixel_format_t requested,
                                   void *out_pixels, size_t out_size,
                                   bh_image_desc_t *out_desc) {
    uint32_t width, height, maxval;
    size_t pixel_offset;
    bh_image_status_t st = parse_ppm_header(data, size, &width, &height, &maxval, &pixel_offset);
    if (st != BH_IMAGE_OK) return st;
    uint64_t pixels = (uint64_t)width * (uint64_t)height;
    if (pixels > BH_IMAGE_MAX_PIXELS) return BH_IMAGE_ERR_BUDGET_EXCEEDED;
    uint64_t input_needed = pixel_offset + pixels * 3U;
    if (input_needed > size) return BH_IMAGE_ERR_TRUNCATED;

    uint32_t out_bpp = bh_image_format_bytes_per_pixel(requested);
    if (out_bpp == 0U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    size_t out_stride = 0;
    if (!safe_checked_mul_size(out_bpp, width, &out_stride)) return BH_IMAGE_ERR_OVERFLOW;
    size_t out_total = 0;
    if (!safe_checked_mul_size(out_stride, height, &out_total)) return BH_IMAGE_ERR_OVERFLOW;
    if (out_size < out_total) return BH_IMAGE_ERR_BUFFER_TOO_SMALL;

    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t *src_row = data + pixel_offset + (size_t)y * width * 3U;
        uint8_t *dst_row = (uint8_t *)out_pixels + (size_t)y * out_stride;
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t *sp = src_row + (size_t)x * 3U;
            bh_color_t c;
            if (maxval == 255U) {
                c.r = sp[0]; c.g = sp[1]; c.b = sp[2];
            } else {
                c.r = (uint8_t)((uint32_t)sp[0] * 255U / maxval);
                c.g = (uint8_t)((uint32_t)sp[1] * 255U / maxval);
                c.b = (uint8_t)((uint32_t)sp[2] * 255U / maxval);
            }
            c.a = 255U;
            write_color(requested, dst_row + (size_t)x * out_bpp, &c);
        }
    }

    if (out_desc) {
        out_desc->width = width;
        out_desc->height = height;
        out_desc->format = requested;
    }
    return BH_IMAGE_OK;
}

/* ---------- QOI ---------- */

static bh_image_status_t decode_qoi(const uint8_t *data, size_t size,
                                   bh_image_pixel_format_t requested,
                                   void *out_pixels, size_t out_size,
                                   bh_image_desc_t *out_desc) {
    if (size < 14U) return BH_IMAGE_ERR_TRUNCATED;
    if (!(data[0] == 'q' && data[1] == 'o' && data[2] == 'i' && data[3] == 'f'))
        return BH_IMAGE_ERR_MALFORMED;
    uint32_t width = read_u32_be(data + 4);
    uint32_t height = read_u32_be(data + 8);
    uint8_t channels = data[12];
    /* colorspace = data[13]; ignored */
    if (width == 0U || height == 0U) return BH_IMAGE_ERR_DIMENSIONS;
    if (width > BH_IMAGE_MAX_DIMENSION || height > BH_IMAGE_MAX_DIMENSION)
        return BH_IMAGE_ERR_DIMENSIONS;
    if (channels != 3U && channels != 4U) return BH_IMAGE_ERR_MALFORMED;
    uint64_t pixels = (uint64_t)width * (uint64_t)height;
    if (pixels > BH_IMAGE_MAX_PIXELS) return BH_IMAGE_ERR_BUDGET_EXCEEDED;

    uint32_t out_bpp = bh_image_format_bytes_per_pixel(requested);
    if (out_bpp == 0U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    size_t out_stride = 0;
    if (!safe_checked_mul_size(out_bpp, width, &out_stride)) return BH_IMAGE_ERR_OVERFLOW;
    size_t out_total = 0;
    if (!safe_checked_mul_size(out_stride, height, &out_total)) return BH_IMAGE_ERR_OVERFLOW;
    if (out_size < out_total) return BH_IMAGE_ERR_BUFFER_TOO_SMALL;

    /* index table */
    bh_color_t index[64];
    for (int i = 0; i < 64; ++i) { index[i].r = 0; index[i].g = 0; index[i].b = 0; index[i].a = 0; }
    bh_color_t px = {0, 0, 0, 255};
    int run = 0;
    size_t pos = 14U;
    /* helper to ensure byte available */
#define QOI_NEED(n) do { if (pos + (n) > size) return BH_IMAGE_ERR_TRUNCATED; } while (0)

    for (uint64_t pxi = 0; pxi < pixels; ++pxi) {
        if (run == 0) {
            QOI_NEED(1);
            uint8_t b1 = data[pos++];
            if (b1 == 0xFE) { /* RGB */
                QOI_NEED(3);
                px.r = data[pos++];
                px.g = data[pos++];
                px.b = data[pos++];
                /* alpha unchanged */
            } else if (b1 == 0xFF) { /* RGBA */
                QOI_NEED(4);
                px.r = data[pos++];
                px.g = data[pos++];
                px.b = data[pos++];
                px.a = data[pos++];
            } else {
                uint8_t tag = b1 & 0xC0U;
                if (tag == 0x00U) { /* INDEX */
                    px = index[b1 & 0x3FU];
                } else if (tag == 0x40U) { /* DIFF */
                    px.r = (uint8_t)(px.r + ((b1 >> 4) & 0x03) - 2);
                    px.g = (uint8_t)(px.g + ((b1 >> 2) & 0x03) - 2);
                    px.b = (uint8_t)(px.b + (b1 & 0x03) - 2);
                } else if (tag == 0x80U) { /* LUMA */
                    QOI_NEED(1);
                    uint8_t b2 = data[pos++];
                    int vg = (b1 & 0x3F) - 32;
                    px.r = (uint8_t)(px.r + vg - 8 + ((b2 >> 4) & 0x0F));
                    px.g = (uint8_t)(px.g + vg);
                    px.b = (uint8_t)(px.b + vg - 8 + (b2 & 0x0F));
                } else { /* RUN */
                    run = b1 & 0x3FU;
                }
            }
        }
        /* write pixel */
        uint32_t x = (uint32_t)(pxi % width);
        uint32_t y = (uint32_t)(pxi / width);
        uint8_t *dst = (uint8_t *)out_pixels + (size_t)y * out_stride + (size_t)x * out_bpp;
        write_color(requested, dst, &px);

        /* update index */
        uint32_t idx = (uint32_t)((px.r * 3U + px.g * 5U + px.b * 7U + px.a * 11U) % 64U);
        index[idx] = px;

        if (run > 0) --run;
    }
#undef QOI_NEED

    if (out_desc) {
        out_desc->width = width;
        out_desc->height = height;
        out_desc->format = requested;
    }
    return BH_IMAGE_OK;
}

/* ---------- public identify/decode ---------- */

static bh_image_status_t identify_memory(const uint8_t *data, size_t size, bh_image_desc_t *out) {
    if (data == NULL || out == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    if (size == 0) return BH_IMAGE_ERR_TRUNCATED;
#if BH_IMAGE_ENABLE_PNG_DECODE
    /* PNG */
    if (size >= 8U && data[0]==0x89 && data[1]=='P' && data[2]=='N' && data[3]=='G' &&
        data[4]==0x0D && data[5]==0x0A && data[6]==0x1A && data[7]==0x0A) {
        /* parse IHDR only */
        if (size < 8U + 12U + 13U + 12U) return BH_IMAGE_ERR_TRUNCATED;
        /* first chunk must be IHDR at offset 8 */
        uint32_t clen = read_u32_be(data + 8);
        if (clen != 13U) return BH_IMAGE_ERR_MALFORMED;
        if (data[12] != 'I' || data[13] != 'H' || data[14] != 'D' || data[15] != 'R')
            return BH_IMAGE_ERR_MALFORMED;
        uint32_t w = read_u32_be(data + 16);
        uint32_t h = read_u32_be(data + 20);
        uint8_t bd = data[24];
        uint8_t ct = data[25];
        uint8_t interlace = data[28];
        if (bd != 8U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
        if (interlace != 0U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
        if (ct != 0U && ct != 2U && ct != 4U && ct != 6U && ct != 3U)
            return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
        if (w == 0U || h == 0U) return BH_IMAGE_ERR_DIMENSIONS;
        if (w > BH_IMAGE_MAX_DIMENSION || h > BH_IMAGE_MAX_DIMENSION)
            return BH_IMAGE_ERR_DIMENSIONS;
        uint64_t pixels = (uint64_t)w * (uint64_t)h;
        if (pixels > BH_IMAGE_MAX_PIXELS) return BH_IMAGE_ERR_BUDGET_EXCEEDED;
        switch (ct) {
            case 0: out->format = BH_IMAGE_FMT_GRAY8; break;
            case 2: out->format = BH_IMAGE_FMT_RGB888; break;
            case 4: out->format = BH_IMAGE_FMT_RGBA8888; break; /* gray+alpha */
            case 6: out->format = BH_IMAGE_FMT_RGBA8888; break;
            case 3: out->format = BH_IMAGE_FMT_RGB888; break;
            default: out->format = BH_IMAGE_FMT_UNKNOWN; break;
        }
        out->width = w;
        out->height = h;
        return BH_IMAGE_OK;
    }
#endif
#if BH_IMAGE_ENABLE_JPEG
    /* JPEG (baseline) */
    if (size >= 2U && data[0] == 0xFFU && data[1] == 0xD8U) {
        bh_image_status_t st = bh_jpeg_identify(data, size, NULL, out);
        if (st == BH_IMAGE_OK) return BH_IMAGE_OK;
        return st;
    }
#endif
    /* BMP */
    if (size >= 2U && data[0] == 'B' && data[1] == 'M') {
        if (size < 54U) return BH_IMAGE_ERR_TRUNCATED;
        uint32_t dib = read_u32_le(data + 14);
        if (dib < 40U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
        int32_t w = (int32_t)read_u32_le(data + 18);
        int32_t h = (int32_t)read_u32_le(data + 22);
        uint16_t planes = read_u16_le(data + 26);
        uint16_t bpp = read_u16_le(data + 28);
        uint32_t comp = read_u32_le(data + 30);
        if (planes != 1U) return BH_IMAGE_ERR_MALFORMED;
        if (comp != 0U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
        if (bpp != 24U && bpp != 32U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
        if (w == 0 || h == 0) return BH_IMAGE_ERR_DIMENSIONS;
        uint32_t width, height;
        if (w < 0) return BH_IMAGE_ERR_DIMENSIONS; /* width must be positive */
        width = (uint32_t)w;
        height = (uint32_t)(h < 0 ? -(int64_t)h : h);
        if (width > BH_IMAGE_MAX_DIMENSION || height > BH_IMAGE_MAX_DIMENSION || height == 0U)
            return BH_IMAGE_ERR_DIMENSIONS;
        out->width = width;
        out->height = height;
        out->format = (bpp == 24U) ? BH_IMAGE_FMT_RGB888 : BH_IMAGE_FMT_RGBA8888;
        return BH_IMAGE_OK;
    }
    /* PPM */
    if (size >= 2U && data[0] == 'P' && data[1] == '6') {
        uint32_t w, h, mv;
        size_t off;
        bh_image_status_t st = parse_ppm_header(data, size, &w, &h, &mv, &off);
        if (st != BH_IMAGE_OK) return st;
        out->width = w;
        out->height = h;
        out->format = BH_IMAGE_FMT_RGB888;
        return BH_IMAGE_OK;
    }
    /* QOI */
    if (size >= 4U && data[0] == 'q' && data[1] == 'o' && data[2] == 'i' && data[3] == 'f') {
        if (size < 14U) return BH_IMAGE_ERR_TRUNCATED;
        uint32_t w = read_u32_be(data + 4);
        uint32_t h = read_u32_be(data + 8);
        uint8_t ch = data[12];
        if (w == 0U || h == 0U) return BH_IMAGE_ERR_DIMENSIONS;
        if (w > BH_IMAGE_MAX_DIMENSION || h > BH_IMAGE_MAX_DIMENSION) return BH_IMAGE_ERR_DIMENSIONS;
        if (ch != 3U && ch != 4U) return BH_IMAGE_ERR_MALFORMED;
        out->width = w;
        out->height = h;
        out->format = (ch == 3U) ? BH_IMAGE_FMT_RGB888 : BH_IMAGE_FMT_RGBA8888;
        return BH_IMAGE_OK;
    }
    return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
}

bh_image_status_t bh_image_identify(const void *data, size_t size, bh_image_desc_t *out_desc) {
    return identify_memory((const uint8_t *)data, size, out_desc);
}

bh_image_status_t bh_image_identify_reader(bh_image_reader_t *reader,
                                          void *input_buf, size_t input_capacity,
                                          size_t *input_size, bh_image_desc_t *out_desc) {
    if (reader == NULL || reader->read == NULL || input_buf == NULL || out_desc == NULL)
        return BH_IMAGE_ERR_INVALID_ARGUMENT;
    size_t total = 0;
    int eof = 0;
    while (total < input_capacity && !eof) {
        size_t n = reader->read(reader->ctx, (uint8_t *)input_buf + total, input_capacity - total);
        if (n == (size_t)-1) return BH_IMAGE_ERR_MALFORMED;
        if (n == 0) { eof = 1; break; }
        total += n;
    }
    if (input_size) *input_size = total;
    return identify_memory((const uint8_t *)input_buf, total, out_desc);
}

bh_image_status_t bh_image_decode(const void *data, size_t size,
                                 bh_image_pixel_format_t requested_format,
                                 void *out_pixels, size_t out_size,
                                 bh_image_desc_t *out_desc) {
    if (data == NULL || out_pixels == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    bh_image_desc_t desc;
    bh_image_status_t st = identify_memory((const uint8_t *)data, size, &desc);
    if (st != BH_IMAGE_OK) return st;
    bh_image_pixel_format_t req = requested_format;
    if (req == BH_IMAGE_FMT_UNKNOWN) req = desc.format;

    /* dispatch */
#if BH_IMAGE_ENABLE_JPEG
    if (size >= 2U && ((const uint8_t *)data)[0] == 0xFFU && ((const uint8_t *)data)[1] == 0xD8U) {
        st = decode_jpeg((const uint8_t *)data, size, req, out_pixels, out_size, out_desc);
    } else
#endif
    if (size >= 2U && ((const uint8_t *)data)[0] == 'B' && ((const uint8_t *)data)[1] == 'M') {
        st = decode_bmp((const uint8_t *)data, size, req, out_pixels, out_size, out_desc);
    } else if (size >= 2U && ((const uint8_t *)data)[0] == 'P' && ((const uint8_t *)data)[1] == '6') {
        st = decode_ppm((const uint8_t *)data, size, req, out_pixels, out_size, out_desc);
    } else if (size >= 4U && ((const uint8_t *)data)[0] == 'q' && ((const uint8_t *)data)[1] == 'o' &&
               ((const uint8_t *)data)[2] == 'i' && ((const uint8_t *)data)[3] == 'f') {
        st = decode_qoi((const uint8_t *)data, size, req, out_pixels, out_size, out_desc);
#if BH_IMAGE_ENABLE_PNG_DECODE
    } else if (size >= 8U && ((const uint8_t *)data)[0] == 0x89 && ((const uint8_t *)data)[1] == 'P' &&
               ((const uint8_t *)data)[2] == 'N' && ((const uint8_t *)data)[3] == 'G') {
        st = decode_png((const uint8_t *)data, size, req, out_pixels, out_size, out_desc);
#endif
    } else {
        return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    }
    if (st == BH_IMAGE_OK && out_desc) {
        /* ensure desc format reflects requested */
        out_desc->format = req;
    }
    return st;
}

bh_image_status_t bh_image_decode_reader(bh_image_reader_t *reader,
                                        void *input_buf, size_t input_capacity,
                                        bh_image_pixel_format_t requested_format,
                                        void *out_pixels, size_t out_size,
                                        bh_image_desc_t *out_desc) {
    size_t input_size = 0;
    bh_image_status_t st = bh_image_identify_reader(reader, input_buf, input_capacity, &input_size, out_desc);
    if (st != BH_IMAGE_OK) return st;
    /* decode from buffer */
    return bh_image_decode(input_buf, input_size, requested_format, out_pixels, out_size, out_desc);
}

/* ---------- conversion ---------- */

bh_image_status_t bh_image_convert(const void *src, size_t src_buffer_size,
                                  uint32_t width, uint32_t height,
                                  bh_image_pixel_format_t src_format, size_t src_stride,
                                  void *dst, size_t dst_buffer_size,
                                  bh_image_pixel_format_t dst_format, size_t dst_stride) {
    if (src == NULL || dst == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    if (width == 0U || height == 0U) return BH_IMAGE_ERR_DIMENSIONS;
    uint32_t src_bpp = bh_image_format_bytes_per_pixel(src_format);
    uint32_t dst_bpp = bh_image_format_bytes_per_pixel(dst_format);
    if (src_bpp == 0U || dst_bpp == 0U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (width > BH_IMAGE_MAX_DIMENSION || height > BH_IMAGE_MAX_DIMENSION)
        return BH_IMAGE_ERR_DIMENSIONS;
    bh_image_status_t st = bh_image_validate_buffer(width, height, src_format, src_stride, src_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    st = bh_image_validate_buffer(width, height, dst_format, dst_stride, dst_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    if (buffers_overlap(src, src_buffer_size, dst, dst_buffer_size))
        return BH_IMAGE_ERR_OVERLAP;

    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t *srow = (const uint8_t *)src + (size_t)y * src_stride;
        uint8_t *drow = (uint8_t *)dst + (size_t)y * dst_stride;
        for (uint32_t x = 0; x < width; ++x) {
            bh_color_t c;
            read_color(src_format, srow + (size_t)x * src_bpp, &c);
            write_color(dst_format, drow + (size_t)x * dst_bpp, &c);
        }
    }
    return BH_IMAGE_OK;
}

/* ---------- transforms ---------- */

bh_image_status_t bh_image_crop(const void *src, size_t src_buffer_size,
                               uint32_t src_width, uint32_t src_height,
                               bh_image_pixel_format_t format, size_t src_stride,
                               uint32_t x, uint32_t y, uint32_t crop_width, uint32_t crop_height,
                               void *dst, size_t dst_buffer_size, size_t dst_stride) {
    if (src == NULL || dst == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    uint32_t bpp = bh_image_format_bytes_per_pixel(format);
    if (bpp == 0U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (src_width == 0U || src_height == 0U || crop_width == 0U || crop_height == 0U)
        return BH_IMAGE_ERR_DIMENSIONS;
    if (x > src_width || y > src_height) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    if (crop_width > src_width - x || crop_height > src_height - y)
        return BH_IMAGE_ERR_INVALID_ARGUMENT;
    bh_image_status_t st = bh_image_validate_buffer(src_width, src_height, format, src_stride, src_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    st = bh_image_validate_buffer(crop_width, crop_height, format, dst_stride, dst_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    if (buffers_overlap(src, src_buffer_size, dst, dst_buffer_size))
        return BH_IMAGE_ERR_OVERLAP;

    size_t row_bytes = (size_t)crop_width * bpp;
    for (uint32_t dy = 0; dy < crop_height; ++dy) {
        const uint8_t *srow = (const uint8_t *)src + (size_t)(y + dy) * src_stride + (size_t)x * bpp;
        uint8_t *drow = (uint8_t *)dst + (size_t)dy * dst_stride;
        bh_image_copy(drow, srow, row_bytes);
    }
    return BH_IMAGE_OK;
}

bh_image_status_t bh_image_flip_horizontal(const void *src, size_t src_buffer_size,
                                          uint32_t width, uint32_t height,
                                          bh_image_pixel_format_t format, size_t src_stride,
                                          void *dst, size_t dst_buffer_size, size_t dst_stride) {
    if (src == NULL || dst == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    uint32_t bpp = bh_image_format_bytes_per_pixel(format);
    if (bpp == 0U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (width == 0U || height == 0U) return BH_IMAGE_ERR_DIMENSIONS;
    bh_image_status_t st = bh_image_validate_buffer(width, height, format, src_stride, src_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    st = bh_image_validate_buffer(width, height, format, dst_stride, dst_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    if (buffers_overlap(src, src_buffer_size, dst, dst_buffer_size))
        return BH_IMAGE_ERR_OVERLAP;

    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t *srow = (const uint8_t *)src + (size_t)y * src_stride;
        uint8_t *drow = (uint8_t *)dst + (size_t)y * dst_stride;
        for (uint32_t x = 0; x < width; ++x) {
            bh_image_copy(drow + (size_t)x * bpp, srow + (size_t)(width - 1U - x) * bpp, bpp);
        }
    }
    return BH_IMAGE_OK;
}

bh_image_status_t bh_image_flip_vertical(const void *src, size_t src_buffer_size,
                                        uint32_t width, uint32_t height,
                                        bh_image_pixel_format_t format, size_t src_stride,
                                        void *dst, size_t dst_buffer_size, size_t dst_stride) {
    if (src == NULL || dst == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    uint32_t bpp = bh_image_format_bytes_per_pixel(format);
    if (bpp == 0U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (width == 0U || height == 0U) return BH_IMAGE_ERR_DIMENSIONS;
    bh_image_status_t st = bh_image_validate_buffer(width, height, format, src_stride, src_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    st = bh_image_validate_buffer(width, height, format, dst_stride, dst_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    if (buffers_overlap(src, src_buffer_size, dst, dst_buffer_size))
        return BH_IMAGE_ERR_OVERLAP;

    size_t row_bytes = (size_t)width * bpp;
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t *srow = (const uint8_t *)src + (size_t)(height - 1U - y) * src_stride;
        uint8_t *drow = (uint8_t *)dst + (size_t)y * dst_stride;
        bh_image_copy(drow, srow, row_bytes);
    }
    return BH_IMAGE_OK;
}

bh_image_status_t bh_image_rotate_90(const void *src, size_t src_buffer_size,
                                    uint32_t width, uint32_t height,
                                    bh_image_pixel_format_t format, size_t src_stride,
                                    void *dst, size_t dst_buffer_size, size_t dst_stride) {
    if (src == NULL || dst == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    uint32_t bpp = bh_image_format_bytes_per_pixel(format);
    if (bpp == 0U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (width == 0U || height == 0U) return BH_IMAGE_ERR_DIMENSIONS;
    if (width > BH_IMAGE_MAX_DIMENSION || height > BH_IMAGE_MAX_DIMENSION) return BH_IMAGE_ERR_DIMENSIONS;
    bh_image_status_t st = bh_image_validate_buffer(width, height, format, src_stride, src_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    /* dst dimensions: height x width */
    st = bh_image_validate_buffer(height, width, format, dst_stride, dst_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    if (buffers_overlap(src, src_buffer_size, dst, dst_buffer_size))
        return BH_IMAGE_ERR_OVERLAP;

    for (uint32_t y = 0; y < width; ++y) {
        for (uint32_t x = 0; x < height; ++x) {
            uint32_t src_x = width - 1U - y;
            uint32_t src_y = x;
            const uint8_t *sp = (const uint8_t *)src + (size_t)src_y * src_stride + (size_t)src_x * bpp;
            uint8_t *dp = (uint8_t *)dst + (size_t)y * dst_stride + (size_t)x * bpp;
            bh_image_copy(dp, sp, bpp);
        }
    }
    return BH_IMAGE_OK;
}

bh_image_status_t bh_image_rotate_180(const void *src, size_t src_buffer_size,
                                     uint32_t width, uint32_t height,
                                     bh_image_pixel_format_t format, size_t src_stride,
                                     void *dst, size_t dst_buffer_size, size_t dst_stride) {
    if (src == NULL || dst == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    uint32_t bpp = bh_image_format_bytes_per_pixel(format);
    if (bpp == 0U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (width == 0U || height == 0U) return BH_IMAGE_ERR_DIMENSIONS;
    bh_image_status_t st = bh_image_validate_buffer(width, height, format, src_stride, src_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    st = bh_image_validate_buffer(width, height, format, dst_stride, dst_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    if (buffers_overlap(src, src_buffer_size, dst, dst_buffer_size))
        return BH_IMAGE_ERR_OVERLAP;

    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t *sp = (const uint8_t *)src + (size_t)(height - 1U - y) * src_stride + (size_t)(width - 1U - x) * bpp;
            uint8_t *dp = (uint8_t *)dst + (size_t)y * dst_stride + (size_t)x * bpp;
            bh_image_copy(dp, sp, bpp);
        }
    }
    return BH_IMAGE_OK;
}

bh_image_status_t bh_image_rotate_270(const void *src, size_t src_buffer_size,
                                     uint32_t width, uint32_t height,
                                     bh_image_pixel_format_t format, size_t src_stride,
                                     void *dst, size_t dst_buffer_size, size_t dst_stride) {
    if (src == NULL || dst == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    uint32_t bpp = bh_image_format_bytes_per_pixel(format);
    if (bpp == 0U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (width == 0U || height == 0U) return BH_IMAGE_ERR_DIMENSIONS;
    bh_image_status_t st = bh_image_validate_buffer(width, height, format, src_stride, src_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    st = bh_image_validate_buffer(height, width, format, dst_stride, dst_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    if (buffers_overlap(src, src_buffer_size, dst, dst_buffer_size))
        return BH_IMAGE_ERR_OVERLAP;

    for (uint32_t y = 0; y < width; ++y) {
        for (uint32_t x = 0; x < height; ++x) {
            uint32_t src_x = y;
            uint32_t src_y = height - 1U - x;
            const uint8_t *sp = (const uint8_t *)src + (size_t)src_y * src_stride + (size_t)src_x * bpp;
            uint8_t *dp = (uint8_t *)dst + (size_t)y * dst_stride + (size_t)x * bpp;
            bh_image_copy(dp, sp, bpp);
        }
    }
    return BH_IMAGE_OK;
}

bh_image_status_t bh_image_resize_nearest(const void *src, size_t src_buffer_size,
                                         uint32_t src_width, uint32_t src_height,
                                         bh_image_pixel_format_t format, size_t src_stride,
                                         uint32_t dst_width, uint32_t dst_height,
                                         void *dst, size_t dst_buffer_size, size_t dst_stride) {
    if (src == NULL || dst == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    uint32_t bpp = bh_image_format_bytes_per_pixel(format);
    if (bpp == 0U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (src_width == 0U || src_height == 0U || dst_width == 0U || dst_height == 0U)
        return BH_IMAGE_ERR_DIMENSIONS;
    if (src_width > BH_IMAGE_MAX_DIMENSION || src_height > BH_IMAGE_MAX_DIMENSION ||
        dst_width > BH_IMAGE_MAX_DIMENSION || dst_height > BH_IMAGE_MAX_DIMENSION)
        return BH_IMAGE_ERR_DIMENSIONS;
    bh_image_status_t st = bh_image_validate_buffer(src_width, src_height, format, src_stride, src_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    st = bh_image_validate_buffer(dst_width, dst_height, format, dst_stride, dst_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    if (buffers_overlap(src, src_buffer_size, dst, dst_buffer_size))
        return BH_IMAGE_ERR_OVERLAP;

    for (uint32_t dy = 0; dy < dst_height; ++dy) {
        uint32_t src_y = (uint32_t)(((uint64_t)dy * src_height) / dst_height);
        if (src_y >= src_height) src_y = src_height - 1U;
        for (uint32_t dx = 0; dx < dst_width; ++dx) {
            uint32_t src_x = (uint32_t)(((uint64_t)dx * src_width) / dst_width);
            if (src_x >= src_width) src_x = src_width - 1U;
            const uint8_t *sp = (const uint8_t *)src + (size_t)src_y * src_stride + (size_t)src_x * bpp;
            uint8_t *dp = (uint8_t *)dst + (size_t)dy * dst_stride + (size_t)dx * bpp;
            bh_image_copy(dp, sp, bpp);
        }
    }
    return BH_IMAGE_OK;
}

bh_image_status_t bh_image_resize_bilinear(const void *src, size_t src_buffer_size,
                                          uint32_t src_width, uint32_t src_height,
                                          bh_image_pixel_format_t format, size_t src_stride,
                                          uint32_t dst_width, uint32_t dst_height,
                                          void *dst, size_t dst_buffer_size, size_t dst_stride) {
    if (src == NULL || dst == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    uint32_t bpp = bh_image_format_bytes_per_pixel(format);
    if (bpp == 0U) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (src_width == 0U || src_height == 0U || dst_width == 0U || dst_height == 0U)
        return BH_IMAGE_ERR_DIMENSIONS;
    if (src_width > BH_IMAGE_MAX_DIMENSION || src_height > BH_IMAGE_MAX_DIMENSION ||
        dst_width > BH_IMAGE_MAX_DIMENSION || dst_height > BH_IMAGE_MAX_DIMENSION)
        return BH_IMAGE_ERR_DIMENSIONS;
    bh_image_status_t st = bh_image_validate_buffer(src_width, src_height, format, src_stride, src_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    st = bh_image_validate_buffer(dst_width, dst_height, format, dst_stride, dst_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    if (buffers_overlap(src, src_buffer_size, dst, dst_buffer_size))
        return BH_IMAGE_ERR_OVERLAP;

    /* fixed-point helpers */
    for (uint32_t dy = 0; dy < dst_height; ++dy) {
        /* src y coordinate in fixed point (Q16) */
        uint32_t y_src_fp;
        if (dst_height == 1U) y_src_fp = 0U;
        else y_src_fp = (uint32_t)(((uint64_t)dy * (src_height - 1U) << 16) / (dst_height - 1U));
        uint32_t y0 = y_src_fp >> 16;
        uint32_t wy = y_src_fp & 0xFFFFU;
        if (y0 >= src_height) { y0 = src_height - 1U; wy = 0U; }
        uint32_t y1 = (y0 + 1U < src_height) ? (y0 + 1U) : y0;

        for (uint32_t dx = 0; dx < dst_width; ++dx) {
            uint32_t x_src_fp;
            if (dst_width == 1U) x_src_fp = 0U;
            else x_src_fp = (uint32_t)(((uint64_t)dx * (src_width - 1U) << 16) / (dst_width - 1U));
            uint32_t x0 = x_src_fp >> 16;
            uint32_t wx = x_src_fp & 0xFFFFU;
            if (x0 >= src_width) { x0 = src_width - 1U; wx = 0U; }
            uint32_t x1 = (x0 + 1U < src_width) ? (x0 + 1U) : x0;

            const uint8_t *p00 = (const uint8_t *)src + (size_t)y0 * src_stride + (size_t)x0 * bpp;
            const uint8_t *p10 = (const uint8_t *)src + (size_t)y0 * src_stride + (size_t)x1 * bpp;
            const uint8_t *p01 = (const uint8_t *)src + (size_t)y1 * src_stride + (size_t)x0 * bpp;
            const uint8_t *p11 = (const uint8_t *)src + (size_t)y1 * src_stride + (size_t)x1 * bpp;
            uint8_t *dp = (uint8_t *)dst + (size_t)dy * dst_stride + (size_t)dx * bpp;

            /* weights in Q16 */
            uint32_t w00 = ((0x10000U - wx) * (0x10000U - wy)) >> 16;
            uint32_t w10 = (wx * (0x10000U - wy)) >> 16;
            uint32_t w01 = ((0x10000U - wx) * wy) >> 16;
            uint32_t w11 = (wx * wy) >> 16;

            for (uint32_t b = 0; b < bpp; ++b) {
                uint32_t v = (uint32_t)p00[b] * w00 + (uint32_t)p10[b] * w10 +
                             (uint32_t)p01[b] * w01 + (uint32_t)p11[b] * w11;
                v >>= 16;
                if (v > 255U) v = 255U;
                dp[b] = (uint8_t)v;
            }
        }
    }
    return BH_IMAGE_OK;
}

bh_image_status_t bh_image_to_grayscale(const void *src, size_t src_buffer_size,
                                       uint32_t width, uint32_t height,
                                       bh_image_pixel_format_t src_format, size_t src_stride,
                                       void *dst, size_t dst_buffer_size, size_t dst_stride) {
    return bh_image_convert(src, src_buffer_size, width, height, src_format, src_stride,
                            dst, dst_buffer_size, BH_IMAGE_FMT_GRAY8, dst_stride);
}

/* reader wrappers already defined above */

#if BH_IMAGE_ENABLE_PNG_DECODE

static uint8_t png_paeth(uint8_t a, uint8_t b, uint8_t c) {
    int p = (int)a + (int)b - (int)c;
    int pa = p > (int)a ? p - (int)a : (int)a - p;
    int pb = p > (int)b ? p - (int)b : (int)b - p;
    int pc = p > (int)c ? p - (int)c : (int)c - p;
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

static bh_image_status_t decode_png(const uint8_t *data, size_t size,
                                   bh_image_pixel_format_t requested,
                                   void *out_pixels, size_t out_size,
                                   bh_image_desc_t *out_desc) {
    if (data == NULL || out_pixels == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    if (size < 8U) return BH_IMAGE_ERR_TRUNCATED;

    /* signature */
    static const uint8_t sig[8] = {0x89,'P','N','G',0x0D,0x0A,0x1A,0x0A};
    for (int i = 0; i < 8; i++) if (data[i] != sig[i]) return BH_IMAGE_ERR_MALFORMED;

    /* chunk collection */
    struct { const uint8_t *data; size_t size; } idats[256];
    int nidat = 0;
    uint8_t plte[256*3];
    int nplte = 0;
    uint8_t trns[256];
    int ntrns = 0;
    int has_trns = 0;

    uint32_t width = 0, height = 0;
    uint8_t bitdepth = 0, colortype = 0, interlace = 0;
    int seen_ihdr = 0, seen_iend = 0, seen_idat = 0;

    size_t pos = 8;
    while (pos < size) {
        if (pos + 12 > size) return BH_IMAGE_ERR_TRUNCATED;
        uint32_t clen = read_u32_be(data + pos);
        if (clen > size || pos + 12 + clen > size) return BH_IMAGE_ERR_TRUNCATED;
        const uint8_t *type = data + pos + 4;
        const uint8_t *cdata = data + pos + 8;
        const uint8_t *crcp = data + pos + 8 + clen;
        uint32_t stored_crc = read_u32_be(crcp);
        /* compute crc over type+data incrementally */
        uint32_t c = 0xFFFFFFFFu;
        for (int i = 0; i < 4; i++) {
            c ^= type[i];
            for (int b = 0; b < 8; b++) {
                uint32_t m = (uint32_t)-(int)(c & 1u);
                c = (c >> 1) ^ (0xEDB88320u & m);
            }
        }
        for (size_t i = 0; i < clen; i++) {
            c ^= cdata[i];
            for (int b = 0; b < 8; b++) {
                uint32_t m = (uint32_t)-(int)(c & 1u);
                c = (c >> 1) ^ (0xEDB88320u & m);
            }
        }
        c = ~c;
        if (c != stored_crc) return BH_IMAGE_ERR_MALFORMED;

        if (!seen_ihdr) {
            if (!(type[0]=='I' && type[1]=='H' && type[2]=='D' && type[3]=='R'))
                return BH_IMAGE_ERR_MALFORMED;
            if (clen != 13) return BH_IMAGE_ERR_MALFORMED;
            width = read_u32_be(cdata);
            height = read_u32_be(cdata + 4);
            bitdepth = cdata[8];
            colortype = cdata[9];
            uint8_t comp = cdata[10];
            uint8_t filter = cdata[11];
            interlace = cdata[12];
            if (bitdepth != 8) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
            if (comp != 0 || filter != 0) return BH_IMAGE_ERR_MALFORMED;
            if (interlace != 0) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
            if (colortype != 0 && colortype != 2 && colortype != 3 && colortype != 4 && colortype != 6)
                return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
            if (width == 0 || height == 0) return BH_IMAGE_ERR_DIMENSIONS;
            if (width > BH_IMAGE_MAX_DIMENSION || height > BH_IMAGE_MAX_DIMENSION)
                return BH_IMAGE_ERR_DIMENSIONS;
            uint64_t pixels = (uint64_t)width * (uint64_t)height;
            if (pixels > BH_IMAGE_MAX_PIXELS) return BH_IMAGE_ERR_BUDGET_EXCEEDED;
            seen_ihdr = 1;
        } else if (type[0]=='I' && type[1]=='E' && type[2]=='N' && type[3]=='D') {
            if (clen != 0) return BH_IMAGE_ERR_MALFORMED;
            seen_iend = 1;
            pos += 12 + clen;
            break;
        } else if (type[0]=='I' && type[1]=='D' && type[2]=='A' && type[3]=='T') {
            if (nidat >= 256) return BH_IMAGE_ERR_MALFORMED;
            idats[nidat].data = cdata;
            idats[nidat].size = clen;
            nidat++;
            seen_idat = 1;
        } else if (type[0]=='P' && type[1]=='L' && type[2]=='T' && type[3]=='E') {
            if (colortype != 3) return BH_IMAGE_ERR_MALFORMED; /* PLTE only indexed critical-ish */
            if (clen % 3 != 0 || clen > 256*3) return BH_IMAGE_ERR_MALFORMED;
            nplte = clen / 3;
            for (size_t i = 0; i < (size_t)clen; i++) plte[i] = cdata[i];
        } else if (type[0]=='t' && type[1]=='R' && type[2]=='N' && type[3]=='S') {
            if (colortype == 3) {
                if (clen > (size_t)nplte) return BH_IMAGE_ERR_MALFORMED;
                ntrns = clen;
                for (size_t i = 0; i < clen; i++) trns[i] = cdata[i];
                has_trns = 1;
            } else if (colortype == 0) {
                /* grayscale tRNS: 2 bytes gray value */
                has_trns = 1;
                /* store in trns[0..1] */
                if (clen != 2) return BH_IMAGE_ERR_MALFORMED;
                trns[0] = cdata[0]; trns[1] = cdata[1];
                ntrns = 2;
            } else if (colortype == 2) {
                if (clen != 6) return BH_IMAGE_ERR_MALFORMED;
                for (int i = 0; i < 6; i++) trns[i] = cdata[i];
                ntrns = 6;
                has_trns = 1;
            } else {
                return BH_IMAGE_ERR_MALFORMED;
            }
        } else {
            /* unknown chunk */
            if (type[0] >= 'A' && type[0] <= 'Z') {
                /* critical unknown */
                return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
            }
            /* ancillary: skip */
        }

        pos += 12 + clen;
    }

    if (!seen_ihdr || !seen_idat || !seen_iend) return BH_IMAGE_ERR_MALFORMED;
    if (colortype == 3 && nplte == 0) return BH_IMAGE_ERR_MALFORMED;

    /* determine png bpp */
    int png_bpp = 0;
    switch (colortype) {
        case 0: png_bpp = 1; break;
        case 2: png_bpp = 3; break;
        case 3: png_bpp = 1; break;
        case 4: png_bpp = 2; break;
        case 6: png_bpp = 4; break;
        default: return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    }

    /* inflate */
    size_t row_bytes = (size_t)width * png_bpp;
    size_t raw_size = (size_t)height * (1 + row_bytes);
    if (raw_size > BH_IMAGE_MAX_DECODED_BYTES) return BH_IMAGE_ERR_BUDGET_EXCEEDED;

    uint8_t *raw = (uint8_t *)malloc(raw_size);
    if (!raw) return BH_IMAGE_ERR_BUFFER_TOO_SMALL;

    /* segments */
    const uint8_t *segs[256];
    size_t seglens[256];
    for (int i = 0; i < nidat; i++) {
        segs[i] = idats[i].data;
        seglens[i] = idats[i].size;
    }
    size_t raw_len = 0;
    bh_image_status_t st = bh_deflate_inflate_zlib_segments(segs, seglens, nidat, raw, raw_size, &raw_len);
    if (st != BH_IMAGE_OK) { free(raw); return st; }
    if (raw_len != raw_size) { free(raw); return BH_IMAGE_ERR_TRUNCATED; }

    /* output setup */
    bh_image_pixel_format_t req = requested;
    if (req == BH_IMAGE_FMT_UNKNOWN) {
        if (colortype == 0 || colortype == 4) req = BH_IMAGE_FMT_RGBA8888; /* default? */
        else if (colortype == 2 || colortype == 3) req = BH_IMAGE_FMT_RGB888;
        else if (colortype == 6) req = BH_IMAGE_FMT_RGBA8888;
    }
    /* Actually default to RGBA8888 for alpha types, RGB888 otherwise */
    if (requested == BH_IMAGE_FMT_UNKNOWN) {
        if (colortype == 6 || colortype == 4) req = BH_IMAGE_FMT_RGBA8888;
        else req = BH_IMAGE_FMT_RGB888;
    }

    uint32_t out_bpp = bh_image_format_bytes_per_pixel(req);
    if (out_bpp == 0) { free(raw); return BH_IMAGE_ERR_UNSUPPORTED_FORMAT; }
    size_t out_stride = 0;
    if (!safe_checked_mul_size(out_bpp, width, &out_stride)) { free(raw); return BH_IMAGE_ERR_OVERFLOW; }
    size_t out_total = 0;
    if (!safe_checked_mul_size(out_stride, height, &out_total)) { free(raw); return BH_IMAGE_ERR_OVERFLOW; }
    if (out_size < out_total) { free(raw); return BH_IMAGE_ERR_BUFFER_TOO_SMALL; }

    /* unfilter + convert */
    /* allocate prev row buffer */
    uint8_t *prev = (uint8_t *)malloc(row_bytes);
    if (row_bytes > 0 && !prev) { free(raw); return BH_IMAGE_ERR_BUFFER_TOO_SMALL; }

    for (uint32_t y = 0; y < height; ++y) {
        uint8_t *row = raw + y * (1 + row_bytes) + 1;
        uint8_t filter = raw[y * (1 + row_bytes)];
        if (filter > 4) { free(raw); free(prev); return BH_IMAGE_ERR_MALFORMED; }
        /* unfilter */
        for (uint32_t x = 0; x < width; ++x) {
            for (int b = 0; b < png_bpp; ++b) {
                uint8_t left = (x > 0) ? row[(x-1)*png_bpp + b] : 0;
                uint8_t up = (y > 0) ? prev[x*png_bpp + b] : 0;
                uint8_t upleft = (x > 0 && y > 0) ? prev[(x-1)*png_bpp + b] : 0;
                uint8_t val = row[x*png_bpp + b];
                switch (filter) {
                    case 0: break;
                    case 1: val = (uint8_t)(val + left); break;
                    case 2: val = (uint8_t)(val + up); break;
                    case 3: val = (uint8_t)(val + ((left + up) / 2)); break;
                    case 4: val = (uint8_t)(val + png_paeth(left, up, upleft)); break;
                }
                row[x*png_bpp + b] = val;
            }
        }
        /* convert row to output */
        uint8_t *dst_row = (uint8_t *)out_pixels + (size_t)y * out_stride;
        for (uint32_t x = 0; x < width; ++x) {
            bh_color_t c;
            const uint8_t *sp = row + (size_t)x * png_bpp;
            if (colortype == 0) {
                c.r = c.g = c.b = sp[0]; c.a = 255;
                if (has_trns && ntrns >= 2) {
                    uint16_t grayval = ((uint16_t)trns[0] << 8) | trns[1];
                    if (sp[0] == (uint8_t)(grayval & 0xFF) && grayval <= 255) c.a = 0; /* approximate */
                }
            } else if (colortype == 2) {
                c.r = sp[0]; c.g = sp[1]; c.b = sp[2]; c.a = 255;
                if (has_trns && ntrns >= 6) {
                    if (sp[0]==trns[1] && sp[1]==trns[3] && sp[2]==trns[5]) c.a = 0;
                }
            } else if (colortype == 4) {
                c.r = c.g = c.b = sp[0]; c.a = sp[1];
            } else if (colortype == 6) {
                c.r = sp[0]; c.g = sp[1]; c.b = sp[2]; c.a = sp[3];
            } else if (colortype == 3) {
                int idx = sp[0];
                if (idx >= nplte) { free(raw); free(prev); return BH_IMAGE_ERR_MALFORMED; }
                c.r = plte[idx*3];
                c.g = plte[idx*3+1];
                c.b = plte[idx*3+2];
                c.a = 255;
                if (has_trns && idx < ntrns) c.a = trns[idx];
            }
            write_color(req, dst_row + (size_t)x * out_bpp, &c);
        }
        /* save prev row (filtered original row before conversion? need unfiltered row for next row's up) */
        /* prev should hold unfiltered current row; row already unfiltered. copy */
        if (y < height) {
            bh_image_copy(prev, row, row_bytes); /* row points into raw, but row_bytes bytes */
        }
    }

    free(raw);
    free(prev);

    if (out_desc) {
        out_desc->width = width;
        out_desc->height = height;
        out_desc->format = req;
    }
    return BH_IMAGE_OK;
}

#endif /* BH_IMAGE_ENABLE_PNG_DECODE */

#if BH_IMAGE_ENABLE_PNG_ENCODE

static bh_image_status_t write_all(bh_image_write_fn w, void *ctx, const void *buf, size_t len) {
    if (w == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    size_t done = 0;
    while (done < len) {
        size_t n = w(ctx, (const uint8_t *)buf + done, len - done);
        if (n == 0) return BH_IMAGE_ERR_BUFFER_TOO_SMALL;
        done += n;
    }
    return BH_IMAGE_OK;
}

bh_image_status_t bh_image_encode_png(const void *pixels, size_t src_buffer_size,
                                     uint32_t width, uint32_t height,
                                     bh_image_pixel_format_t format, size_t stride,
                                     bh_image_write_fn writer, void *writer_ctx) {
    if (pixels == NULL || writer == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    if (width == 0 || height == 0) return BH_IMAGE_ERR_DIMENSIONS;
    if (width > BH_IMAGE_MAX_DIMENSION || height > BH_IMAGE_MAX_DIMENSION)
        return BH_IMAGE_ERR_DIMENSIONS;
    uint32_t src_bpp = bh_image_format_bytes_per_pixel(format);
    if (src_bpp == 0) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    bh_image_status_t st = bh_image_validate_buffer(width, height, format, stride, src_buffer_size);
    if (st != BH_IMAGE_OK) return st;

    int has_alpha = (format == BH_IMAGE_FMT_RGBA8888 || format == BH_IMAGE_FMT_ARGB8888);
    uint8_t png_bpp = has_alpha ? 4 : 3;
    uint8_t color_type = has_alpha ? 6 : 2;

    size_t row_bytes = (size_t)width * png_bpp;
    /* check raw_size */
    uint64_t raw_size64 = (uint64_t)height * ((uint64_t)width * png_bpp + 1);
    if (raw_size64 > BH_IMAGE_MAX_DECODED_BYTES) return BH_IMAGE_ERR_BUDGET_EXCEEDED;
    size_t raw_size = (size_t)raw_size64;

    /* PNG signature */
    static const uint8_t sig[8] = {0x89,'P','N','G',0x0D,0x0A,0x1A,0x0A};
    st = write_all(writer, writer_ctx, sig, 8);
    if (st != BH_IMAGE_OK) return st;

    /* IHDR chunk */
    uint8_t ihdr[13];
    ihdr[0] = (uint8_t)(width >> 24); ihdr[1] = (uint8_t)(width >> 16);
    ihdr[2] = (uint8_t)(width >> 8); ihdr[3] = (uint8_t)width;
    ihdr[4] = (uint8_t)(height >> 24); ihdr[5] = (uint8_t)(height >> 16);
    ihdr[6] = (uint8_t)(height >> 8); ihdr[7] = (uint8_t)height;
    ihdr[8] = 8; /* bit depth */
    ihdr[9] = color_type;
    ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0; /* comp/filter/interlace */

    /* write chunk: length, type, data, crc */
    uint8_t lenbuf[4];
    lenbuf[0]=(uint8_t)(13>>24); lenbuf[1]=(uint8_t)(13>>16); lenbuf[2]=(uint8_t)(13>>8); lenbuf[3]=(uint8_t)13;
    st = write_all(writer, writer_ctx, lenbuf, 4); if (st != BH_IMAGE_OK) return st;
    st = write_all(writer, writer_ctx, "IHDR", 4); if (st != BH_IMAGE_OK) return st;
    st = write_all(writer, writer_ctx, ihdr, 13); if (st != BH_IMAGE_OK) return st;
    /* crc over IHDR + ihdr */
    uint32_t crc = 0xFFFFFFFFu;
    const char *t = "IHDR";
    for (int i = 0; i < 4; i++) { crc ^= (uint8_t)t[i]; for (int b=0;b<8;b++){uint32_t m=(uint32_t)-(int)(crc&1u);crc=(crc>>1)^(0xEDB88320u&m);} }
    for (int i = 0; i < 13; i++) { crc ^= ihdr[i]; for (int b=0;b<8;b++){uint32_t m=(uint32_t)-(int)(crc&1u);crc=(crc>>1)^(0xEDB88320u&m);} }
    crc = ~crc;
    lenbuf[0]=(uint8_t)(crc>>24); lenbuf[1]=(uint8_t)(crc>>16); lenbuf[2]=(uint8_t)(crc>>8); lenbuf[3]=(uint8_t)crc;
    st = write_all(writer, writer_ctx, lenbuf, 4); if (st != BH_IMAGE_OK) return st;

    /* IDAT: compressed size */
    size_t blocks = (raw_size + 65534) / 65535;
    if (blocks == 0) blocks = 1;
    size_t compressed_size = 2 + blocks * 5 + raw_size + 4;

    /* write IDAT header */
    lenbuf[0]=(uint8_t)(compressed_size>>24); lenbuf[1]=(uint8_t)(compressed_size>>16);
    lenbuf[2]=(uint8_t)(compressed_size>>8); lenbuf[3]=(uint8_t)compressed_size;
    st = write_all(writer, writer_ctx, lenbuf, 4); if (st != BH_IMAGE_OK) return st;
    st = write_all(writer, writer_ctx, "IDAT", 4); if (st != BH_IMAGE_OK) return st;

    /* CRC state for IDAT type+data */
    uint32_t idat_crc = 0xFFFFFFFFu;
    for (int i = 0; i < 4; i++) { idat_crc ^= (uint8_t)"IDAT"[i]; for (int b=0;b<8;b++){uint32_t m=(uint32_t)-(int)(idat_crc&1u);idat_crc=(idat_crc>>1)^(0xEDB88320u&m);} }

    /* zlib header */
    uint8_t zlib_hdr[2] = {0x78, 0x01};
    st = write_all(writer, writer_ctx, zlib_hdr, 2); if (st != BH_IMAGE_OK) return st;
    for (int i = 0; i < 2; i++) { idat_crc ^= zlib_hdr[i]; for (int b=0;b<8;b++){uint32_t m=(uint32_t)-(int)(idat_crc&1u);idat_crc=(idat_crc>>1)^(0xEDB88320u&m);} }

    /* Adler-32 */
    uint32_t adler_a = 1, adler_b = 0;

    /* block buffer */
    uint8_t *block = (uint8_t *)malloc(65535);
    if (!block) return BH_IMAGE_ERR_BUFFER_TOO_SMALL;
    size_t block_len = 0;

    /* helper to flush block */
    /* We'll inline: when block full, write non-final block */
    uint8_t *rowbuf = (uint8_t *)malloc(row_bytes + 1);
    if (!rowbuf) { free(block); return BH_IMAGE_ERR_BUFFER_TOO_SMALL; }

    for (uint32_t y = 0; y < height; ++y) {
        /* build row */
        rowbuf[0] = 0; /* filter None */
        const uint8_t *src_row = (const uint8_t *)pixels + (size_t)y * stride;
        for (uint32_t x = 0; x < width; ++x) {
            bh_color_t c;
            read_color(format, src_row + (size_t)x * src_bpp, &c);
            uint8_t *dstp = rowbuf + 1 + (size_t)x * png_bpp;
            if (png_bpp == 3) {
                dstp[0] = c.r; dstp[1] = c.g; dstp[2] = c.b;
            } else {
                dstp[0] = c.r; dstp[1] = c.g; dstp[2] = c.b; dstp[3] = c.a;
            }
        }
        /* write row bytes (1 + row_bytes) to deflate stream */
        size_t row_total = 1 + row_bytes;
        for (size_t i = 0; i < row_total; ++i) {
            uint8_t byte = rowbuf[i];
            /* update adler */
            adler_a = (adler_a + byte) % 65521u;
            adler_b = (adler_b + adler_a) % 65521u;
            /* append to block */
            if (block_len == 65535) {
                /* flush non-final block */
                /* header */
                uint8_t hdr[5];
                hdr[0] = 0; /* not final */
                hdr[1] = 0xFF; hdr[2] = 0xFF;
                hdr[3] = 0x00; hdr[4] = 0x00;
                /* write header */
                st = write_all(writer, writer_ctx, hdr, 5);
                if (st != BH_IMAGE_OK) { free(block); free(rowbuf); return st; }
                for (int h = 0; h < 5; h++) { idat_crc ^= hdr[h]; for (int b=0;b<8;b++){uint32_t m=(uint32_t)-(int)(idat_crc&1u);idat_crc=(idat_crc>>1)^(0xEDB88320u&m);} }
                st = write_all(writer, writer_ctx, block, block_len);
                if (st != BH_IMAGE_OK) { free(block); free(rowbuf); return st; }
                for (size_t k = 0; k < block_len; k++) { idat_crc ^= block[k]; for (int b=0;b<8;b++){uint32_t m=(uint32_t)-(int)(idat_crc&1u);idat_crc=(idat_crc>>1)^(0xEDB88320u&m);} }
                block_len = 0;
            }
            block[block_len++] = byte;
            /* update idat crc when flushing only; need update per byte? We'll update at flush for data; but for last block too. For zlib header and block headers updated. For block data, update at flush. However idat_crc must cover all compressed bytes including data. We update data at flush. Good. But if no flush until end, data not yet crc'd. We'll crc data at final flush. */
        }
    }

    /* final block */
    {
        uint8_t hdr[5];
        hdr[0] = 1; /* final */
        size_t part = block_len;
        hdr[1] = (uint8_t)(part & 0xFF);
        hdr[2] = (uint8_t)((part >> 8) & 0xFF);
        uint32_t nlen = (~part) & 0xFFFF;
        hdr[3] = (uint8_t)(nlen & 0xFF);
        hdr[4] = (uint8_t)((nlen >> 8) & 0xFF);
        st = write_all(writer, writer_ctx, hdr, 5);
        if (st != BH_IMAGE_OK) { free(block); free(rowbuf); return st; }
        for (int h = 0; h < 5; h++) { idat_crc ^= hdr[h]; for (int b=0;b<8;b++){uint32_t m=(uint32_t)-(int)(idat_crc&1u);idat_crc=(idat_crc>>1)^(0xEDB88320u&m);} }
        st = write_all(writer, writer_ctx, block, block_len);
        if (st != BH_IMAGE_OK) { free(block); free(rowbuf); return st; }
        for (size_t k = 0; k < block_len; k++) { idat_crc ^= block[k]; for (int b=0;b<8;b++){uint32_t m=(uint32_t)-(int)(idat_crc&1u);idat_crc=(idat_crc>>1)^(0xEDB88320u&m);} }
    }

    /* write adler */
    uint8_t adler_bytes[4];
    uint32_t adler = (adler_b << 16) | adler_a;
    adler_bytes[0] = (uint8_t)(adler >> 24);
    adler_bytes[1] = (uint8_t)(adler >> 16);
    adler_bytes[2] = (uint8_t)(adler >> 8);
    adler_bytes[3] = (uint8_t)adler;
    st = write_all(writer, writer_ctx, adler_bytes, 4);
    if (st != BH_IMAGE_OK) { free(block); free(rowbuf); return st; }
    for (int i = 0; i < 4; i++) { idat_crc ^= adler_bytes[i]; for (int b=0;b<8;b++){uint32_t m=(uint32_t)-(int)(idat_crc&1u);idat_crc=(idat_crc>>1)^(0xEDB88320u&m);} }

    free(block);
    free(rowbuf);

    /* finish IDAT crc */
    idat_crc = ~idat_crc;
    lenbuf[0]=(uint8_t)(idat_crc>>24); lenbuf[1]=(uint8_t)(idat_crc>>16);
    lenbuf[2]=(uint8_t)(idat_crc>>8); lenbuf[3]=(uint8_t)idat_crc;
    st = write_all(writer, writer_ctx, lenbuf, 4);
    if (st != BH_IMAGE_OK) return st;

    /* IEND chunk */
    lenbuf[0]=0; lenbuf[1]=0; lenbuf[2]=0; lenbuf[3]=0;
    st = write_all(writer, writer_ctx, lenbuf, 4); if (st != BH_IMAGE_OK) return st;
    st = write_all(writer, writer_ctx, "IEND", 4); if (st != BH_IMAGE_OK) return st;
    /* crc for IEND (type only) */
    crc = 0xFFFFFFFFu;
    const char *ie = "IEND";
    for (int i = 0; i < 4; i++) { crc ^= (uint8_t)ie[i]; for (int b=0;b<8;b++){uint32_t m=(uint32_t)-(int)(crc&1u);crc=(crc>>1)^(0xEDB88320u&m);} }
    crc = ~crc;
    lenbuf[0]=(uint8_t)(crc>>24); lenbuf[1]=(uint8_t)(crc>>16);
    lenbuf[2]=(uint8_t)(crc>>8); lenbuf[3]=(uint8_t)crc;
    st = write_all(writer, writer_ctx, lenbuf, 4);
    return st;
}

bh_image_status_t bh_png_encode(const void *pixels, size_t src_buffer_size,
                               uint32_t width, uint32_t height,
                               bh_image_pixel_format_t format, size_t stride,
                               bh_image_write_fn writer, void *writer_ctx) {
    return bh_image_encode_png(pixels, src_buffer_size, width, height, format, stride, writer, writer_ctx);
}

#endif /* BH_IMAGE_ENABLE_PNG_ENCODE */
