/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_LIB_GFX_COMPOSITE_H
#define BHARAT_LIB_GFX_COMPOSITE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "image.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Alpha representation: 8-bit, 0..255. All blending uses Q16 fixed point
   internally; the final channel is rounded to nearest (half up) and clamped. */
#define BH_GFX_ALPHA_OPAQUE 255u
#define BH_GFX_ALPHA_TRANSPARENT 0u

typedef enum {
    BH_GFX_ALPHA_STRAIGHT = 0,
    BH_GFX_ALPHA_PREMUL = 1
} bh_gfx_alpha_mode_t;

typedef enum {
    BH_GFX_BLEND_SRC_OVER = 0,
    BH_GFX_BLEND_CONST_OPACITY = 1
} bh_gfx_blend_mode_t;

typedef struct {
    uint8_t r, g, b, a;
} bh_gfx_color_t;

/* Fixed-point helpers (saturating, 16-bit). */
uint16_t bh_gfx_mul_u8_u8_sat(uint8_t a, uint8_t b);
uint8_t bh_gfx_div255_round(uint32_t v);

/* Blend a source color over a destination color. const_opacity is 0..255 and
   is applied to the source alpha when mode == BH_GFX_BLEND_CONST_OPACITY. */
bh_gfx_color_t bh_gfx_blend_src_over(bh_gfx_color_t src, bh_gfx_color_t dst,
                                     uint8_t const_opacity,
                                     bh_gfx_blend_mode_t mode,
                                     bh_gfx_alpha_mode_t src_alpha,
                                     bh_gfx_alpha_mode_t dst_alpha);

/* Fast-path predicates. */
bool bh_gfx_is_transparent(bh_gfx_color_t c);
bool bh_gfx_is_opaque(bh_gfx_color_t c);

/* Color conversion between image formats is provided by image.h; this helper
   converts a packed ARGB8888 word to bh_gfx_color_t. */
bh_gfx_color_t bh_gfx_color_from_argb8888(uint32_t v);
uint32_t bh_gfx_color_to_argb8888(bh_gfx_color_t c);

/* Read/write pixels in supported image formats. */
void bh_gfx_read_pixel(bh_image_pixel_format_t fmt, const uint8_t *p, bh_gfx_color_t *c);
void bh_gfx_write_pixel(bh_image_pixel_format_t fmt, uint8_t *p, const bh_gfx_color_t *c);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_LIB_GFX_COMPOSITE_H */