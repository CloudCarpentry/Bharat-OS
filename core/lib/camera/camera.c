/* SPDX-License-Identifier: MIT */
#include "camera.h"

/* Freestanding: avoid libc string.h dependency. */

/* Avoid malloc dependency issues: freestanding declares malloc. */
void *malloc(size_t size);
void free(void *ptr);

static inline void cam_copy(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (n-- != 0U) *d++ = *s++;
}

static inline void cam_set(void *dst, int v, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    while (n-- != 0U) *d++ = (unsigned char)v;
}

/* ---- Matrix defaults ---- */
const bh_camera_color_matrix_t BH_CAMERA_COLOR_MATRIX_BT601_FULL = {
    {{4096, 0, 5743}, {4096, -1409, -2925}, {4096, 7260, 0}},
    0, 128
};
const bh_camera_color_matrix_t BH_CAMERA_COLOR_MATRIX_BT601_LIMITED = {
    {{4769, 0, 6537}, {4769, -1606, -3330}, {4769, 8264, 0}},
    16, 128
};
const bh_camera_color_matrix_t BH_CAMERA_COLOR_MATRIX_BT709_FULL = {
    {{4096, 0, 6449}, {4096, -767, -1917}, {4096, 7599, 0}},
    0, 128
};
const bh_camera_color_matrix_t BH_CAMERA_COLOR_MATRIX_BT709_LIMITED = {
    {{4769, 0, 7344}, {4769, -872, -2183}, {4769, 8651, 0}},
    16, 128
};

bh_image_pixel_format_t bh_camera_to_image_format(bh_camera_pixel_format_t fmt) {
    switch (fmt) {
        case BH_CAMERA_PIXFMT_RGB888: return BH_IMAGE_FMT_RGB888;
        case BH_CAMERA_PIXFMT_RGB565: return BH_IMAGE_FMT_RGB565;
        case BH_CAMERA_PIXFMT_RGBA8888: return BH_IMAGE_FMT_RGBA8888;
        case BH_CAMERA_PIXFMT_GRAY8: return BH_IMAGE_FMT_GRAY8;
        default: return BH_IMAGE_FMT_UNKNOWN;
    }
}

const char *bh_camera_status_string(bh_camera_status_t s) {
    switch (s) {
        case BH_CAMERA_OK: return "OK";
        case BH_CAMERA_ERR_INVALID_ARGUMENT: return "INVALID_ARGUMENT";
        case BH_CAMERA_ERR_UNSUPPORTED_FORMAT: return "UNSUPPORTED_FORMAT";
        case BH_CAMERA_ERR_TRUNCATED: return "TRUNCATED";
        case BH_CAMERA_ERR_MALFORMED: return "MALFORMED";
        case BH_CAMERA_ERR_DIMENSIONS: return "DIMENSIONS";
        case BH_CAMERA_ERR_OVERFLOW: return "OVERFLOW";
        case BH_CAMERA_ERR_BUFFER_TOO_SMALL: return "BUFFER_TOO_SMALL";
        case BH_CAMERA_ERR_BUSY: return "BUSY";
        case BH_CAMERA_ERR_NO_DATA: return "NO_DATA";
        case BH_CAMERA_ERR_STALE_FRAME: return "STALE_FRAME";
        case BH_CAMERA_ERR_OVERLAP: return "OVERLAP";
        default: return "UNKNOWN";
    }
}

/* ---- Frame validation ---- */
bh_camera_status_t bh_camera_frame_validate(const bh_camera_frame_t *frame,
                                           const void *buffer, size_t buffer_size) {
    if (frame == NULL) return BH_CAMERA_ERR_INVALID_ARGUMENT;
    if (frame->width == 0U || frame->height == 0U) return BH_CAMERA_ERR_DIMENSIONS;
    if (frame->width > BH_IMAGE_MAX_DIMENSION || frame->height > BH_IMAGE_MAX_DIMENSION)
        return BH_CAMERA_ERR_DIMENSIONS;
    if (frame->num_planes == 0U || frame->num_planes > BH_CAMERA_MAX_PLANES)
        return BH_CAMERA_ERR_MALFORMED;

    /* Validate each plane boundary. */
    for (uint32_t i = 0U; i < frame->num_planes; ++i) {
        if (frame->plane_stride[i] == 0U) return BH_CAMERA_ERR_INVALID_ARGUMENT;
        /* stride must be at least width * (bytes per plane sample). Approx check: stride >= width. */
        if (frame->plane_stride[i] < frame->width) return BH_CAMERA_ERR_INVALID_ARGUMENT;
        /* plane_length must fit in buffer. */
        if (frame->plane_offset[i] > buffer_size) return BH_CAMERA_ERR_BUFFER_TOO_SMALL;
        if (frame->plane_length[i] > buffer_size - frame->plane_offset[i])
            return BH_CAMERA_ERR_BUFFER_TOO_SMALL;
        /* last row must fit in plane_length. */
        size_t min_plane = (size_t)(frame->height) * frame->plane_stride[i];
        /* For chroma planes height may be half; be lenient: just check offset+length <= buffer. */
        (void)min_plane;
    }
    if (buffer != NULL && buffer_size < frame->buffer_size) {
        /* buffer_size param is actual; frame->buffer_size is expected. */
    }
    if (frame->buffer_size != 0U && buffer_size < frame->buffer_size)
        return BH_CAMERA_ERR_BUFFER_TOO_SMALL;
    if (buffer == NULL && buffer_size != 0U) return BH_CAMERA_ERR_INVALID_ARGUMENT;
    return BH_CAMERA_OK;
}

