/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_JPEG_H
#define BHARAT_JPEG_H

#include <stddef.h>
#include <stdint.h>

#include "image.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Baseline JPEG limits. Override at compile time for constrained profiles. */
#ifndef BH_JPEG_MAX_COMPONENTS
#define BH_JPEG_MAX_COMPONENTS 3u
#endif
#ifndef BH_JPEG_MAX_DIMENSION
#define BH_JPEG_MAX_DIMENSION BH_IMAGE_MAX_DIMENSION
#endif
#ifndef BH_JPEG_MAX_PIXELS
#define BH_JPEG_MAX_PIXELS BH_IMAGE_MAX_PIXELS
#endif
#ifndef BH_JPEG_MAX_DECODED_BYTES
#define BH_JPEG_MAX_DECODED_BYTES BH_IMAGE_MAX_DECODED_BYTES
#endif
#ifndef BH_JPEG_MAX_MCUS
#define BH_JPEG_MAX_MCUS 4194304u
#endif
typedef enum {
    BH_JPEG_CHROMA_NEAREST = 0,
    BH_JPEG_CHROMA_BILINEAR = 1
} bh_jpeg_chroma_t;

/* Decoder policy. Zero fields select the compile-time defaults. */
typedef struct {
    uint32_t max_width;
    uint32_t max_height;
    uint64_t max_pixels;
    uint64_t max_decoded_bytes;
    uint32_t max_mcus;
    bh_jpeg_chroma_t chroma_upsampling;
} bh_jpeg_options_t;

/* Caller-owned scratch space. The decoder keeps no heap and no global state.
   Ask bh_jpeg_workspace_size() for the required byte count for a frame. The
   workspace must be aligned for uint64_t. */
size_t bh_jpeg_workspace_size(uint32_t width, uint32_t height);

/* Reusable fixed-point YCbCr-to-RGB conversion (BT.601 full range). */
void bh_jpeg_ycbcr_to_rgb(uint8_t y, uint8_t cb, uint8_t cr,
                          uint8_t *out_r, uint8_t *out_g, uint8_t *out_b);

/* Convert one row of YCbCr samples to interleaved RGB888. */
void bh_jpeg_ycbcr_row_to_rgb(const uint8_t *y, const uint8_t *cb,
                              const uint8_t *cr, uint32_t count,
                              uint8_t *out_rgb);

/* Read baseline JPEG headers without decoding scan data. */
bh_image_status_t bh_jpeg_identify(const uint8_t *data, size_t size,
                                   const bh_jpeg_options_t *options,
                                   bh_image_desc_t *out_desc);

/* Decode a baseline sequential 8-bit JPEG into caller-owned pixels and
   workspace. No dynamic allocation is performed. */
bh_image_status_t bh_jpeg_decode(const uint8_t *data, size_t size,
                                 bh_image_pixel_format_t requested_format,
                                 void *out_pixels, size_t out_size,
                                 void *workspace, size_t workspace_size,
                                 const bh_jpeg_options_t *options,
                                 bh_image_desc_t *out_desc);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_JPEG_H */
