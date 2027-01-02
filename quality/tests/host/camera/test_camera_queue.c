#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "camera.h"

int main(void) {
    size_t cap=2;
    bh_camera_queue_slot_t slots[2];
    bh_camera_frame_queue_t q;
    assert(bh_camera_frame_queue_init(&q, slots, cap, true, true) == BH_CAMERA_OK);
    uint8_t b1[16], b2[16], b3[16];
    bh_camera_frame_t f1, f2, f3;
    memset(&f1,0,sizeof(f1)); f1.width=4; f1.height=4; f1.format=BH_CAMERA_PIXFMT_GRAY8; f1.num_planes=1; f1.plane_stride[0]=4; f1.plane_length[0]=16; f1.buffer_size=16; f1.sequence=1;
    memset(&f2,0,sizeof(f2)); f2=f1; f2.sequence=2;
    memset(&f3,0,sizeof(f3)); f3=f1; f3.sequence=1; /* stale */
    assert(bh_camera_frame_queue_enqueue(&q, &f1, b1, 16) == BH_CAMERA_OK);
    assert(bh_camera_frame_queue_enqueue(&q, &f2, b2, 16) == BH_CAMERA_OK);
    /* stale rejected */
    assert(bh_camera_frame_queue_enqueue(&q, &f3, b3, 16) == BH_CAMERA_ERR_STALE_FRAME);
    assert(bh_camera_frame_queue_stale_rejected(&q) == 1);
    /* overload with latest policy drops oldest */
    bh_camera_frame_t f4; f4=f1; f4.sequence=3;
    assert(bh_camera_frame_queue_enqueue(&q, &f4, b3, 16) == BH_CAMERA_OK);
    assert(bh_camera_frame_queue_dropped(&q) == 1);
    /* dequeue */
    bh_camera_frame_t out; const void *buf; size_t bsz;
    assert(bh_camera_frame_queue_dequeue(&q, &out, &buf, &bsz) == BH_CAMERA_OK);
    assert(out.sequence == 2);
    printf("camera queue tests: PASS\n");
    return 0;
}