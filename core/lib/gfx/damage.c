/* SPDX-License-Identifier: MIT */
#include "damage.h"


static int rect_valid(bh_gfx_damage_rect_t r) {
    return r.width > 0 && r.height > 0;
}

static int rects_intersect(bh_gfx_damage_rect_t a, bh_gfx_damage_rect_t b) {
    if (!rect_valid(a) || !rect_valid(b)) return 0;
    int32_t x1 = a.x > b.x ? a.x : b.x;
    int32_t y1 = a.y > b.y ? a.y : b.y;
    int32_t x2 = (a.x + a.width) < (b.x + b.width) ? (a.x + a.width) : (b.x + b.width);
    int32_t y2 = (a.y + a.height) < (b.y + b.height) ? (a.y + a.height) : (b.y + b.height);
    return x2 > x1 && y2 > y1;
}

static int rect_contains(bh_gfx_damage_rect_t outer, bh_gfx_damage_rect_t inner) {
    if (!rect_valid(outer) || !rect_valid(inner)) return 0;
    return inner.x >= outer.x && inner.y >= outer.y &&
           inner.x + inner.width <= outer.x + outer.width &&
           inner.y + inner.height <= outer.y + outer.height;
}

static bh_gfx_damage_rect_t clip_rect(bh_gfx_damage_rect_t r, uint32_t w, uint32_t h) {
    bh_gfx_damage_rect_t out = {0,0,0,0};
    if (!rect_valid(r)) return out;
    int32_t x1 = r.x < 0 ? 0 : r.x;
    int32_t y1 = r.y < 0 ? 0 : r.y;
    int32_t x2 = r.x + r.width;
    if (x2 > (int32_t)w) x2 = (int32_t)w;
    int32_t y2 = r.y + r.height;
    if (y2 > (int32_t)h) y2 = (int32_t)h;
    if (x2 <= x1 || y2 <= y1) return out;
    out.x = x1; out.y = y1; out.width = x2 - x1; out.height = y2 - y1;
    return out;
}

static uint64_t rect_area(bh_gfx_damage_rect_t r) {
    if (!rect_valid(r)) return 0;
    return (uint64_t)r.width * (uint64_t)r.height;
}

void bh_gfx_damage_init(bh_gfx_damage_t *d, uint32_t max_regions, uint32_t width, uint32_t height) {
    if (!d) return;
    for (size_t _i = 0; _i < sizeof(*d); ++_i) ((unsigned char *)d)[_i] = 0;
    if (max_regions == 0u || max_regions > BH_GFX_DAMAGE_MAX_REGIONS)
        max_regions = BH_GFX_DAMAGE_MAX_REGIONS;
    d->max_regions = max_regions;
    d->width = width;
    d->height = height;
    d->frame_pixels = (uint64_t)width * (uint64_t)height;
}

void bh_gfx_damage_reset(bh_gfx_damage_t *d) {
    if (!d) return;
    d->count = 0;
    d->full_frame = 0;
    d->dirty_pixels = 0;
    /* keep stats? reset cumulative? Reset all. */
    d->add_calls = 0;
    d->merge_calls = 0;
    d->redundant_drops = 0;
    d->fallback_count = 0;
}

