/* SPDX-License-Identifier: MIT */
#include "blit.h"


static int buffers_overlap(const void *a, size_t a_size, const void *b, size_t b_size) {
    if (a == NULL || b == NULL) return 0;
    uintptr_t as = (uintptr_t)a, ae = as + a_size;
    uintptr_t bs = (uintptr_t)b, be = bs + b_size;
    if (ae < as || be < bs) return 1;
    return as < be && bs < ae;
}

bool bh_gfx_clip_blit(int32_t src_w, int32_t src_h,
                      int32_t dst_w, int32_t dst_h,
                      int32_t *src_x, int32_t *src_y,
                      int32_t *dst_x, int32_t *dst_y,
                      uint32_t *w, uint32_t *h) {
    if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) return false;
    if (!src_x || !src_y || !dst_x || !dst_y || !w || !h) return false;
    if (*w == 0 || *h == 0) return false;
    if (*src_x >= src_w || *dst_x >= dst_w) return false;
    if (*src_y >= src_h || *dst_y >= dst_h) return false;

    /* Clip width. */
    if (*src_x < 0) { int32_t d = -*src_x; *src_x = 0; *dst_x += d; if (*w <= (uint32_t)d) return false; *w -= (uint32_t)d; }
    if (*dst_x < 0) { int32_t d = -*dst_x; *dst_x = 0; *src_x += d; if (*w <= (uint32_t)d) return false; *w -= (uint32_t)d; }
    if ((int64_t)*src_x + (int64_t)*w > src_w) {
        uint32_t nw = (uint32_t)(src_w - *src_x);
        if (nw < *w) *w = nw;
    }
    if ((int64_t)*dst_x + (int64_t)*w > dst_w) {
        uint32_t nw = (uint32_t)(dst_w - *dst_x);
        if (nw < *w) *w = nw;
    }
    /* Clip height. */
    if (*src_y < 0) { int32_t d = -*src_y; *src_y = 0; *dst_y += d; if (*h <= (uint32_t)d) return false; *h -= (uint32_t)d; }
    if (*dst_y < 0) { int32_t d = -*dst_y; *dst_y = 0; *src_y += d; if (*h <= (uint32_t)d) return false; *h -= (uint32_t)d; }
    if ((int64_t)*src_y + (int64_t)*h > src_h) {
        uint32_t nh = (uint32_t)(src_h - *src_y);
        if (nh < *h) *h = nh;
    }
    if ((int64_t)*dst_y + (int64_t)*h > dst_h) {
        uint32_t nh = (uint32_t)(dst_h - *dst_y);
        if (nh < *h) *h = nh;
    }
    if (*w == 0 || *h == 0) return false;
    return true;
}

