#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "camera.h"
#include "image.h"
#include "blit.h"

int main(void) {
    uint32_t W=32, H=24;
    size_t sz = W*H*3;
    uint8_t *buf = calloc(1, sz);
    bh_camera_frame_t frame;
    assert(bh_camera_generate_synthetic_frame(W, H, BH_CAMERA_PIXFMT_RGB888, 5, 500, buf, sz, &frame) == BH_CAMERA_OK);
    /* ROI */
    uint8_t *roi = calloc(1, 8*8*3);
    assert(bh_camera_extract_roi(buf, sz, W, H, BH_IMAGE_FMT_RGB888, W*3, 4,4,8,8, roi, 8*8*3, 8*3) == BH_CAMERA_OK);
    /* resize to 16x16 */
    uint8_t *rs = calloc(1, 16*16*3);
    assert(bh_camera_resize(buf, sz, W, H, BH_IMAGE_FMT_RGB888, W*3, 16,16, rs, 16*16*3, 16*3, true) == BH_CAMERA_OK);
    /* tensor */
    bh_camera_tensor_params_t p; memset(&p,0,sizeof(p));
    p.width=16; p.height=16; p.layout=BH_CAMERA_TENSOR_HWC; p.channel_order=BH_CAMERA_TENSOR_RGB;
    p.dtype=BH_CAMERA_TENSOR_UINT8; p.scale=1.0f; p.zero_point=0;
    uint8_t *t = calloc(1,16*16*3);
    assert(bh_camera_preprocess_tensor(buf,sz,W,H,BH_IMAGE_FMT_RGB888,W*3,&p,t,16*16*3)==BH_CAMERA_OK);
    printf("camera demo: rendered %ux%u roi+tensor OK\n", W, H);
    free(buf); free(roi); free(rs); free(t);
    return 0;
}