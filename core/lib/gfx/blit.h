/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_LIB_GFX_BLIT_H
#define BHARAT_LIB_GFX_BLIT_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "image.h"
#include "composite.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Rectangle clipping helper: clips src/dst rectangles for a blit of (w,h)
   from (src_x,src_y) to (dst_x,dst_y). Returns false if nothing to draw. */
bool bh_gfx_clip_blit(int32_t src_w, int32_t src_h,
                      int32_t dst_w, int32_t dst_h,
                      int32_t *src_x, int32_t *src_y,
                      int32_t *dst_x, int32_t *dst_y,
                      uint32_t *w, uint32_t *h);

/* Opaque copy blit (format conversion allowed). Overlap-safe: rejects
   overlapping src/dst buffers. */
bh_image_status_t bh_gfx_blit_opaque(
    const void *src, size_t src_buffer_size, uint32_t src_width, uint32_t src_height,
    bh_image_pixel_format_t src_format, size_t src_stride,
    int32_t src_x, int32_t src_y,
    void *dst, size_t dst_buffer_size, uint32_t dst_width, uint32_t dst_height,
    bh_image_pixel_format_t dst_format, size_t dst_stride,
    int32_t dst_x, int32_t dst_y, uint32_t width, uint32_t height);

/* Alpha-blended blit. opacity 0..255 applied to source. src_alpha_mode
   describes source pixel alpha. Destination assumed straight alpha. */
bh_image_status_t bh_gfx_blit_alpha(
    const void *src, size_t src_buffer_size, uint32_t src_width, uint32_t src_height,
    bh_image_pixel_format_t src_format, size_t src_stride,
    int32_t src_x, int32_t src_y,
    void *dst, size_t dst_buffer_size, uint32_t dst_width, uint32_t dst_height,
    bh_image_pixel_format_t dst_format, size_t dst_stride,
    int32_t dst_x, int32_t dst_y, uint32_t width, uint32_t height,
    uint8_t opacity, bh_gfx_alpha_mode_t src_alpha_mode);

/* Solid rectangle fill. color is ARGB8888. */
bh_image_status_t bh_gfx_fill_rect(
    void *dst, size_t dst_buffer_size, uint32_t dst_width, uint32_t dst_height,
    bh_image_pixel_format_t dst_format, size_t dst_stride,
    int32_t x, int32_t y, uint32_t width, uint32_t height,
    uint32_t color_argb);

/* Scaled blit (nearest neighbour) from src rect to dst rect. */
bh_image_status_t bh_gfx_blit_scaled(
    const void *src, size_t src_buffer_size, uint32_t src_width, uint32_t src_height,
    bh_image_pixel_format_t src_format, size_t src_stride,
    void *dst, size_t dst_buffer_size, uint32_t dst_width, uint32_t dst_height,
    bh_image_pixel_format_t dst_format, size_t dst_stride,
    uint32_t dst_x, uint32_t dst_y, uint32_t dst_w, uint32_t dst_h);

/* Backend interface. */
typedef struct bh_gfx_backend {
    void *ctx;
    void (*fill_rect)(struct bh_gfx_backend *self, void *dst, size_t dst_buffer_size,
                      uint32_t dst_width, uint32_t dst_height, bh_image_pixel_format_t dst_format,
                      size_t dst_stride, int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t color_argb);
    void (*blit_opaque)(struct bh_gfx_backend *self,
                        const void *src, size_t src_buffer_size, uint32_t src_width, uint32_t src_height,
                        bh_image_pixel_format_t src_format, size_t src_stride, int32_t src_x, int32_t src_y,
                        void *dst, size_t dst_buffer_size, uint32_t dst_width, uint32_t dst_height,
                        bh_image_pixel_format_t dst_format, size_t dst_stride, int32_t dst_x, int32_t dst_y,
                        uint32_t w, uint32_t h);
} bh_gfx_backend_t;

void bh_gfx_set_backend(bh_gfx_backend_t *backend);
bh_gfx_backend_t *bh_gfx_get_backend(void);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_LIB_GFX_BLIT_H */