/* SPDX-License-Identifier: MIT */
#include "composite.h"


uint16_t bh_gfx_mul_u8_u8_sat(uint8_t a, uint8_t b) {
    return (uint16_t)((uint32_t)a * (uint32_t)b);
}

uint8_t bh_gfx_div255_round(uint32_t v) {
    /* v / 255 rounded to nearest. */
    return (uint8_t)((v + 127u) / 255u);
}

bh_gfx_color_t bh_gfx_color_from_argb8888(uint32_t v) {
    bh_gfx_color_t c;
    c.a = (uint8_t)((v >> 24) & 0xFFu);
    c.r = (uint8_t)((v >> 16) & 0xFFu);
    c.g = (uint8_t)((v >> 8) & 0xFFu);
    c.b = (uint8_t)(v & 0xFFu);
    return c;
}

uint32_t bh_gfx_color_to_argb8888(bh_gfx_color_t c) {
    return ((uint32_t)c.a << 24) | ((uint32_t)c.r << 16) |
           ((uint32_t)c.g << 8) | (uint32_t)c.b;
}

bool bh_gfx_is_transparent(bh_gfx_color_t c) {
    return c.a == 0u;
}

bool bh_gfx_is_opaque(bh_gfx_color_t c) {
    return c.a == 255u;
}

/* Straight <-> premul conversions. */
static bh_gfx_color_t premul_to_straight(bh_gfx_color_t c) {
    if (c.a == 0u) { c.r = c.g = c.b = 0u; return c; }
    if (c.a == 255u) return c;
    c.r = (uint8_t)(((uint32_t)c.r * 255u + c.a / 2u) / c.a);
    c.g = (uint8_t)(((uint32_t)c.g * 255u + c.a / 2u) / c.a);
    c.b = (uint8_t)(((uint32_t)c.b * 255u + c.a / 2u) / c.a);
    return c;
}

bh_gfx_color_t bh_gfx_blend_src_over(bh_gfx_color_t src, bh_gfx_color_t dst,
                                     uint8_t const_opacity,
                                     bh_gfx_blend_mode_t mode,
                                     bh_gfx_alpha_mode_t src_alpha,
                                     bh_gfx_alpha_mode_t dst_alpha) {
    /* Apply constant opacity to source alpha. */
    uint8_t src_a = src.a;
    if (mode == BH_GFX_BLEND_CONST_OPACITY) {
        src_a = (uint8_t)(((uint32_t)src.a * const_opacity + 127u) / 255u);
    }

    /* Fast paths. */
    if (src_a == 0u) return dst;
    if (src_a == 255u && src_alpha == BH_GFX_ALPHA_STRAIGHT &&
        (dst.a == 0u || (src.r == 0 && src.g == 0 && src.b == 0))) {
        /* Opaque source replaces destination when fully opaque and no blend needed. */
    }

    /* Convert to straight alpha for math if needed. */
    bh_gfx_color_t s = src;
    s.a = src_a;
    if (src_alpha == BH_GFX_ALPHA_PREMUL) {
        s = premul_to_straight(s);
        s.a = src_a;
    }
    bh_gfx_color_t d = dst;
    if (dst_alpha == BH_GFX_ALPHA_PREMUL) {
        d = premul_to_straight(d);
    }

    /* Transparent dst fast path. */
    if (d.a == 0u) {
        bh_gfx_color_t out = s;
        if (src_alpha == BH_GFX_ALPHA_PREMUL) out = src; /* keep premul? */
        /* Return in straight alpha domain; caller decides. We return straight. */
        return out;
    }

    /* Opaque src fast path: replace. */
    if (s.a == 255u) {
        return s;
    }

    /* General src-over in straight alpha. */
    uint32_t inv_sa = 255u - s.a;
    /* out alpha */
    uint32_t out_a = (uint32_t)s.a + ((uint32_t)d.a * inv_sa + 127u) / 255u;
    if (out_a > 255u) out_a = 255u;

    /* weighted colors */
    uint32_t src_w = s.a;
    uint32_t dst_w = (uint32_t)d.a * inv_sa / 255u;

    uint32_t r = (uint32_t)s.r * src_w + (uint32_t)d.r * dst_w;
    uint32_t g = (uint32_t)s.g * src_w + (uint32_t)d.g * dst_w;
    uint32_t b = (uint32_t)s.b * src_w + (uint32_t)d.b * dst_w;

    bh_gfx_color_t out;
    if (out_a > 0u) {
        out.r = (uint8_t)((r + out_a / 2u) / out_a);
        out.g = (uint8_t)((g + out_a / 2u) / out_a);
        out.b = (uint8_t)((b + out_a / 2u) / out_a);
    } else {
        out.r = out.g = out.b = 0u;
    }
    out.a = (uint8_t)out_a;

    /* Convert back to requested alpha mode. */
    if (src_alpha == BH_GFX_ALPHA_PREMUL && mode != 0) {
        /* leave straight? We'll convert based on dst? Keep straight. */
    }
    if (dst_alpha == BH_GFX_ALPHA_PREMUL) {
        /* Return premul if destination was premul? ambiguous; return straight. */
    }
    return out;
}

