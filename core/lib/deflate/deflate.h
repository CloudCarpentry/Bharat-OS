/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_DEFLATE_H
#define BHARAT_DEFLATE_H

#include <stddef.h>
#include <stdint.h>
#include "image.h"

/* Reusable zlib/DEFLATE decompression helpers. */
bh_image_status_t bh_deflate_inflate_zlib(const uint8_t *src, size_t src_size,
                                         uint8_t *dst, size_t dst_cap,
                                         size_t *dst_size);

bh_image_status_t bh_deflate_inflate_zlib_segments(const uint8_t **segs, const size_t *lens, int nseg,
                                                  uint8_t *dst, size_t dst_cap, size_t *dst_size);

bh_image_status_t bh_deflate_decompress(const uint8_t *src, size_t src_size,
                                        uint8_t *dst, size_t dst_cap,
                                        size_t *dst_size);

#endif /* BHARAT_DEFLATE_H */