#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "camera.h"

int main(void) {
    uint32_t W=64, H=48;
    size_t sz = W*H*3;
    uint8_t *buf = calloc(1, sz);
    bh_camera_frame_t frame;
    assert(bh_camera_generate_synthetic_frame(W, H, BH_CAMERA_PIXFMT_RGB888, 1, 100, buf, sz, &frame) == BH_CAMERA_OK);
    assert(frame.width == W && frame.height == H);
    assert(bh_camera_frame_validate(&frame, buf, sz) == BH_CAMERA_OK);
    /* malformed: bad stride */
    bh_camera_frame_t bad = frame;
    bad.plane_stride[0] = 1;
    assert(bh_camera_frame_validate(&bad, buf, sz) != BH_CAMERA_OK);
    /* malformed: buffer too small */
    assert(bh_camera_frame_validate(&frame, buf, sz-1) != BH_CAMERA_OK);
    printf("camera frame tests: PASS\n");
    free(buf);
    return 0;
}