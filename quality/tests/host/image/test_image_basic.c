#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "image.h"

static void read_file(const char* path, unsigned char** buf, size_t* sz) {
    FILE* f=fopen(path,"rb");
    assert(f);
    fseek(f,0,SEEK_END);
    *sz=ftell(f);
    fseek(f,0,SEEK_SET);
    *buf=malloc(*sz);
    assert(*buf);
    assert(fread(*buf,1,*sz,f)==*sz);
    fclose(f);
}

int main(void) {
    /* BMP24 */
    unsigned char *data; size_t sz;
    read_file("quality/tests/fixtures/image/synthetic_4x3_24.bmp",&data,&sz);
    bh_image_desc_t desc;
    assert(bh_image_identify(data,sz,&desc)==BH_IMAGE_OK);
    printf("BMP24: %ux%u fmt=%d\n",desc.width,desc.height,desc.format);
    assert(desc.width==4 && desc.height==3 && desc.format==BH_IMAGE_FMT_RGB888);
    size_t needed;
    assert(bh_image_required_bytes(4,3,BH_IMAGE_FMT_RGB888,&needed)==BH_IMAGE_OK);
    unsigned char *out=malloc(needed);
    assert(bh_image_decode(data,sz,BH_IMAGE_FMT_RGB888,out,needed,&desc)==BH_IMAGE_OK);
    /* check first pixel */
    /* original first pixel (0,0): r=0? x=0 y=0 => r=0,g=50,b=100 */
    printf("first pixel: %d %d %d\n", out[0],out[1],out[2]);
    assert(out[0]==0 && out[1]==50 && out[2]==100);

    /* PPM */
    read_file("quality/tests/fixtures/image/synthetic_4x3.ppm",&data,&sz);
    assert(bh_image_identify(data,sz,&desc)==BH_IMAGE_OK);
    assert(desc.format==BH_IMAGE_FMT_RGB888);
    assert(bh_image_decode(data,sz,BH_IMAGE_FMT_RGB888,out,needed,&desc)==BH_IMAGE_OK);
    assert(out[0]==0 && out[1]==50 && out[2]==100);

    /* QOI */
    read_file("quality/tests/fixtures/image/synthetic_4x3.qoi",&data,&sz);
    assert(bh_image_identify(data,sz,&desc)==BH_IMAGE_OK);
    printf("QOI: %ux%u fmt=%d\n",desc.width,desc.height,desc.format);
    assert(desc.width==4 && desc.height==3);
    assert(bh_image_decode(data,sz,BH_IMAGE_FMT_RGB888,out,needed,&desc)==BH_IMAGE_OK);
    for (size_t i=0;i<needed;i++) {
        /* compare with ppm decode? recompute expected from fixture pixels */
    }
    /* decode ppm to reference */
    read_file("quality/tests/fixtures/image/synthetic_4x3.ppm",&data,&sz);
    unsigned char *ref=malloc(needed);
    assert(bh_image_decode(data,sz,BH_IMAGE_FMT_RGB888,ref,needed,&desc)==BH_IMAGE_OK);
    read_file("quality/tests/fixtures/image/synthetic_4x3.qoi",&data,&sz);
    assert(bh_image_decode(data,sz,BH_IMAGE_FMT_RGB888,out,needed,&desc)==BH_IMAGE_OK);
    assert(memcmp(out,ref,needed)==0);
    printf("QOI roundtrip OK\n");

    /* BMP32 decode to RGBA */
    read_file("quality/tests/fixtures/image/synthetic_4x3_32.bmp",&data,&sz);
    assert(bh_image_identify(data,sz,&desc)==BH_IMAGE_OK);
    assert(desc.format==BH_IMAGE_FMT_RGBA8888);
    size_t needed32;
    assert(bh_image_required_bytes(4,3,BH_IMAGE_FMT_RGBA8888,&needed32)==BH_IMAGE_OK);
    unsigned char *out32=malloc(needed32);
    assert(bh_image_decode(data,sz,BH_IMAGE_FMT_RGBA8888,out32,needed32,&desc)==BH_IMAGE_OK);
    /* first pixel bottom-left? decode handles bottom-up; output top-down first pixel (0,0) should r=0,g=50,b=100,a=200 */
    printf("bmp32 first pixel: %d %d %d %d\n", out32[0],out32[1],out32[2],out32[3]);
    assert(out32[0]==0 && out32[1]==50 && out32[2]==100 && out32[3]==200);

    printf("ALL BASIC TESTS PASSED\n");
    return 0;
}
