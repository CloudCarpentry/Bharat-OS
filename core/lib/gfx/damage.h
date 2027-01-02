/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_LIB_GFX_DAMAGE_H
#define BHARAT_LIB_GFX_DAMAGE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef BH_GFX_DAMAGE_MAX_REGIONS
#define BH_GFX_DAMAGE_MAX_REGIONS 64u
#endif

typedef struct {
    int32_t x, y;
    int32_t width, height;
} bh_gfx_damage_rect_t;

typedef struct {
    uint32_t max_regions;
    uint32_t width, height;
    bh_gfx_damage_rect_t regions[BH_GFX_DAMAGE_MAX_REGIONS];
    uint32_t count;
    int full_frame;
    /* stats */
    uint64_t dirty_pixels;
    uint64_t frame_pixels;
    uint64_t add_calls;
    uint64_t merge_calls;
    uint64_t redundant_drops;
    uint64_t fallback_count;
} bh_gfx_damage_t;

void bh_gfx_damage_init(bh_gfx_damage_t *d, uint32_t max_regions, uint32_t width, uint32_t height);
void bh_gfx_damage_reset(bh_gfx_damage_t *d);
int bh_gfx_damage_add(bh_gfx_damage_t *d, bh_gfx_damage_rect_t rect); /* 0 ok, 1 full-frame fallback */
uint32_t bh_gfx_damage_count(const bh_gfx_damage_t *d);
const bh_gfx_damage_rect_t *bh_gfx_damage_regions(const bh_gfx_damage_t *d);
int bh_gfx_damage_is_full_frame(const bh_gfx_damage_t *d);
uint64_t bh_gfx_damage_dirty_area(const bh_gfx_damage_t *d);
void bh_gfx_damage_get_stats(const bh_gfx_damage_t *d,
                            uint64_t *dirty_pixels, uint64_t *frame_pixels,
                            uint64_t *add_calls, uint64_t *merge_calls,
                            uint64_t *redundant_drops, uint64_t *fallback_count);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_LIB_GFX_DAMAGE_H */