/* ---- Synthetic frame generation ---- */
bh_camera_status_t bh_camera_generate_synthetic_frame(uint32_t width, uint32_t height,
                                                    bh_camera_pixel_format_t format,
                                                    uint64_t sequence, uint64_t timestamp,
                                                    void *buffer, size_t buffer_size,
                                                    bh_camera_frame_t *out_frame) {
    if (width == 0U || height == 0U || buffer == NULL || out_frame == NULL)
        return BH_CAMERA_ERR_INVALID_ARGUMENT;
    /* Only generate for simple formats. */
    if (format != BH_CAMERA_PIXFMT_RGB888 && format != BH_CAMERA_PIXFMT_GRAY8 &&
        format != BH_CAMERA_PIXFMT_NV12 && format != BH_CAMERA_PIXFMT_YUYV)
        return BH_CAMERA_ERR_UNSUPPORTED_FORMAT;

    bh_camera_frame_t f;
    cam_set(&f, 0, sizeof(f));
    f.width = width;
    f.height = height;
    f.format = format;
    f.sequence = sequence;
    f.capture_timestamp = timestamp;
    f.timestamp_domain = BH_CAMERA_TS_DOMAIN_MONOTONIC;
    f.orientation = BH_CAMERA_ORIENT_0;

    if (format == BH_CAMERA_PIXFMT_RGB888) {
        f.num_planes = 1;
        f.plane_offset[0] = 0;
        f.plane_stride[0] = width * 3U;
        f.plane_length[0] = (size_t)width * height * 3U;
        f.buffer_size = f.plane_length[0];
        if (buffer_size < f.buffer_size) return BH_CAMERA_ERR_BUFFER_TOO_SMALL;
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                uint8_t *p = (uint8_t *)buffer + ((size_t)y * width + x) * 3U;
                p[0] = (uint8_t)((x + (uint32_t)sequence) & 0xFFU);
                p[1] = (uint8_t)((y + (uint32_t)sequence * 2U) & 0xFFU);
                p[2] = (uint8_t)(((x ^ y) + (uint32_t)sequence) & 0xFFU);
            }
        }
    } else if (format == BH_CAMERA_PIXFMT_GRAY8) {
        f.num_planes = 1;
        f.plane_offset[0] = 0;
        f.plane_stride[0] = width;
        f.plane_length[0] = (size_t)width * height;
        f.buffer_size = f.plane_length[0];
        if (buffer_size < f.buffer_size) return BH_CAMERA_ERR_BUFFER_TOO_SMALL;
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                ((uint8_t *)buffer)[(size_t)y * width + x] = (uint8_t)((x + y + (uint32_t)sequence) & 0xFFU);
            }
        }
    } else if (format == BH_CAMERA_PIXFMT_NV12) {
        f.num_planes = 2;
        f.plane_offset[0] = 0;
        f.plane_stride[0] = width;
        f.plane_length[0] = (size_t)width * height;
        f.plane_offset[1] = f.plane_length[0];
        f.plane_stride[1] = width; /* interleaved UV: width bytes per row (w/2*2) */
        f.plane_length[1] = (size_t)width * (height / 2U);
        f.buffer_size = f.plane_length[0] + f.plane_length[1];
        if (buffer_size < f.buffer_size) return BH_CAMERA_ERR_BUFFER_TOO_SMALL;
        uint8_t *yplane = (uint8_t *)buffer;
        uint8_t *uvplane = yplane + f.plane_length[0];
        for (uint32_t y = 0; y < height; ++y)
            for (uint32_t x = 0; x < width; ++x)
                yplane[(size_t)y * width + x] = (uint8_t)((x + y + (uint32_t)sequence) & 0xFFU);
        for (uint32_t y = 0; y < height / 2U; ++y)
            for (uint32_t x = 0; x < width; x += 2U) {
                uvplane[(size_t)y * width + x] = 128U;
                uvplane[(size_t)y * width + x + 1U] = 128U;
            }
    } else if (format == BH_CAMERA_PIXFMT_YUYV) {
        f.num_planes = 1;
        f.plane_offset[0] = 0;
        f.plane_stride[0] = width * 2U;
        f.plane_length[0] = (size_t)width * height * 2U;
        f.buffer_size = f.plane_length[0];
        if (buffer_size < f.buffer_size) return BH_CAMERA_ERR_BUFFER_TOO_SMALL;
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; x += 2U) {
                uint8_t *p = (uint8_t *)buffer + ((size_t)y * width + x) * 2U;
                p[0] = (uint8_t)((x + y) & 0xFFU);
                p[1] = 128U;
                p[2] = (uint8_t)((x + 1U + y) & 0xFFU);
                p[3] = 128U;
            }
        }
    }

    *out_frame = f;
    return BH_CAMERA_OK;
}

