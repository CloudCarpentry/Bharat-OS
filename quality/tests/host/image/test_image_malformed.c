#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "image.h"

static unsigned int rng_state = 12345u;
static unsigned int rng(void) {
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state;
}

int main(void) {
    const int CASES = 100000;
    unsigned char buf[512];
    unsigned char out[4096];
    int crashes = 0;
    for (int i = 0; i < CASES; ++i) {
        size_t sz = rng() % 513;
        /* occasionally small/large */
        if (i % 7 == 0) sz = rng() % 64;
        for (size_t j = 0; j < sz; ++j) buf[j] = (unsigned char)(rng() & 0xFF);
        bh_image_desc_t desc;
        bh_image_status_t st = bh_image_identify(buf, sz, &desc);
        if (st == BH_IMAGE_OK) {
            /* attempt decode into limited buffer; must not crash */
            bh_image_desc_t d2;
            bh_image_status_t drc = bh_image_decode(buf, sz, BH_IMAGE_FMT_UNKNOWN, out, sizeof(out), &d2);
            (void)drc;
            /* also try requested formats */
            bh_image_decode(buf, sz, BH_IMAGE_FMT_RGB888, out, sizeof(out), &d2);
            bh_image_decode(buf, sz, BH_IMAGE_FMT_RGBA8888, out, sizeof(out), &d2);
        }
        /* exercise conversion with random params occasionally */
        if (i % 1000 == 0) {
            unsigned char a[64], b[64];
            memset(a, 0, sizeof(a)); memset(b,0,sizeof(b));
            bh_image_convert(a, sizeof(a), 4, 4, BH_IMAGE_FMT_RGB888, 12, b, sizeof(b), BH_IMAGE_FMT_GRAY8, 4);
        }
    }
    /* explicit malformed cases */
    {
        /* truncated BMP */
        unsigned char b[10] = { 'B','M' };
        bh_image_desc_t desc;
        assert(bh_image_identify(b, 10, &desc) != BH_IMAGE_OK);
    }
    {
        /* invalid dimensions via QOI header */
        unsigned char q[14] = { 'q','o','i','f', 0,0,0,0, 0,0,0,5, 3, 0 };
        bh_image_desc_t desc;
        /* width 0 */
        assert(bh_image_identify(q, 14, &desc) != BH_IMAGE_OK);
    }
    {
        /* overflow dimensions */
        /* BMP with huge width */
        unsigned char bmp[54];
        memset(bmp,0,54);
        bmp[0]='B'; bmp[1]='M';
        /* width at 18 = 0xFFFFFFFF */
        bmp[18]=0xFF;bmp[19]=0xFF;bmp[20]=0xFF;bmp[21]=0xFF;
        bmp[22]=1;bmp[23]=0;bmp[24]=0;bmp[25]=0;
        /* bpp 24 at 28 */
        bmp[28]=24; bmp[29]=0;
        bh_image_desc_t desc;
        /* planes */
        bmp[26]=1;
        /* dib size */
        bmp[14]=40;
        assert(bh_image_identify(bmp,54,&desc)!=BH_IMAGE_OK);
    }
    printf("MALFORMED TESTS PASSED (%d cases)\n", CASES);
    return 0;
}
