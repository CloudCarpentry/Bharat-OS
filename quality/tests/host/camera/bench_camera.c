#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "camera.h"

static double now_ms(void){ struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts); return ts.tv_sec*1000.0+ts.tv_nsec/1e6; }

int main(int argc,char**argv){
    uint32_t W = argc>1? (uint32_t)atoi(argv[1]) : 640;
    uint32_t H = argc>2? (uint32_t)atoi(argv[2]) : 480;
    size_t sz = (size_t)W*H*3;
    uint8_t *buf = malloc(sz);
    bh_camera_frame_t frame;
    bh_camera_generate_synthetic_frame(W,H,BH_CAMERA_PIXFMT_RGB888,1,1, buf, sz, &frame);
    size_t outsz = (size_t)W*H*3;
    uint8_t *out = malloc(outsz);
    int iters=10;
    double t0=now_ms();
    for(int i=0;i<iters;i++) bh_camera_convert_frame(&frame, buf, sz, BH_CAMERA_PIXFMT_RGB888, NULL, out, outsz, W*3);
    double t1=now_ms();
    printf("camera bench %ux%u convert %.2f ms/frame\n", W, H, (t1-t0)/iters);
    free(buf); free(out);
    return 0;
}