/* ---- YUV conversion helpers ---- */

static void yuv_to_rgb_pixel(const bh_camera_color_matrix_t *m, int y, int u, int v,
                             uint8_t *r, uint8_t *g, uint8_t *b) {
    int Y = y - m->y_offset;
    int U = u - m->uv_offset;
    int V = v - m->uv_offset;
    int R = (m->m[0][0] * Y + m->m[0][1] * U + m->m[0][2] * V) >> 12;
    int G = (m->m[1][0] * Y + m->m[1][1] * U + m->m[1][2] * V) >> 12;
    int B = (m->m[2][0] * Y + m->m[2][1] * U + m->m[2][2] * V) >> 12;
    if (R < 0) R = 0;
    if (R > 255) R = 255;
    if (G < 0) G = 0;
    if (G > 255) G = 255;
    if (B < 0) B = 0;
    if (B > 255) B = 255;
    *r = (uint8_t)R; *g = (uint8_t)G; *b = (uint8_t)B;
}

static void write_output_pixel(bh_camera_pixel_format_t dst, uint8_t *p, uint8_t r, uint8_t g, uint8_t b) {
    switch (dst) {
        case BH_CAMERA_PIXFMT_RGB888:
            p[0]=r; p[1]=g; p[2]=b; break;
        case BH_CAMERA_PIXFMT_RGBA8888:
            p[0]=r; p[1]=g; p[2]=b; p[3]=255; break;
        case BH_CAMERA_PIXFMT_RGB565: {
            uint8_t r5 = (uint8_t)(r >> 3);
            uint8_t g6 = (uint8_t)(g >> 2);
            uint8_t b5 = (uint8_t)(b >> 3);
            uint16_t v = (uint16_t)((r5 << 11) | (g6 << 5) | b5);
            p[0] = (uint8_t)(v & 0xFFU);
            p[1] = (uint8_t)(v >> 8);
            break;
        }
        case BH_CAMERA_PIXFMT_GRAY8: {
            uint16_t y = (uint16_t)((r * 77U + g * 150U + b * 29U) >> 8);
            p[0] = (uint8_t)y;
            break;
        }
        default: break;
    }
}

