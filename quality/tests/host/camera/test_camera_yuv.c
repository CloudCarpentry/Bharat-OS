#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "camera.h"

int main(void) {
    uint32_t W=16, H=16;
    /* NV12 synthetic */
    size_t sz = W*H + W*(H/2);
    uint8_t *buf = calloc(1, sz);
    bh_camera_frame_t frame;
    assert(bh_camera_generate_synthetic_frame(W, H, BH_CAMERA_PIXFMT_NV12, 2, 200, buf, sz, &frame) == BH_CAMERA_OK);
    size_t outsz = W*H*3;
    uint8_t *out = calloc(1, outsz);
    assert(bh_camera_convert_frame(&frame, buf, sz, BH_CAMERA_PIXFMT_RGB888, &BH_CAMERA_COLOR_MATRIX_BT601_FULL, out, outsz, W*3) == BH_CAMERA_OK);
    /* non-zero */
    int nz=0; for (size_t i=0;i<outsz;i++) if (out[i]){nz=1;break;}
    assert(nz);
    /* YUYV */
    size_t sz2 = W*H*2;
    uint8_t *buf2 = calloc(1, sz2);
    bh_camera_frame_t f2;
    assert(bh_camera_generate_synthetic_frame(W, H, BH_CAMERA_PIXFMT_YUYV, 3, 300, buf2, sz2, &f2) == BH_CAMERA_OK);
    uint8_t *out2 = calloc(1, outsz);
    assert(bh_camera_convert_frame(&f2, buf2, sz2, BH_CAMERA_PIXFMT_GRAY8, NULL, out2, outsz, W) == BH_CAMERA_OK);
    printf("camera yuv tests: PASS\n");
    free(buf); free(out); free(buf2); free(out2);
    return 0;
}