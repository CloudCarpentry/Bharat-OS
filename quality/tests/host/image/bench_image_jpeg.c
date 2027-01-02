/* SPDX-License-Identifier: MIT */
/* Host benchmark for the baseline JPEG decoder. Not a pass/fail test. */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "image.h"
#include "jpeg.h"

static unsigned char *read_file(const char *path, size_t *out_size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz <= 0) { fclose(f); return NULL; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    unsigned char *buf = (unsigned char *)malloc((size_t)sz);
    if (!buf) { fclose(f); return NULL; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf); fclose(f); return NULL;
    }
    fclose(f);
    *out_size = (size_t)sz;
    return buf;
}

int main(void) {
    size_t jpg_size = 0;
    unsigned char *jpg = read_file("quality/tests/fixtures/image/jpeg_bench_128x128.jpg",
                                   &jpg_size);
    if (!jpg) return 1;
    bh_image_desc_t desc;
    if (bh_image_identify(jpg, jpg_size, &desc) != BH_IMAGE_OK) return 1;
    size_t out_size = 0;
    if (bh_image_required_bytes(desc.width, desc.height, BH_IMAGE_FMT_RGB888,
                                &out_size) != BH_IMAGE_OK) return 1;
    unsigned char *out = (unsigned char *)malloc(out_size);
    size_t ws_size = bh_jpeg_workspace_size(desc.width, desc.height);
    uint64_t *ws_raw = (uint64_t *)malloc(ws_size + 8u);
    if (!out || !ws_raw) return 1;
    unsigned char *ws = (unsigned char *)ws_raw;

    const int iterations = 300;
    clock_t start = clock();
    for (int i = 0; i < iterations; ++i) {
        if (bh_jpeg_decode(jpg, jpg_size, BH_IMAGE_FMT_RGB888, out, out_size,
                           ws, ws_size, NULL, &desc) != BH_IMAGE_OK) {
            fprintf(stderr, "decode failed\n");
            return 1;
        }
    }
    clock_t end = clock();
    double seconds = (double)(end - start) / (double)CLOCKS_PER_SEC;
    double megapixels = (double)desc.width * (double)desc.height *
                        (double)iterations / 1000000.0;
    unsigned mcu_cols = (desc.width + 15u) / 16u;
    unsigned mcu_rows = (desc.height + 15u) / 16u;
    unsigned mcus = mcu_cols * mcu_rows;
    printf("fixture: %ux%u RGB888, %d iterations\n", desc.width, desc.height, iterations);
    printf("elapsed: %.4f s\n", seconds);
    printf("throughput: %.2f MP/s\n", seconds > 0.0 ? megapixels / seconds : 0.0);
    printf("peak temporary memory (workspace): %zu bytes\n", ws_size);
    printf("MCUs per frame (4:2:0 16x16): %u\n", mcus);
    printf("decoded MCU sample bytes (4:2:0): 384\n");
    printf("workspace per MCU (frame-wide): %.1f bytes\n",
           mcus ? (double)ws_size / (double)mcus : 0.0);
    free(ws_raw);
    free(out);
    free(jpg);
    return 0;
}