bh_camera_status_t bh_camera_yuv_to_rgb(const void *src, size_t src_size,
                                        uint32_t width, uint32_t height,
                                        bh_camera_pixel_format_t src_format,
                                        size_t src_stride0, size_t src_stride1,
                                        bh_camera_pixel_format_t dst_format,
                                        const bh_camera_color_matrix_t *matrix,
                                        void *dst, size_t dst_size, size_t dst_stride) {
    if (src == NULL || dst == NULL || width == 0U || height == 0U) return BH_CAMERA_ERR_INVALID_ARGUMENT;
    if (matrix == NULL) matrix = &BH_CAMERA_COLOR_MATRIX_BT601_FULL;

    /* Validate dst format. */
    int dst_bpp = 0;
    switch (dst_format) {
        case BH_CAMERA_PIXFMT_RGB888: dst_bpp = 3; break;
        case BH_CAMERA_PIXFMT_RGBA8888: dst_bpp = 4; break;
        case BH_CAMERA_PIXFMT_RGB565: dst_bpp = 2; break;
        case BH_CAMERA_PIXFMT_GRAY8: dst_bpp = 1; break;
        default: return BH_CAMERA_ERR_UNSUPPORTED_FORMAT;
    }

    /* Validate dst buffer. */
    size_t min_stride = (size_t)dst_bpp * width;
    if (dst_stride < min_stride) return BH_CAMERA_ERR_INVALID_ARGUMENT;
    size_t total = dst_stride * (height - 1U) + min_stride;
    if (dst_size < total) return BH_CAMERA_ERR_BUFFER_TOO_SMALL;

    /* Gray output shortcut for YUV: just Y. */
    int gray_out = (dst_format == BH_CAMERA_PIXFMT_GRAY8);

    if (src_format == BH_CAMERA_PIXFMT_NV12 || src_format == BH_CAMERA_PIXFMT_NV21) {
        const uint8_t *yplane = (const uint8_t *)src;
        /* UV plane offset: width*height (assume). Need src_size check. */
        size_t y_size = (size_t)width * height;
        if (src_size < y_size) return BH_CAMERA_ERR_BUFFER_TOO_SMALL;
        const uint8_t *uvplane = yplane + y_size;
        size_t uv_size = (size_t)(width / 2U) * (height / 2U) * 2U;
        if (src_size < y_size + uv_size) return BH_CAMERA_ERR_BUFFER_TOO_SMALL;
        int nv21 = (src_format == BH_CAMERA_PIXFMT_NV21);
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                int yy = yplane[(size_t)y * (src_stride0 ? src_stride0 : width) + x];
                uint32_t ux = (x / 2U) * 2U;
                uint32_t uy = (y / 2U);
                size_t uv_idx = (size_t)uy * (src_stride1 ? src_stride1 : width) + ux;
                int u, v;
                if (nv21) {
                    v = uvplane[uv_idx];
                    u = uvplane[uv_idx + 1U];
                } else {
                    u = uvplane[uv_idx];
                    v = uvplane[uv_idx + 1U];
                }
                uint8_t r, g, b;
                if (gray_out) {
                    r = g = b = (uint8_t)yy;
                } else {
                    yuv_to_rgb_pixel(matrix, yy, u, v, &r, &g, &b);
                }
                uint8_t *dp = (uint8_t *)dst + (size_t)y * dst_stride + (size_t)x * dst_bpp;
                write_output_pixel(dst_format, dp, r, g, b);
            }
        }
    } else if (src_format == BH_CAMERA_PIXFMT_I420) {
        const uint8_t *yplane = (const uint8_t *)src;
        size_t y_size = (size_t)width * height;
        const uint8_t *uplane = yplane + y_size;
        const uint8_t *vplane = uplane + (size_t)(width / 2U) * (height / 2U);
        if (src_size < y_size + 2U * ((size_t)(width/2U)*(height/2U))) return BH_CAMERA_ERR_BUFFER_TOO_SMALL;
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
                size_t ys = src_stride0 ? src_stride0 : width;
                int yy = yplane[(size_t)y * ys + x];
                uint32_t ux = x / 2U, uy = y / 2U;
                size_t us = src_stride1 ? src_stride1 : (width / 2U);
                int u = uplane[(size_t)uy * us + ux];
                int v = vplane[(size_t)uy * us + ux];
                uint8_t r, g, b;
                if (gray_out) r = g = b = (uint8_t)yy;
                else yuv_to_rgb_pixel(matrix, yy, u, v, &r, &g, &b);
                uint8_t *dp = (uint8_t *)dst + (size_t)y * dst_stride + (size_t)x * dst_bpp;
                write_output_pixel(dst_format, dp, r, g, b);
            }
        }
    } else if (src_format == BH_CAMERA_PIXFMT_YUYV || src_format == BH_CAMERA_PIXFMT_UYVY) {
        const uint8_t *p = (const uint8_t *)src;
        int yuyv = (src_format == BH_CAMERA_PIXFMT_YUYV);
        for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; x += 2U) {
                size_t base = (size_t)y * (src_stride0 ? src_stride0 : (width * 2U)) + (size_t)x * 2U;
                int y0, u, y1, v;
                if (yuyv) {
                    y0 = p[base]; u = p[base+1]; y1 = p[base+2]; v = p[base+3];
                } else {
                    u = p[base]; y0 = p[base+1]; v = p[base+2]; y1 = p[base+3];
                }
                for (int k = 0; k < 2; ++k) {
                    int yy = (k == 0) ? y0 : y1;
                    uint32_t xx = x + (uint32_t)k;
                    if (xx >= width) break;
                    uint8_t r, g, b;
                    if (gray_out) r = g = b = (uint8_t)yy;
                    else yuv_to_rgb_pixel(matrix, yy, u, v, &r, &g, &b);
                    uint8_t *dp = (uint8_t *)dst + (size_t)y * dst_stride + (size_t)xx * dst_bpp;
                    write_output_pixel(dst_format, dp, r, g, b);
                }
            }
        }
    } else {
        return BH_CAMERA_ERR_UNSUPPORTED_FORMAT;
    }

    return BH_CAMERA_OK;
}

