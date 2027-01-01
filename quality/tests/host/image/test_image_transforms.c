#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "image.h"

static void read_file(const char* path, unsigned char** buf, size_t* sz) {
    FILE* f=fopen(path,"rb");
    assert(f);
    fseek(f,0,SEEK_END); *sz=ftell(f); fseek(f,0,SEEK_SET);
    *buf=malloc(*sz); assert(*buf);
    assert(fread(*buf,1,*sz,f)==*sz); fclose(f);
}

int main(void) {
    /* Load PPM 4x3 */
    unsigned char *data; size_t sz;
    read_file("quality/tests/fixtures/image/synthetic_4x3.ppm",&data,&sz);
    bh_image_desc_t desc;
    assert(bh_image_identify(data,sz,&desc)==BH_IMAGE_OK);
    size_t needed; assert(bh_image_required_bytes(4,3,BH_IMAGE_FMT_RGB888,&needed)==BH_IMAGE_OK);
    unsigned char *src=malloc(needed);
    assert(bh_image_decode(data,sz,BH_IMAGE_FMT_RGB888,src,needed,&desc)==BH_IMAGE_OK);

    /* Convert to gray */
    size_t gneeded; assert(bh_image_required_bytes(4,3,BH_IMAGE_FMT_GRAY8,&gneeded)==BH_IMAGE_OK);
    unsigned char *gray=malloc(gneeded);
    assert(bh_image_convert(src,needed,4,3,BH_IMAGE_FMT_RGB888,12,gray,gneeded,BH_IMAGE_FMT_GRAY8,4)==BH_IMAGE_OK);
    /* stride should be >= 4*1? Actually gray stride 4 (provided). OK */
    printf("gray[0]=%d\n", gray[0]);

    /* Flip horizontal: first pixel should become last of row */
    unsigned char *fh=malloc(needed);
    assert(bh_image_flip_horizontal(src,needed,4,3,BH_IMAGE_FMT_RGB888,12,fh,needed,12)==BH_IMAGE_OK);
    /* src first pixel (0,0); flipped row first should be src (3,0) */
    printf("fh first: %d %d %d\n", fh[0],fh[1],fh[2]);

    /* Crop 2x2 at (1,1) */
    size_t cneeded; assert(bh_image_required_bytes(2,2,BH_IMAGE_FMT_RGB888,&cneeded)==BH_IMAGE_OK);
    unsigned char *crop=malloc(cneeded);
    assert(bh_image_crop(src,needed,4,3,BH_IMAGE_FMT_RGB888,12,1,1,2,2,crop,cneeded,6)==BH_IMAGE_OK);

    /* Resize nearest to 2x2 */
    unsigned char *rn=malloc(cneeded);
    assert(bh_image_resize_nearest(src,needed,4,3,BH_IMAGE_FMT_RGB888,12,2,2,rn,cneeded,6)==BH_IMAGE_OK);

    /* Resize bilinear to 2x2 */
    unsigned char *rb=malloc(cneeded);
    assert(bh_image_resize_bilinear(src,needed,4,3,BH_IMAGE_FMT_RGB888,12,2,2,rb,cneeded,6)==BH_IMAGE_OK);

    /* Rotate 90 */
    size_t rneeded; assert(bh_image_required_bytes(3,4,BH_IMAGE_FMT_RGB888,&rneeded)==BH_IMAGE_OK);
    unsigned char *rot=malloc(rneeded);
    assert(bh_image_rotate_90(src,needed,4,3,BH_IMAGE_FMT_RGB888,12,rot,rneeded,9)==BH_IMAGE_OK);

    /* Overlap rejection */
    assert(bh_image_convert(src,needed,4,3,BH_IMAGE_FMT_RGB888,12,src,needed,BH_IMAGE_FMT_GRAY8,4)==BH_IMAGE_ERR_OVERLAP);

    /* buffer too small */
    unsigned char small[1];
    assert(bh_image_decode(data,sz,BH_IMAGE_FMT_RGB888,small,1,&desc)==BH_IMAGE_ERR_BUFFER_TOO_SMALL);

    printf("TRANSFORM TESTS PASSED\n");
    return 0;
}
