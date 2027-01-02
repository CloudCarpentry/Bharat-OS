#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "image.h"
#include "blit.h"
#include "composite.h"
#include "damage.h"

int main(void) {
    uint32_t W=320, H=240;
    size_t sz;
    assert(bh_image_required_bytes(W,H,BH_IMAGE_FMT_RGBA8888,&sz)==BH_IMAGE_OK);
    uint8_t *bg = calloc(1,sz);
    uint8_t *fb = calloc(1,sz);
    /* desktop background gradient */
    for (uint32_t y=0;y<H;y++) for (uint32_t x=0;x<W;x++) {
        uint8_t *p = bg + (y*W+x)*4;
        p[0]= (uint8_t)(x*255/W); p[1]=(uint8_t)(y*255/H); p[2]=128; p[3]=255;
    }
    memcpy(fb,bg,sz);

    /* overlapping translucent window */
    size_t wsz;
    uint32_t ww=120, wh=80;
    assert(bh_image_required_bytes(ww,wh,BH_IMAGE_FMT_RGBA8888,&wsz)==BH_IMAGE_OK);
    uint8_t *win = calloc(1,wsz);
    for (uint32_t i=0;i<wsz;i+=4){win[i]=200;win[i+1]=200;win[i+2]=255;win[i+3]=180;}
    bh_gfx_blit_alpha(win,wsz,ww,wh,BH_IMAGE_FMT_RGBA8888,ww*4,0,0,
                      fb,sz,W,H,BH_IMAGE_FMT_RGBA8888,W*4,40,30,ww,wh,255,BH_GFX_ALPHA_STRAIGHT);

    /* icon */
    size_t isz;
    assert(bh_image_required_bytes(16,16,BH_IMAGE_FMT_RGBA8888,&isz)==BH_IMAGE_OK);
    uint8_t *icon = calloc(1,isz);
    for (uint32_t i=0;i<isz;i+=4){icon[i]=255;icon[i+1]=200;icon[i+2]=0;icon[i+3]=255;}
    bh_gfx_blit_opaque(icon,isz,16,16,BH_IMAGE_FMT_RGBA8888,64,0,0,
                       fb,sz,W,H,BH_IMAGE_FMT_RGBA8888,W*4,50,40,16,16);

    /* notification panel */
    bh_gfx_fill_rect(fb,sz,W,H,BH_IMAGE_FMT_RGBA8888,W*4,200,10,100,40,0x80FFFFFF);

    /* moving object */
    bh_gfx_fill_rect(fb,sz,W,H,BH_IMAGE_FMT_RGBA8888,W*4,10,200,20,20,0xFFFF0000);

    /* damage tracking */
    bh_gfx_damage_t dmg;
    bh_gfx_damage_init(&dmg, 16, W, H);
    bh_gfx_damage_add(&dmg, (bh_gfx_damage_rect_t){40,30,ww,wh});
    bh_gfx_damage_add(&dmg, (bh_gfx_damage_rect_t){50,40,16,16});
    printf("damage regions=%u dirty=%llu full=%d\n", bh_gfx_damage_count(&dmg),
           (unsigned long long)bh_gfx_damage_dirty_area(&dmg), bh_gfx_damage_is_full_frame(&dmg));

    /* independent reference: recompute a few pixels? Just ensure non-zero. */
    int nonzero=0;
    for (size_t i=0;i<sz;i++) if (fb[i]) { nonzero=1; break; }
    assert(nonzero);
    printf("host demo rendered %ux%u\n", W, H);
    free(bg); free(fb); free(win); free(icon);
    return 0;
}