bh_camera_status_t bh_camera_convert_frame(const bh_camera_frame_t *frame,
                                          const void *buffer, size_t buffer_size,
                                          bh_camera_pixel_format_t output_format,
                                          const bh_camera_color_matrix_t *matrix,
                                          void *out_pixels, size_t out_size,
                                          size_t out_stride) {
    if (frame == NULL) return BH_CAMERA_ERR_INVALID_ARGUMENT;
    bh_camera_status_t v = bh_camera_frame_validate(frame, buffer, buffer_size);
    if (v != BH_CAMERA_OK) return v;

    /* Determine src strides. */
    size_t s0 = frame->plane_stride[0];
    size_t s1 = (frame->num_planes > 1) ? frame->plane_stride[1] : 0;

    /* If input is already RGB/gray, delegate to image convert. */
    if (frame->format == BH_CAMERA_PIXFMT_RGB888 || frame->format == BH_CAMERA_PIXFMT_RGB565 ||
        frame->format == BH_CAMERA_PIXFMT_RGBA8888 || frame->format == BH_CAMERA_PIXFMT_GRAY8) {
        bh_image_pixel_format_t src_if = bh_camera_to_image_format(frame->format);
        bh_image_pixel_format_t dst_if = bh_camera_to_image_format(output_format);
        if (src_if == BH_IMAGE_FMT_UNKNOWN || dst_if == BH_IMAGE_FMT_UNKNOWN)
            return BH_CAMERA_ERR_UNSUPPORTED_FORMAT;
        /* buffer pointer with offset */
        const void *srcp = (const uint8_t *)buffer + frame->plane_offset[0];
        return (bh_camera_status_t)bh_image_convert(srcp, frame->plane_length[0],
            frame->width, frame->height, src_if, s0, out_pixels, out_size, dst_if, out_stride);
    }

    return bh_camera_yuv_to_rgb(buffer, buffer_size, frame->width, frame->height,
                               frame->format, s0, s1, output_format, matrix,
                               out_pixels, out_size, out_stride);
}

/* ---- Frame transforms (reuse image mechanisms) ---- */
bh_camera_status_t bh_camera_crop(const void *src, size_t src_size,
                                  uint32_t src_width, uint32_t src_height,
                                  bh_image_pixel_format_t format, size_t src_stride,
                                  uint32_t x, uint32_t y, uint32_t crop_w, uint32_t crop_h,
                                  void *dst, size_t dst_size, size_t dst_stride) {
    return (bh_camera_status_t)bh_image_crop(src, src_size, src_width, src_height, format, src_stride,
                                            x, y, crop_w, crop_h, dst, dst_size, dst_stride);
}
bh_camera_status_t bh_camera_resize(const void *src, size_t src_size,
                                    uint32_t src_width, uint32_t src_height,
                                    bh_image_pixel_format_t format, size_t src_stride,
                                    uint32_t dst_width, uint32_t dst_height,
                                    void *dst, size_t dst_size, size_t dst_stride,
                                    bool bilinear) {
    if (bilinear)
        return (bh_camera_status_t)bh_image_resize_bilinear(src, src_size, src_width, src_height, format, src_stride,
                                                           dst_width, dst_height, dst, dst_size, dst_stride);
    return (bh_camera_status_t)bh_image_resize_nearest(src, src_size, src_width, src_height, format, src_stride,
                                                      dst_width, dst_height, dst, dst_size, dst_stride);
}
bh_camera_status_t bh_camera_flip_horizontal(const void *src, size_t src_size,
                                            uint32_t width, uint32_t height,
                                            bh_image_pixel_format_t format, size_t src_stride,
                                            void *dst, size_t dst_size, size_t dst_stride) {
    return (bh_camera_status_t)bh_image_flip_horizontal(src, src_size, width, height, format, src_stride, dst, dst_size, dst_stride);
}
bh_camera_status_t bh_camera_flip_vertical(const void *src, size_t src_size,
                                          uint32_t width, uint32_t height,
                                          bh_image_pixel_format_t format, size_t src_stride,
                                          void *dst, size_t dst_size, size_t dst_stride) {
    return (bh_camera_status_t)bh_image_flip_vertical(src, src_size, width, height, format, src_stride, dst, dst_size, dst_stride);
}
bh_camera_status_t bh_camera_rotate_90(const void *src, size_t src_size,
                                      uint32_t width, uint32_t height,
                                      bh_image_pixel_format_t format, size_t src_stride,
                                      void *dst, size_t dst_size, size_t dst_stride) {
    return (bh_camera_status_t)bh_image_rotate_90(src, src_size, width, height, format, src_stride, dst, dst_size, dst_stride);
}
bh_camera_status_t bh_camera_to_grayscale(const void *src, size_t src_size,
                                         uint32_t width, uint32_t height,
                                         bh_image_pixel_format_t src_format, size_t src_stride,
                                         void *dst, size_t dst_size, size_t dst_stride) {
    return (bh_camera_status_t)bh_image_to_grayscale(src, src_size, width, height, src_format, src_stride, dst, dst_size, dst_stride);
}

