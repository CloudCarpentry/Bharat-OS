#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "composite.h"
#include "blit.h"

static void test_blend_opaque_over() {
    bh_gfx_color_t src = {255,0,0,255};
    bh_gfx_color_t dst = {0,0,255,255};
    bh_gfx_color_t out = bh_gfx_blend_src_over(src, dst, 255, BH_GFX_BLEND_SRC_OVER,
                                                BH_GFX_ALPHA_STRAIGHT, BH_GFX_ALPHA_STRAIGHT);
    assert(out.r==255 && out.g==0 && out.b==0 && out.a==255);
}

static void test_blend_transparent_src() {
    bh_gfx_color_t src = {255,0,0,0};
    bh_gfx_color_t dst = {0,0,255,255};
    bh_gfx_color_t out = bh_gfx_blend_src_over(src, dst, 255, BH_GFX_BLEND_SRC_OVER,
                                                BH_GFX_ALPHA_STRAIGHT, BH_GFX_ALPHA_STRAIGHT);
    assert(out.r==0 && out.g==0 && out.b==255 && out.a==255);
}

static void test_blend_half() {
    bh_gfx_color_t src = {255,0,0,128};
    bh_gfx_color_t dst = {0,0,0,255};
    bh_gfx_color_t out = bh_gfx_blend_src_over(src, dst, 255, BH_GFX_BLEND_SRC_OVER,
                                                BH_GFX_ALPHA_STRAIGHT, BH_GFX_ALPHA_STRAIGHT);
    /* approx 128/255 red over black */
    assert(out.r > 100 && out.r < 140);
    assert(out.a == 255);
}

static void test_const_opacity() {
    bh_gfx_color_t src = {255,255,255,255};
    bh_gfx_color_t dst = {0,0,0,255};
    bh_gfx_color_t out = bh_gfx_blend_src_over(src, dst, 128, BH_GFX_BLEND_CONST_OPACITY,
                                                BH_GFX_ALPHA_STRAIGHT, BH_GFX_ALPHA_STRAIGHT);
    assert(out.r > 100 && out.r < 140);
}

static void test_fast_paths() {
    assert(bh_gfx_is_transparent((bh_gfx_color_t){0,0,0,0}));
    assert(bh_gfx_is_opaque((bh_gfx_color_t){0,0,0,255}));
}

int main(void) {
    test_blend_opaque_over();
    test_blend_transparent_src();
    test_blend_half();
    test_const_opacity();
    test_fast_paths();
    printf("test_gfx_composite passed\n");
    return 0;
}