int bh_gfx_damage_add(bh_gfx_damage_t *d, bh_gfx_damage_rect_t rect) {
    if (!d) return -1;
    d->add_calls++;
    rect = clip_rect(rect, d->width, d->height);
    if (!rect_valid(rect)) return 0;

    /* If full frame already, ignore. */
    if (d->full_frame) return 1;

    /* Redundant: if contained in existing region, drop. */
    for (uint32_t i = 0; i < d->count; ++i) {
        if (rect_contains(d->regions[i], rect)) {
            d->redundant_drops++;
            return 0;
        }
    }

    /* Merge with overlapping/touching regions. */
    /* First, find regions to merge. */
    int merged = 0;
    bh_gfx_damage_rect_t acc = rect;
    /* We'll rebuild list. */
    bh_gfx_damage_rect_t tmp[BH_GFX_DAMAGE_MAX_REGIONS];
    for (size_t _i = 0; _i < sizeof(tmp); ++_i) ((unsigned char *)tmp)[_i] = 0;
    uint32_t tc = 0;

    for (uint32_t i = 0; i < d->count; ++i) {
        if (rects_intersect(d->regions[i], acc) ||
            /* touching edges merge */
            (d->regions[i].x <= acc.x + acc.width && acc.x <= d->regions[i].x + d->regions[i].width &&
             (d->regions[i].y == acc.y + acc.height || acc.y == d->regions[i].y + d->regions[i].height)) ||
            (d->regions[i].y <= acc.y + acc.height && acc.y <= d->regions[i].y + d->regions[i].height &&
             (d->regions[i].x == acc.x + acc.width || acc.x == d->regions[i].x + d->regions[i].width))) {
            /* merge */
            int32_t x1 = acc.x < d->regions[i].x ? acc.x : d->regions[i].x;
            int32_t y1 = acc.y < d->regions[i].y ? acc.y : d->regions[i].y;
            int32_t x2 = (acc.x + acc.width) > (d->regions[i].x + d->regions[i].width) ? (acc.x + acc.width) : (d->regions[i].x + d->regions[i].width);
            int32_t y2 = (acc.y + acc.height) > (d->regions[i].y + d->regions[i].height) ? (acc.y + acc.height) : (d->regions[i].y + d->regions[i].height);
            acc.x = x1; acc.y = y1; acc.width = x2 - x1; acc.height = y2 - y1;
            d->merge_calls++;
            merged = 1;
        } else {
            if (tc < d->max_regions) {
                tmp[tc++] = d->regions[i];
            }
        }
    }
    (void)merged;

    /* Also remove regions contained in acc. */
    uint32_t tc2 = 0;
    for (uint32_t i = 0; i < tc; ++i) {
        if (rect_contains(acc, tmp[i])) {
            d->redundant_drops++;
            continue;
        }
        if (tc2 < d->max_regions) tmp[tc2++] = tmp[i];
    }
    tc = tc2;

    /* Add acc. */
    if (tc >= d->max_regions) {
        /* capacity exceeded -> full frame fallback */
        d->full_frame = 1;
        d->count = 0;
        d->fallback_count++;
        d->dirty_pixels = d->frame_pixels;
        return 1;
    }
    tmp[tc++] = acc;

    /* Copy back. */
    d->count = tc;
    for (uint32_t i = 0; i < tc; ++i) d->regions[i] = tmp[i];

    /* Recompute dirty pixels as union area (approx sum minus overlaps). We'll
       compute sum of areas capped at frame. */
    uint64_t sum = 0;
    for (uint32_t i = 0; i < d->count; ++i) {
        sum += rect_area(d->regions[i]);
        if (sum > d->frame_pixels) { sum = d->frame_pixels; break; }
    }
    d->dirty_pixels = sum;
    return 0;
}

uint32_t bh_gfx_damage_count(const bh_gfx_damage_t *d) {
    if (!d) return 0;
    if (d->full_frame) return 1;
    return d->count;
}

const bh_gfx_damage_rect_t *bh_gfx_damage_regions(const bh_gfx_damage_t *d) {
    if (!d) return NULL;
    return d->regions;
}

int bh_gfx_damage_is_full_frame(const bh_gfx_damage_t *d) {
    if (!d) return 0;
    return d->full_frame;
}

uint64_t bh_gfx_damage_dirty_area(const bh_gfx_damage_t *d) {
    if (!d) return 0;
    if (d->full_frame) return d->frame_pixels;
    return d->dirty_pixels;
}

void bh_gfx_damage_get_stats(const bh_gfx_damage_t *d,
                            uint64_t *dirty_pixels, uint64_t *frame_pixels,
                            uint64_t *add_calls, uint64_t *merge_calls,
                            uint64_t *redundant_drops, uint64_t *fallback_count) {
    if (!d) return;
    if (dirty_pixels) *dirty_pixels = d->dirty_pixels;
    if (frame_pixels) *frame_pixels = d->frame_pixels;
    if (add_calls) *add_calls = d->add_calls;
    if (merge_calls) *merge_calls = d->merge_calls;
    if (redundant_drops) *redundant_drops = d->redundant_drops;
    if (fallback_count) *fallback_count = d->fallback_count;
}