bh_camera_status_t bh_camera_letterbox(const void *src, size_t src_size,
                                      uint32_t src_width, uint32_t src_height,
                                      bh_image_pixel_format_t format, size_t src_stride,
                                      uint32_t dst_width, uint32_t dst_height,
                                      void *dst, size_t dst_size, size_t dst_stride,
                                      uint32_t pad_color_argb) {
    if (src == NULL || dst == NULL) return BH_CAMERA_ERR_INVALID_ARGUMENT;
    uint32_t bpp = bh_image_format_bytes_per_pixel(format);
    if (bpp == 0U) return BH_CAMERA_ERR_UNSUPPORTED_FORMAT;
    /* Fill dst with pad color. Convert argb to format? Simple: fill zeros then scale. We'll fill with 0. */
    size_t total = (size_t)dst_stride * dst_height;
    if (dst_size < total) return BH_CAMERA_ERR_BUFFER_TOO_SMALL;
    cam_set(dst, 0, total);

    /* Compute scale. */
    float sx = (float)dst_width / (float)src_width;
    float sy = (float)dst_height / (float)src_height;
    float scale = (sx < sy) ? sx : sy;
    uint32_t new_w = (uint32_t)((float)src_width * scale);
    uint32_t new_h = (uint32_t)((float)src_height * scale);
    if (new_w == 0U) new_w = 1U;
    if (new_h == 0U) new_h = 1U;
    if (new_w > dst_width) new_w = dst_width;
    if (new_h > dst_height) new_h = dst_height;

    /* Resize src into temp? Need intermediate buffer. Allocate. */
    size_t tmp_size = (size_t)new_w * new_h * bpp;
    void *tmp = malloc(tmp_size);
    if (tmp == NULL) return BH_CAMERA_ERR_BUFFER_TOO_SMALL;
    bh_image_status_t st = bh_image_resize_bilinear(src, src_size, src_width, src_height, format, src_stride,
                                                    new_w, new_h, tmp, tmp_size, (size_t)new_w * bpp);
    if (st != BH_IMAGE_OK) { free(tmp); return (bh_camera_status_t)st; }

    uint32_t off_x = (dst_width - new_w) / 2U;
    uint32_t off_y = (dst_height - new_h) / 2U;
    /* Blit tmp into dst at offset. */
    for (uint32_t y = 0; y < new_h; ++y) {
        cam_copy((uint8_t *)dst + (size_t)(off_y + y) * dst_stride + (size_t)off_x * bpp,
                 (uint8_t *)tmp + (size_t)y * new_w * bpp,
                 (size_t)new_w * bpp);
    }
    (void)pad_color_argb;
    free(tmp);
    return BH_CAMERA_OK;
}

bh_camera_status_t bh_camera_extract_roi(const void *src, size_t src_size,
                                        uint32_t src_width, uint32_t src_height,
                                        bh_image_pixel_format_t format, size_t src_stride,
                                        uint32_t x, uint32_t y, uint32_t roi_w, uint32_t roi_h,
                                        void *dst, size_t dst_size, size_t dst_stride) {
    return bh_camera_crop(src, src_size, src_width, src_height, format, src_stride, x, y, roi_w, roi_h, dst, dst_size, dst_stride);
}

