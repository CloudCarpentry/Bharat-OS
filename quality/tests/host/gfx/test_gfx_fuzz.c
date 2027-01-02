#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "image.h"
#include "blit.h"
#include "composite.h"
#include "damage.h"

static uint32_t rng=12345;
static uint32_t rnd(void){ rng = rng*1664525u+1013904223u; return rng; }

int main(void) {
    /* 100k rect/stride/bounds cases */
    for (int i=0;i<100000;i++) {
        uint32_t W = 1 + rnd()%64;
        uint32_t H = 1 + rnd()%64;
        size_t sz; 
        if (bh_image_required_bytes(W,H,BH_IMAGE_FMT_RGBA8888,&sz)!=BH_IMAGE_OK) continue;
        uint8_t *buf = calloc(1,sz);
        size_t stride = W*4 + (rnd()%4)*4;
        if (stride < W*4) stride = W*4;
        /* validate buffer with possibly wrong stride; just call fill with clipped rect */
        int32_t x = (int32_t)(rnd()% (W+10)) - 5;
        int32_t y = (int32_t)(rnd()% (H+10)) - 5;
        uint32_t w = rnd()% (W+5);
        uint32_t h = rnd()% (H+5);
        bh_gfx_fill_rect(buf,sz,W,H,BH_IMAGE_FMT_RGBA8888,stride,x,y,w,h,0xFFAABBCC);
        free(buf);
    }

    /* 20k compositing and damage lifecycle ops */
    for (int i=0;i<20000;i++) {
        bh_gfx_damage_t d;
        bh_gfx_damage_init(&d, 1 + rnd()%8, 64, 64);
        for (int j=0;j<5;j++) {
            bh_gfx_damage_rect_t r = { (int32_t)(rnd()%70)-5, (int32_t)(rnd()%70)-5,
                                      (int32_t)(1+rnd()%20), (int32_t)(1+rnd()%20) };
            bh_gfx_damage_add(&d, r);
        }
        /* compositing */
        bh_gfx_color_t a = { (uint8_t)rnd(), (uint8_t)rnd(), (uint8_t)rnd(), (uint8_t)rnd() };
        bh_gfx_color_t b = { (uint8_t)rnd(), (uint8_t)rnd(), (uint8_t)rnd(), (uint8_t)rnd() };
        bh_gfx_blend_src_over(a,b, (uint8_t)rnd(), BH_GFX_BLEND_SRC_OVER, BH_GFX_ALPHA_STRAIGHT, BH_GFX_ALPHA_STRAIGHT);
        bh_gfx_blend_src_over(a,b, (uint8_t)rnd(), BH_GFX_BLEND_CONST_OPACITY, BH_GFX_ALPHA_STRAIGHT, BH_GFX_ALPHA_STRAIGHT);
    }
    printf("fuzz passed\n");
    return 0;
}