bh_image_status_t bh_gfx_blit_opaque(
    const void *src, size_t src_buffer_size, uint32_t src_width, uint32_t src_height,
    bh_image_pixel_format_t src_format, size_t src_stride,
    int32_t src_x, int32_t src_y,
    void *dst, size_t dst_buffer_size, uint32_t dst_width, uint32_t dst_height,
    bh_image_pixel_format_t dst_format, size_t dst_stride,
    int32_t dst_x, int32_t dst_y, uint32_t width, uint32_t height) {

    if (src == NULL || dst == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    uint32_t src_bpp = bh_image_format_bytes_per_pixel(src_format);
    uint32_t dst_bpp = bh_image_format_bytes_per_pixel(dst_format);
    if (src_bpp == 0u || dst_bpp == 0u) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (src_width == 0u || src_height == 0u || dst_width == 0u || dst_height == 0u)
        return BH_IMAGE_ERR_DIMENSIONS;

    bh_image_status_t st = bh_image_validate_buffer(src_width, src_height, src_format, src_stride, src_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    st = bh_image_validate_buffer(dst_width, dst_height, dst_format, dst_stride, dst_buffer_size);
    if (st != BH_IMAGE_OK) return st;

    if (buffers_overlap(src, src_buffer_size, dst, dst_buffer_size))
        return BH_IMAGE_ERR_OVERLAP;

    /* clip */
    int32_t sx = src_x, sy = src_y, dx = dst_x, dy = dst_y;
    uint32_t w = width, h = height;
    if (!bh_gfx_clip_blit((int32_t)src_width, (int32_t)src_height,
                          (int32_t)dst_width, (int32_t)dst_height,
                          &sx, &sy, &dx, &dy, &w, &h)) {
        return BH_IMAGE_OK; /* nothing to draw */
    }

    for (uint32_t row = 0; row < h; ++row) {
        const uint8_t *srow = (const uint8_t *)src + (size_t)(sy + row) * src_stride + (size_t)sx * src_bpp;
        uint8_t *drow = (uint8_t *)dst + (size_t)(dy + row) * dst_stride + (size_t)dx * dst_bpp;
        if (src_format == dst_format) {
            /* fast path: memcpy if contiguous width matches; otherwise per-pixel not needed, copy bytes */
            /* Use manual copy to handle stride differences (rows already offset). */
            if (src_bpp == dst_bpp) {
                /* copy pixel by pixel not needed; row is contiguous in both */
                size_t n = (size_t)w * src_bpp;
                /* manual */
                for (size_t i = 0; i < n; ++i) drow[i] = srow[i];
            }
        } else {
            for (uint32_t x = 0; x < w; ++x) {
                bh_gfx_color_t c;
                bh_gfx_read_pixel(src_format, srow + (size_t)x * src_bpp, &c);
                bh_gfx_write_pixel(dst_format, drow + (size_t)x * dst_bpp, &c);
            }
        }
    }
    return BH_IMAGE_OK;
}

bh_image_status_t bh_gfx_blit_alpha(
    const void *src, size_t src_buffer_size, uint32_t src_width, uint32_t src_height,
    bh_image_pixel_format_t src_format, size_t src_stride,
    int32_t src_x, int32_t src_y,
    void *dst, size_t dst_buffer_size, uint32_t dst_width, uint32_t dst_height,
    bh_image_pixel_format_t dst_format, size_t dst_stride,
    int32_t dst_x, int32_t dst_y, uint32_t width, uint32_t height,
    uint8_t opacity, bh_gfx_alpha_mode_t src_alpha_mode) {

    if (src == NULL || dst == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    uint32_t src_bpp = bh_image_format_bytes_per_pixel(src_format);
    uint32_t dst_bpp = bh_image_format_bytes_per_pixel(dst_format);
    if (src_bpp == 0u || dst_bpp == 0u) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (src_width == 0u || src_height == 0u || dst_width == 0u || dst_height == 0u)
        return BH_IMAGE_ERR_DIMENSIONS;

    bh_image_status_t st = bh_image_validate_buffer(src_width, src_height, src_format, src_stride, src_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    st = bh_image_validate_buffer(dst_width, dst_height, dst_format, dst_stride, dst_buffer_size);
    if (st != BH_IMAGE_OK) return st;

    if (buffers_overlap(src, src_buffer_size, dst, dst_buffer_size))
        return BH_IMAGE_ERR_OVERLAP;

    int32_t sx = src_x, sy = src_y, dx = dst_x, dy = dst_y;
    uint32_t w = width, h = height;
    if (!bh_gfx_clip_blit((int32_t)src_width, (int32_t)src_height,
                          (int32_t)dst_width, (int32_t)dst_height,
                          &sx, &sy, &dx, &dy, &w, &h)) {
        return BH_IMAGE_OK;
    }

    for (uint32_t row = 0; row < h; ++row) {
        const uint8_t *srow = (const uint8_t *)src + (size_t)(sy + row) * src_stride + (size_t)sx * src_bpp;
        uint8_t *drow = (uint8_t *)dst + (size_t)(dy + row) * dst_stride + (size_t)dx * dst_bpp;
        for (uint32_t x = 0; x < w; ++x) {
            bh_gfx_color_t sc, dc;
            bh_gfx_read_pixel(src_format, srow + (size_t)x * src_bpp, &sc);
            bh_gfx_read_pixel(dst_format, drow + (size_t)x * dst_bpp, &dc);

            /* Transparent source fast path. */
            if (sc.a == 0u) continue;
            /* Opaque source fast path (with const opacity). */
            if (opacity == 255u && sc.a == 255u && src_alpha_mode == BH_GFX_ALPHA_STRAIGHT) {
                bh_gfx_write_pixel(dst_format, drow + (size_t)x * dst_bpp, &sc);
                continue;
            }
            bh_gfx_color_t out = bh_gfx_blend_src_over(sc, dc, opacity,
                (opacity == 255u) ? BH_GFX_BLEND_SRC_OVER : BH_GFX_BLEND_CONST_OPACITY,
                src_alpha_mode, BH_GFX_ALPHA_STRAIGHT);
            bh_gfx_write_pixel(dst_format, drow + (size_t)x * dst_bpp, &out);
        }
    }
    return BH_IMAGE_OK;
}

bh_image_status_t bh_gfx_fill_rect(
    void *dst, size_t dst_buffer_size, uint32_t dst_width, uint32_t dst_height,
    bh_image_pixel_format_t dst_format, size_t dst_stride,
    int32_t x, int32_t y, uint32_t width, uint32_t height,
    uint32_t color_argb) {

    if (dst == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    uint32_t dst_bpp = bh_image_format_bytes_per_pixel(dst_format);
    if (dst_bpp == 0u) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (dst_width == 0u || dst_height == 0u) return BH_IMAGE_ERR_DIMENSIONS;

    bh_image_status_t st = bh_image_validate_buffer(dst_width, dst_height, dst_format, dst_stride, dst_buffer_size);
    if (st != BH_IMAGE_OK) return st;

    bh_gfx_color_t col = bh_gfx_color_from_argb8888(color_argb);

    /* clip */
    int32_t cx = x, cy = y;
    uint32_t cw = width, ch = height;
    if (cx < 0) { if (cw <= (uint32_t)(-cx)) return BH_IMAGE_OK; cw -= (uint32_t)(-cx); cx = 0; }
    if (cy < 0) { if (ch <= (uint32_t)(-cy)) return BH_IMAGE_OK; ch -= (uint32_t)(-cy); cy = 0; }
    if (cx >= (int32_t)dst_width || cy >= (int32_t)dst_height) return BH_IMAGE_OK;
    if ((uint32_t)cx + cw > dst_width) {
        uint32_t nw = dst_width - (uint32_t)cx; if (nw < cw) cw = nw;
    }
    if ((uint32_t)cy + ch > dst_height) {
        uint32_t nh = dst_height - (uint32_t)cy; if (nh < ch) ch = nh;
    }
    if (cw == 0u || ch == 0u) return BH_IMAGE_OK;

    for (uint32_t row = 0; row < ch; ++row) {
        uint8_t *drow = (uint8_t *)dst + (size_t)(cy + row) * dst_stride + (size_t)cx * dst_bpp;
        for (uint32_t xx = 0; xx < cw; ++xx) {
            bh_gfx_write_pixel(dst_format, drow + (size_t)xx * dst_bpp, &col);
        }
    }
    return BH_IMAGE_OK;
}

bh_image_status_t bh_gfx_blit_scaled(
    const void *src, size_t src_buffer_size, uint32_t src_width, uint32_t src_height,
    bh_image_pixel_format_t src_format, size_t src_stride,
    void *dst, size_t dst_buffer_size, uint32_t dst_width, uint32_t dst_height,
    bh_image_pixel_format_t dst_format, size_t dst_stride,
    uint32_t dst_x, uint32_t dst_y, uint32_t dst_w, uint32_t dst_h) {

    if (src == NULL || dst == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    uint32_t src_bpp = bh_image_format_bytes_per_pixel(src_format);
    uint32_t dst_bpp = bh_image_format_bytes_per_pixel(dst_format);
    if (src_bpp == 0u || dst_bpp == 0u) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if (src_width == 0u || src_height == 0u || dst_width == 0u || dst_height == 0u) return BH_IMAGE_ERR_DIMENSIONS;
    if (dst_w == 0u || dst_h == 0u) return BH_IMAGE_ERR_DIMENSIONS;

    bh_image_status_t st = bh_image_validate_buffer(src_width, src_height, src_format, src_stride, src_buffer_size);
    if (st != BH_IMAGE_OK) return st;
    st = bh_image_validate_buffer(dst_width, dst_height, dst_format, dst_stride, dst_buffer_size);
    if (st != BH_IMAGE_OK) return st;

    for (uint32_t dy = 0; dy < dst_h; ++dy) {
        uint32_t src_y = (uint32_t)(((uint64_t)dy * src_height) / dst_h);
        if (src_y >= src_height) src_y = src_height - 1u;
        for (uint32_t dx = 0; dx < dst_w; ++dx) {
            uint32_t src_x = (uint32_t)(((uint64_t)dx * src_width) / dst_w);
            if (src_x >= src_width) src_x = src_width - 1u;
            /* bounds check dst */
            if (dst_x + dx >= dst_width || dst_y + dy >= dst_height) continue;
            const uint8_t *sp = (const uint8_t *)src + (size_t)src_y * src_stride + (size_t)src_x * src_bpp;
            uint8_t *dp = (uint8_t *)dst + (size_t)(dst_y + dy) * dst_stride + (size_t)(dst_x + dx) * dst_bpp;
            bh_gfx_color_t c;
            bh_gfx_read_pixel(src_format, sp, &c);
            bh_gfx_write_pixel(dst_format, dp, &c);
        }
    }
    return BH_IMAGE_OK;
}

/* Backend. */
static bh_gfx_backend_t *g_backend = NULL;
void bh_gfx_set_backend(bh_gfx_backend_t *backend) { g_backend = backend; }
bh_gfx_backend_t *bh_gfx_get_backend(void) { return g_backend; }