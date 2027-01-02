/* SPDX-License-Identifier: MIT */
/* PNG encode/decode regression check for the rewritten DEFLATE engine. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "image.h"

typedef struct {
    unsigned char *buf;
    size_t len;
    size_t cap;
} mem_writer_t;

static size_t writer_cb(void *ctx, const void *src, size_t len) {
    mem_writer_t *w = (mem_writer_t *)ctx;
    if (w->len + len > w->cap) return 0;
    memcpy(w->buf + w->len, src, len);
    w->len += len;
    return len;
}

int main(void) {
    const uint32_t w = 8, h = 8;
    size_t pixels_size = 0;
    if (bh_image_required_bytes(w, h, BH_IMAGE_FMT_RGB888, &pixels_size) != BH_IMAGE_OK) return 1;
    unsigned char *pixels = (unsigned char *)malloc(pixels_size);
    unsigned char *decoded = (unsigned char *)malloc(pixels_size);
    if (!pixels || !decoded) return 1;
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            size_t o = ((size_t)y * w + x) * 3u;
            pixels[o] = (unsigned char)(x * 30);
            pixels[o + 1] = (unsigned char)(y * 30);
            pixels[o + 2] = (unsigned char)((x + y) * 15);
        }
    }
    unsigned char png[4096];
    mem_writer_t wr;
    wr.buf = png;
    wr.len = 0;
    wr.cap = sizeof(png);
    if (bh_image_encode_png(pixels, pixels_size, w, h, BH_IMAGE_FMT_RGB888,
                            w * 3, writer_cb, &wr) != BH_IMAGE_OK) {
        fprintf(stderr, "PNG encode failed\n");
        return 1;
    }
    bh_image_desc_t desc;
    if (bh_image_identify(png, wr.len, &desc) != BH_IMAGE_OK ||
        desc.width != w || desc.height != h || desc.format != BH_IMAGE_FMT_RGB888) {
        fprintf(stderr, "PNG identify failed\n");
        return 1;
    }
    if (bh_image_decode(png, wr.len, BH_IMAGE_FMT_RGB888, decoded, pixels_size, &desc) != BH_IMAGE_OK) {
        fprintf(stderr, "PNG decode failed\n");
        return 1;
    }
    if (memcmp(pixels, decoded, pixels_size) != 0) {
        fprintf(stderr, "PNG round trip mismatch\n");
        return 1;
    }
    printf("PNG encode/decode round trip PASSED (%zu bytes)\n", wr.len);
    free(pixels);
    free(decoded);
    return 0;
}