/* Pixel read/write helpers reuse image.c color helpers by duplicating logic. */
static void read_color_img(bh_image_pixel_format_t format, const uint8_t *p, bh_gfx_color_t *c) {
    switch (format) {
        case BH_IMAGE_FMT_RGB888:
            c->r = p[0]; c->g = p[1]; c->b = p[2]; c->a = 255u; break;
        case BH_IMAGE_FMT_XRGB8888:
            c->b = p[0]; c->g = p[1]; c->r = p[2]; c->a = 255u; break;
        case BH_IMAGE_FMT_ARGB8888:
            c->b = p[0]; c->g = p[1]; c->r = p[2]; c->a = p[3]; break;
        case BH_IMAGE_FMT_RGBA8888:
            c->r = p[0]; c->g = p[1]; c->b = p[2]; c->a = p[3]; break;
        case BH_IMAGE_FMT_RGB565: {
            uint16_t v = (uint16_t)p[0] | ((uint16_t)p[1] << 8);
            uint8_t r5 = (uint8_t)((v >> 11) & 0x1F);
            uint8_t g6 = (uint8_t)((v >> 5) & 0x3F);
            uint8_t b5 = (uint8_t)(v & 0x1F);
            c->r = (uint8_t)((r5 << 3) | (r5 >> 2));
            c->g = (uint8_t)((g6 << 2) | (g6 >> 4));
            c->b = (uint8_t)((b5 << 3) | (b5 >> 2));
            c->a = 255u; break;
        }
        case BH_IMAGE_FMT_GRAY8:
            c->r = c->g = c->b = p[0]; c->a = 255u; break;
        default:
            c->r = c->g = c->b = c->a = 0u; break;
    }
}

static void write_color_img(bh_image_pixel_format_t format, uint8_t *p, const bh_gfx_color_t *c) {
    switch (format) {
        case BH_IMAGE_FMT_RGB888:
            p[0] = c->r; p[1] = c->g; p[2] = c->b; break;
        case BH_IMAGE_FMT_XRGB8888:
            p[0] = c->b; p[1] = c->g; p[2] = c->r; p[3] = 0u; break;
        case BH_IMAGE_FMT_ARGB8888:
            p[0] = c->b; p[1] = c->g; p[2] = c->r; p[3] = c->a; break;
        case BH_IMAGE_FMT_RGBA8888:
            p[0] = c->r; p[1] = c->g; p[2] = c->b; p[3] = c->a; break;
        case BH_IMAGE_FMT_RGB565: {
            uint8_t r5 = (uint8_t)(c->r >> 3);
            uint8_t g6 = (uint8_t)(c->g >> 2);
            uint8_t b5 = (uint8_t)(c->b >> 3);
            uint16_t v = (uint16_t)((r5 << 11) | (g6 << 5) | b5);
            p[0] = (uint8_t)(v & 0xFFu);
            p[1] = (uint8_t)(v >> 8); break;
        }
        case BH_IMAGE_FMT_GRAY8: {
            uint16_t y = (uint16_t)((c->r * 77u + c->g * 150u + c->b * 29u) >> 8);
            p[0] = (uint8_t)y; break;
        }
        default: break;
    }
}

void bh_gfx_read_pixel(bh_image_pixel_format_t fmt, const uint8_t *p, bh_gfx_color_t *c) {
    read_color_img(fmt, p, c);
}

void bh_gfx_write_pixel(bh_image_pixel_format_t fmt, uint8_t *p, const bh_gfx_color_t *c) {
    write_color_img(fmt, p, c);
}

