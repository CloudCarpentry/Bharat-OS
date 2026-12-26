/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_UI_IMAGE_H
#define BHARAT_UI_IMAGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BH_UI_IMAGE_MONO1 = 1,    /* 1 bit per pixel, 1 is ink; the leftmost pixel is the highest bit */
    BH_UI_IMAGE_RGB565 = 2,   /* little endian, no transparency */
    BH_UI_IMAGE_XRGB8888 = 3, /* little endian, no transparency */
} bh_ui_image_format_t;

/* Artwork that tools/assets/compile_assets.py makes at build time. It is constant and needs no heap. */
typedef struct {
    bh_ui_image_format_t format;
    uint16_t width;
    uint16_t height;
    uint32_t stride_bytes;
    uint32_t size_bytes;
    const uint8_t *pixels; /* aligned to 4 bytes */
} bh_ui_image_t;

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_UI_IMAGE_H */