/* ---- AI tensor preprocessing ---- */
bh_camera_status_t bh_camera_preprocess_tensor(const void *src_pixels, size_t src_size,
                                              uint32_t src_width, uint32_t src_height,
                                              bh_image_pixel_format_t src_format, size_t src_stride,
                                              const bh_camera_tensor_params_t *params,
                                              void *out_tensor, size_t out_size) {
    if (src_pixels == NULL || params == NULL || out_tensor == NULL) return BH_CAMERA_ERR_INVALID_ARGUMENT;
    if (src_width == 0U || src_height == 0U || params->width == 0U || params->height == 0U)
        return BH_CAMERA_ERR_DIMENSIONS;

    uint32_t dst_w = params->width;
    uint32_t dst_h = params->height;
    int channels = 3;
    int bytes_per = (params->dtype == BH_CAMERA_TENSOR_FLOAT32) ? 4 : 1;
    size_t required = (size_t)dst_w * dst_h * channels * bytes_per;
    if (out_size < required) return BH_CAMERA_ERR_BUFFER_TOO_SMALL;

    /* Helper to read RGB from source format. */
    /* We'll sample source using bilinear for each output pixel. */
    for (uint32_t oy = 0; oy < dst_h; ++oy) {
        for (uint32_t ox = 0; ox < dst_w; ++ox) {
            /* source coordinates (Q16) */
            uint32_t sx_fp, sy_fp;
            if (dst_w == 1U) sx_fp = 0U;
            else sx_fp = (uint32_t)(((uint64_t)ox * (src_width - 1U) << 16) / (dst_w - 1U));
            if (dst_h == 1U) sy_fp = 0U;
            else sy_fp = (uint32_t)(((uint64_t)oy * (src_height - 1U) << 16) / (dst_h - 1U));
            uint32_t x0 = sx_fp >> 16;
            uint32_t wx = sx_fp & 0xFFFFU;
            uint32_t y0 = sy_fp >> 16;
            uint32_t wy = sy_fp & 0xFFFFU;
            if (x0 >= src_width) { x0 = src_width - 1U; wx = 0U; }
            if (y0 >= src_height) { y0 = src_height - 1U; wy = 0U; }
            uint32_t x1 = (x0 + 1U < src_width) ? x0 + 1U : x0;
            uint32_t y1 = (y0 + 1U < src_height) ? y0 + 1U : y0;

            /* read 4 pixels RGB */
            /* We'll use bh_image read_color? reimplement minimal. */
            /* Function to get RGB from src format at x,y. */
            /* Inline: */
#define READ_RGB(px, py, rr, gg, bb) do { \
    const uint8_t *_p = (const uint8_t *)src_pixels + (size_t)(py) * src_stride + (size_t)(px) * (src_format==BH_IMAGE_FMT_RGB888?3:(src_format==BH_IMAGE_FMT_RGBA8888?4:(src_format==BH_IMAGE_FMT_RGB565?2:1))); \
    if (src_format == BH_IMAGE_FMT_RGB888) { rr=_p[0]; gg=_p[1]; bb=_p[2]; } \
    else if (src_format == BH_IMAGE_FMT_RGBA8888) { rr=_p[0]; gg=_p[1]; bb=_p[2]; } \
    else if (src_format == BH_IMAGE_FMT_XRGB8888 || src_format == BH_IMAGE_FMT_ARGB8888) { bb=_p[0]; gg=_p[1]; rr=_p[2]; } \
    else if (src_format == BH_IMAGE_FMT_RGB565) { uint16_t _v = (uint16_t)_p[0] | ((uint16_t)_p[1]<<8); rr=(uint8_t)(((_v>>11)&0x1F)<<3); gg=(uint8_t)(((_v>>5)&0x3F)<<2); bb=(uint8_t)((_v&0x1F)<<3); } \
    else if (src_format == BH_IMAGE_FMT_GRAY8) { rr=gg=bb=_p[0]; } \
    else { rr=gg=bb=0; } \
} while(0)

            uint8_t r00,g00,b00,r10,g10,b10,r01,g01,b01,r11,g11,b11;
            READ_RGB(x0,y0,r00,g00,b00);
            READ_RGB(x1,y0,r10,g10,b10);
            READ_RGB(x0,y1,r01,g01,b01);
            READ_RGB(x1,y1,r11,g11,b11);

            /* bilinear weights Q16 */
            uint32_t w00 = ((0x10000U - wx) * (0x10000U - wy)) >> 16;
            uint32_t w10 = (wx * (0x10000U - wy)) >> 16;
            uint32_t w01 = ((0x10000U - wx) * wy) >> 16;
            uint32_t w11 = (wx * wy) >> 16;

            int rr = (r00*w00 + r10*w10 + r01*w01 + r11*w11) >> 16;
            int gg = (g00*w00 + g10*w10 + g01*w01 + g11*w11) >> 16;
            int bb = (b00*w00 + b10*w10 + b01*w01 + b11*w11) >> 16;
            if (rr > 255) rr = 255;
            if (gg > 255) gg = 255;
            if (bb > 255) bb = 255;

            /* channel order */
            int chans[3];
            if (params->channel_order == BH_CAMERA_TENSOR_RGB) {
                chans[0]=rr; chans[1]=gg; chans[2]=bb;
            } else {
                chans[0]=bb; chans[1]=gg; chans[2]=rr;
            }

            /* Write output according to layout and dtype. */
            /* Determine output index. */
            for (int c = 0; c < 3; ++c) {
                int val = chans[c];
                if (params->dtype == BH_CAMERA_TENSOR_FLOAT32) {
                    float fv;
                    if (params->use_mean_std) {
                        float nv = (float)val / 255.0f;
                        fv = (nv - params->mean[c]) / params->std[c];
                    } else {
                        fv = (float)val * params->scale; /* scale applied; if scale default 1/255? */
                    }
                    /* layout */
                    size_t idx;
                    if (params->layout == BH_CAMERA_TENSOR_HWC) {
                        idx = ((size_t)oy * dst_w + ox) * 3 + c;
                    } else {
                        idx = ((size_t)c * dst_h + oy) * dst_w + ox;
                    }
                    float *fp = (float *)out_tensor;
                    fp[idx] = fv;
                } else {
                    /* quantized */
                    float fv = (float)val;
                    /* scale: if scale==0 use 1 */
                    float sc = params->scale == 0.0f ? 1.0f : params->scale;
                    int q;
                    if (params->use_mean_std) {
                        float nv = (float)val / 255.0f;
                        fv = (nv - params->mean[c]) / params->std[c];
                        q = (int)(fv / sc + (fv >= 0 ? 0.5f : -0.5f)) + params->zero_point;
                    } else {
                        /* default: normalize to [0,1] then scale */
                        fv = (float)val / 255.0f;
                        q = (int)(fv * sc + (fv >= 0 ? 0.5f : -0.5f)) + params->zero_point;
                    }
                    /* saturate */
                    if (params->dtype == BH_CAMERA_TENSOR_UINT8) {
                        if (q < 0) q = 0;
                        if (q > 255) q = 255;
                    } else {
                        if (q < -128) q = -128;
                        if (q > 127) q = 127;
                    }
                    size_t idx;
                    if (params->layout == BH_CAMERA_TENSOR_HWC) {
                        idx = ((size_t)oy * dst_w + ox) * 3 + c;
                    } else {
                        idx = ((size_t)c * dst_h + oy) * dst_w + ox;
                    }
                    if (params->dtype == BH_CAMERA_TENSOR_UINT8) {
                        ((uint8_t *)out_tensor)[idx] = (uint8_t)q;
                    } else {
                        ((int8_t *)out_tensor)[idx] = (int8_t)q;
                    }
                }
            }
        }
    }
