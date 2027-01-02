#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "image.h"
#include "blit.h"

static void test_fill_and_read() {
    size_t sz;
    assert(bh_image_required_bytes(4,4,BH_IMAGE_FMT_RGBA8888,&sz)==BH_IMAGE_OK);
    uint8_t *buf = calloc(1,sz);
    assert(bh_gfx_fill_rect(buf,sz,4,4,BH_IMAGE_FMT_RGBA8888,16,0,0,2,2,0xFF0000FF)==BH_IMAGE_OK);
    /* pixel (0,0) should be red */
    assert(buf[0]==0 && buf[1]==0 && buf[2]==255 && buf[3]==255); /* RGBA */
    /* out of bounds fill should clip */
    assert(bh_gfx_fill_rect(buf,sz,4,4,BH_IMAGE_FMT_RGBA8888,16,-10,-10,3,3,0xFF00FF00)==BH_IMAGE_OK);
    free(buf);
}

static void test_opaque_blit_bounds() {
    size_t sz;
    assert(bh_image_required_bytes(4,4,BH_IMAGE_FMT_RGBA8888,&sz)==BH_IMAGE_OK);
    uint8_t *src = calloc(1,sz);
    uint8_t *dst = calloc(1,sz);
    /* fill src with green */
    for (size_t i=0;i<sz;i+=4){src[i]=0;src[i+1]=255;src[i+2]=0;src[i+3]=255;}
    /* blit src (1,1)-(3,3) to dst at (0,0) */
    assert(bh_gfx_blit_opaque(src,sz,4,4,BH_IMAGE_FMT_RGBA8888,16,1,1,
                              dst,sz,4,4,BH_IMAGE_FMT_RGBA8888,16,0,0,2,2)==BH_IMAGE_OK);
    assert(dst[0]==0 && dst[1]==255 && dst[2]==0 && dst[3]==255);
    free(src); free(dst);
}

static void test_overlap_reject() {
    size_t sz;
    assert(bh_image_required_bytes(4,4,BH_IMAGE_FMT_RGBA8888,&sz)==BH_IMAGE_OK);
    uint8_t *buf = calloc(1,sz);
    /* src and dst same buffer overlapping should reject */
    bh_image_status_t st = bh_gfx_blit_opaque(buf,sz,4,4,BH_IMAGE_FMT_RGBA8888,16,0,0,
                                            buf,sz,4,4,BH_IMAGE_FMT_RGBA8888,16,1,1,2,2);
    assert(st == BH_IMAGE_ERR_OVERLAP);
    free(buf);
}

static void test_signed_position() {
    size_t sz;
    assert(bh_image_required_bytes(4,4,BH_IMAGE_FMT_RGBA8888,&sz)==BH_IMAGE_OK);
    uint8_t *src = calloc(1,sz);
    uint8_t *dst = calloc(1,sz);
    src[0]=10;src[1]=20;src[2]=30;src[3]=255;
    /* src_x=-1 should clip and not crash */
    assert(bh_gfx_blit_opaque(src,sz,4,4,BH_IMAGE_FMT_RGBA8888,16,-1,-1,
                              dst,sz,4,4,BH_IMAGE_FMT_RGBA8888,16,0,0,3,3)==BH_IMAGE_OK);
    free(src); free(dst);
}

static void test_alpha_blit() {
    size_t sz;
    assert(bh_image_required_bytes(2,2,BH_IMAGE_FMT_RGBA8888,&sz)==BH_IMAGE_OK);
    uint8_t *src = calloc(1,sz);
    uint8_t *dst = calloc(1,sz);
    /* dst white opaque */
    for (size_t i=0;i<sz;i+=4){dst[i]=255;dst[i+1]=255;dst[i+2]=255;dst[i+3]=255;}
    /* src red half alpha */
    src[0]=255;src[1]=0;src[2]=0;src[3]=128;
    assert(bh_gfx_blit_alpha(src,sz,2,2,BH_IMAGE_FMT_RGBA8888,8,0,0,
                              dst,sz,2,2,BH_IMAGE_FMT_RGBA8888,8,0,0,2,2,
                              255,BH_GFX_ALPHA_STRAIGHT)==BH_IMAGE_OK);
    /* result should be pinkish */
    assert(dst[0] > 100);
    free(src); free(dst);
}

static void test_scaled() {
    size_t sz4, sz2;
    assert(bh_image_required_bytes(4,4,BH_IMAGE_FMT_RGBA8888,&sz4)==BH_IMAGE_OK);
    assert(bh_image_required_bytes(2,2,BH_IMAGE_FMT_RGBA8888,&sz2)==BH_IMAGE_OK);
    uint8_t *src = calloc(1,sz4);
    uint8_t *dst = calloc(1,sz2);
    src[0]=255;src[3]=255;
    assert(bh_gfx_blit_scaled(src,sz4,4,4,BH_IMAGE_FMT_RGBA8888,16,
                              dst,sz2,2,2,BH_IMAGE_FMT_RGBA8888,8,0,0,2,2)==BH_IMAGE_OK);
    free(src); free(dst);
}

int main(void) {
    test_fill_and_read();
    test_opaque_blit_bounds();
    test_overlap_reject();
    test_signed_position();
    test_alpha_blit();
    test_scaled();
    printf("test_gfx_blit passed\n");
    return 0;
}