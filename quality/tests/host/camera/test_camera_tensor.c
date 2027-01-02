#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "camera.h"

int main(void) {
    uint32_t W=8, H=8;
    size_t sz = W*H*3;
    uint8_t *buf = calloc(1, sz);
    for (size_t i=0;i<sz;i++) buf[i]=(uint8_t)(i&0xFF);
    /* UINT8 HWC */
    bh_camera_tensor_params_t p;
    memset(&p,0,sizeof(p));
    p.width=4; p.height=4; p.layout=BH_CAMERA_TENSOR_HWC; p.channel_order=BH_CAMERA_TENSOR_RGB;
    p.dtype=BH_CAMERA_TENSOR_UINT8; p.scale=255.0f; p.zero_point=0;
    size_t outsz = 4*4*3;
    uint8_t *out = calloc(1, outsz);
    assert(bh_camera_preprocess_tensor(buf, sz, W, H, BH_IMAGE_FMT_RGB888, W*3, &p, out, outsz) == BH_CAMERA_OK);
    /* INT8 CHW */
    p.layout=BH_CAMERA_TENSOR_CHW; p.dtype=BH_CAMERA_TENSOR_INT8; p.scale=127.0f;
    size_t outsz2 = 4*4*3;
    int8_t *out2 = calloc(1, outsz2);
    assert(bh_camera_preprocess_tensor(buf, sz, W, H, BH_IMAGE_FMT_RGB888, W*3, &p, out2, outsz2) == BH_CAMERA_OK);
    /* FLOAT32 */
    p.dtype=BH_CAMERA_TENSOR_FLOAT32; p.use_mean_std=0; p.scale=1.0f/255.0f;
    size_t outsz3 = 4*4*3*sizeof(float);
    float *out3 = calloc(1, outsz3);
    assert(bh_camera_preprocess_tensor(buf, sz, W, H, BH_IMAGE_FMT_RGB888, W*3, &p, out3, outsz3) == BH_CAMERA_OK);
    printf("camera tensor tests: PASS\n");
    free(buf); free(out); free(out2); free(out3);
    return 0;
}