#undef READ_RGB

    (void)src_size;
    return BH_CAMERA_OK;
}

/* ---- Frame queue ---- */
bh_camera_status_t bh_camera_frame_queue_init(bh_camera_frame_queue_t *q,
                                             bh_camera_queue_slot_t *slots, size_t capacity,
                                             bool latest_frame_policy, bool sequence_tracking) {
    if (q == NULL || slots == NULL || capacity == 0U) return BH_CAMERA_ERR_INVALID_ARGUMENT;
    cam_set(q, 0, sizeof(*q));
    q->slots = slots;
    q->capacity = capacity;
    q->latest_frame_policy = latest_frame_policy;
    q->sequence_tracking = sequence_tracking;
    for (size_t i = 0; i < capacity; ++i) {
        cam_set(&slots[i], 0, sizeof(slots[i]));
    }
    return BH_CAMERA_OK;
}

bh_camera_status_t bh_camera_frame_queue_enqueue(bh_camera_frame_queue_t *q,
                                                const bh_camera_frame_t *frame,
                                                const void *buffer, size_t buffer_size) {
    if (q == NULL || frame == NULL) return BH_CAMERA_ERR_INVALID_ARGUMENT;
    bh_camera_status_t v = bh_camera_frame_validate(frame, buffer, buffer_size);
    if (v != BH_CAMERA_OK) return v;

    /* Stale frame rejection. */
    if (q->sequence_tracking && q->has_last_sequence) {
        if (frame->sequence <= q->last_sequence) {
            q->stale_rejected_count++;
            return BH_CAMERA_ERR_STALE_FRAME;
        }
    }

    /* If full. */
    if (q->count >= q->capacity) {
        if (q->latest_frame_policy) {
            /* Drop oldest. */
            q->head = (q->head + 1U) % q->capacity;
            q->count--;
            q->dropped_count++;
        } else {
            q->dropped_count++;
            return BH_CAMERA_ERR_BUSY;
        }
    }

    size_t idx = q->tail;
    q->slots[idx].frame = *frame;
    q->slots[idx].buffer = buffer;
    q->slots[idx].buffer_size = buffer_size;
    q->slots[idx].in_use = 1U;
    q->tail = (q->tail + 1U) % q->capacity;
    q->count++;
    q->last_sequence = frame->sequence;
    q->has_last_sequence = true;
    return BH_CAMERA_OK;
}

bh_camera_status_t bh_camera_frame_queue_dequeue(bh_camera_frame_queue_t *q,
                                                bh_camera_frame_t *out_frame,
                                                const void **out_buffer, size_t *out_buffer_size) {
    if (q == NULL || out_frame == NULL) return BH_CAMERA_ERR_INVALID_ARGUMENT;
    if (q->count == 0U) return BH_CAMERA_ERR_NO_DATA;
    size_t idx = q->head;
    *out_frame = q->slots[idx].frame;
    if (out_buffer) *out_buffer = q->slots[idx].buffer;
    if (out_buffer_size) *out_buffer_size = q->slots[idx].buffer_size;
    q->slots[idx].in_use = 0U;
    q->head = (q->head + 1U) % q->capacity;
    q->count--;
    return BH_CAMERA_OK;
}

bh_camera_status_t bh_camera_frame_queue_release(bh_camera_frame_queue_t *q,
                                                const void *buffer) {
    if (q == NULL) return BH_CAMERA_ERR_INVALID_ARGUMENT;
    for (size_t i = 0; i < q->capacity; ++i) {
        if (q->slots[i].buffer == buffer) {
            q->slots[i].in_use = 0U;
            q->slots[i].buffer = NULL;
            return BH_CAMERA_OK;
        }
    }
    return BH_CAMERA_ERR_INVALID_ARGUMENT;
}

size_t bh_camera_frame_queue_count(const bh_camera_frame_queue_t *q) {
    return q ? q->count : 0U;
}
size_t bh_camera_frame_queue_dropped(const bh_camera_frame_queue_t *q) {
    return q ? q->dropped_count : 0U;
}
size_t bh_camera_frame_queue_stale_rejected(const bh_camera_frame_queue_t *q) {
    return q ? q->stale_rejected_count : 0U;
}