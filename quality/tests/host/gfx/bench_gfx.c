#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "image.h"
#include "blit.h"

static double now_ms(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return t.tv_sec*1000.0 + t.tv_nsec/1e6; }

int main(void) {
    int sizes[][2] = {{320,240},{640,480},{1280,720},{1920,1080}};
    for (int s=0;s<4;s++) {
        uint32_t W=sizes[s][0], H=sizes[s][1];
        size_t sz; bh_image_required_bytes(W,H,BH_IMAGE_FMT_RGBA8888,&sz);
        uint8_t *fb=calloc(1,sz);
        uint8_t *src=calloc(1,sz);
        memset(src,0xAA,sz);
        /* fill benchmark */
        double t0=now_ms();
        for (int i=0;i<10;i++) bh_gfx_fill_rect(fb,sz,W,H,BH_IMAGE_FMT_RGBA8888,W*4,0,0,W,H,0xFF112233);
        double t1=now_ms();
        /* blit benchmark */
        double t2=now_ms();
        for (int i=0;i<10;i++) bh_gfx_blit_opaque(src,sz,W,H,BH_IMAGE_FMT_RGBA8888,W*4,0,0,fb,sz,W,H,BH_IMAGE_FMT_RGBA8888,W*4,0,0,W,H);
        double t3=now_ms();
        double fill_ms=(t1-t0)/10.0, blit_ms=(t3-t2)/10.0;
        double fill_pps = (double)W*H/(fill_ms/1000.0);
        double blit_pps = (double)W*H/(blit_ms/1000.0);
        printf("%ux%u fill=%.3fms (%.1f Mpix/s) blit=%.3fms (%.1f Mpix/s) mem=%zu\n",
               W,H,fill_ms,fill_pps/1e6,blit_ms,blit_pps/1e6,sz);
        free(fb); free(src);
    }
    return 0;
}