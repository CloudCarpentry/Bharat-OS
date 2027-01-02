/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_IMAGE_H
#define BHARAT_IMAGE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Profile-tunable bounds. Override at compile time for MPU/MMU-Lite builds. */
#ifndef BH_IMAGE_MAX_DIMENSION
#define BH_IMAGE_MAX_DIMENSION 8192u
#endif
#ifndef BH_IMAGE_MAX_PIXELS
#define BH_IMAGE_MAX_PIXELS (32u * 1024u * 1024u)
#endif
#ifndef BH_IMAGE_MAX_DECODED_BYTES
#define BH_IMAGE_MAX_DECODED_BYTES (64u * 1024u * 1024u)
#endif

/* Media feature toggles. */
#ifndef BH_IMAGE_ENABLE_PNG
#define BH_IMAGE_ENABLE_PNG 1
#endif
#ifndef BH_IMAGE_ENABLE_PNG_DECODE
#define BH_IMAGE_ENABLE_PNG_DECODE BH_IMAGE_ENABLE_PNG
#endif
#ifndef BH_IMAGE_ENABLE_PNG_ENCODE
#define BH_IMAGE_ENABLE_PNG_ENCODE BH_IMAGE_ENABLE_PNG
#endif
#ifndef BH_IMAGE_ENABLE_DEFLATE
#define BH_IMAGE_ENABLE_DEFLATE 1
#endif
#ifndef BH_IMAGE_ENABLE_JPEG
#define BH_IMAGE_ENABLE_JPEG 1
#endif
#ifndef BH_DEFLATE_WINDOW_BITS
#define BH_DEFLATE_WINDOW_BITS 15
#endif
#ifndef BH_DEFLATE_WINDOW_SIZE
#define BH_DEFLATE_WINDOW_SIZE (1u << BH_DEFLATE_WINDOW_BITS)
#endif

typedef enum {
    BH_IMAGE_OK = 0,
    BH_IMAGE_ERR_INVALID_ARGUMENT = -1,
    BH_IMAGE_ERR_UNSUPPORTED_FORMAT = -2,
    BH_IMAGE_ERR_TRUNCATED = -3,
    BH_IMAGE_ERR_MALFORMED = -4,
    BH_IMAGE_ERR_DIMENSIONS = -5,
    BH_IMAGE_ERR_OVERFLOW = -6,
    BH_IMAGE_ERR_BUFFER_TOO_SMALL = -7,
    BH_IMAGE_ERR_BUDGET_EXCEEDED = -8,
    BH_IMAGE_ERR_UNSUPPORTED_OPERATION = -9,
    BH_IMAGE_ERR_OVERLAP = -10
} bh_image_status_t;

typedef enum {
    BH_IMAGE_FMT_UNKNOWN = 0,
    BH_IMAGE_FMT_RGB888,
    BH_IMAGE_FMT_XRGB8888,
    BH_IMAGE_FMT_ARGB8888,
    BH_IMAGE_FMT_RGBA8888,
    BH_IMAGE_FMT_RGB565,
    BH_IMAGE_FMT_GRAY8
} bh_image_pixel_format_t;

typedef struct {
    uint32_t width;
    uint32_t height;
    bh_image_pixel_format_t format;
} bh_image_desc_t;

typedef size_t (*bh_image_read_fn)(void *ctx, void *dst, size_t len);
typedef struct {
    bh_image_read_fn read;
    void *ctx;
} bh_image_reader_t;

typedef size_t (*bh_image_write_fn)(void *ctx, const void *src, size_t len);
typedef struct {
    bh_image_write_fn write;
    void *ctx;
} bh_image_writer_t;

/* Pixel geometry. */
uint32_t bh_image_format_bytes_per_pixel(bh_image_pixel_format_t format);
uint32_t bh_image_format_bits_per_pixel(bh_image_pixel_format_t format);
const char *bh_image_status_string(bh_image_status_t status);

/* Checked size calculations. Returns BH_IMAGE_OK and writes *out_size on success. */
bh_image_status_t bh_image_required_bytes(uint32_t width, uint32_t height,
                                          bh_image_pixel_format_t format,
                                          size_t *out_size);

/* Stride validation helpers. */
bh_image_status_t bh_image_validate_stride(uint32_t width,
                                           bh_image_pixel_format_t format,
                                           size_t stride);
bh_image_status_t bh_image_validate_buffer(uint32_t width, uint32_t height,
                                          bh_image_pixel_format_t format,
                                          size_t stride, size_t buffer_size);

/* Image identification (header-based). */
bh_image_status_t bh_image_identify(const void *data, size_t size,
                                   bh_image_desc_t *out_desc);
bh_image_status_t bh_image_identify_reader(bh_image_reader_t *reader,
                                          void *input_buf, size_t input_capacity,
                                          size_t *input_size, bh_image_desc_t *out_desc);

/* Decoding into a caller-owned output buffer. requested_format may be
   BH_IMAGE_FMT_UNKNOWN to use the source native format. */
bh_image_status_t bh_image_decode(const void *data, size_t size,
                                 bh_image_pixel_format_t requested_format,
                                 void *out_pixels, size_t out_size,
                                 bh_image_desc_t *out_desc);
bh_image_status_t bh_image_decode_reader(bh_image_reader_t *reader,
                                        void *input_buf, size_t input_capacity,
                                        bh_image_pixel_format_t requested_format,
                                        void *out_pixels, size_t out_size,
                                        bh_image_desc_t *out_desc);

/* PNG encoding (minimal, stored DEFLATE blocks). */
bh_image_status_t bh_image_encode_png(const void *pixels, size_t src_buffer_size,
                                     uint32_t width, uint32_t height,
                                     bh_image_pixel_format_t format, size_t stride,
                                     bh_image_write_fn writer, void *writer_ctx);
bh_image_status_t bh_png_encode(const void *pixels, size_t src_buffer_size,
                               uint32_t width, uint32_t height,
                               bh_image_pixel_format_t format, size_t stride,
                               bh_image_write_fn writer, void *writer_ctx);

/* DEFLATE (zlib stream) decompression. */
bh_image_status_t bh_deflate_inflate_zlib(const uint8_t *src, size_t src_size,
                                         uint8_t *dst, size_t dst_cap,
                                         size_t *dst_size);
bh_image_status_t bh_deflate_decompress(const uint8_t *src, size_t src_size,
                                        uint8_t *dst, size_t dst_cap,
                                        size_t *dst_size);

/* Pixel conversion. src and dst buffers must not overlap. */
bh_image_status_t bh_image_convert(const void *src, size_t src_buffer_size,
                                  uint32_t width, uint32_t height,
                                  bh_image_pixel_format_t src_format, size_t src_stride,
                                  void *dst, size_t dst_buffer_size,
                                  bh_image_pixel_format_t dst_format, size_t dst_stride);

/* Transform primitives. src and dst pixel buffers must not overlap. */
bh_image_status_t bh_image_crop(const void *src, size_t src_buffer_size,
                               uint32_t src_width, uint32_t src_height,
                               bh_image_pixel_format_t format, size_t src_stride,
                               uint32_t x, uint32_t y, uint32_t crop_width, uint32_t crop_height,
                               void *dst, size_t dst_buffer_size, size_t dst_stride);

bh_image_status_t bh_image_flip_horizontal(const void *src, size_t src_buffer_size,
                                          uint32_t width, uint32_t height,
                                          bh_image_pixel_format_t format, size_t src_stride,
                                          void *dst, size_t dst_buffer_size, size_t dst_stride);

bh_image_status_t bh_image_flip_vertical(const void *src, size_t src_buffer_size,
                                        uint32_t width, uint32_t height,
                                        bh_image_pixel_format_t format, size_t src_stride,
                                        void *dst, size_t dst_buffer_size, size_t dst_stride);

bh_image_status_t bh_image_rotate_90(const void *src, size_t src_buffer_size,
                                    uint32_t width, uint32_t height,
                                    bh_image_pixel_format_t format, size_t src_stride,
                                    void *dst, size_t dst_buffer_size, size_t dst_stride);

bh_image_status_t bh_image_rotate_180(const void *src, size_t src_buffer_size,
                                     uint32_t width, uint32_t height,
                                     bh_image_pixel_format_t format, size_t src_stride,
                                     void *dst, size_t dst_buffer_size, size_t dst_stride);

bh_image_status_t bh_image_rotate_270(const void *src, size_t src_buffer_size,
                                     uint32_t width, uint32_t height,
                                     bh_image_pixel_format_t format, size_t src_stride,
                                     void *dst, size_t dst_buffer_size, size_t dst_stride);

bh_image_status_t bh_image_resize_nearest(const void *src, size_t src_buffer_size,
                                         uint32_t src_width, uint32_t src_height,
                                         bh_image_pixel_format_t format, size_t src_stride,
                                         uint32_t dst_width, uint32_t dst_height,
                                         void *dst, size_t dst_buffer_size, size_t dst_stride);

bh_image_status_t bh_image_resize_bilinear(const void *src, size_t src_buffer_size,
                                          uint32_t src_width, uint32_t src_height,
                                          bh_image_pixel_format_t format, size_t src_stride,
                                          uint32_t dst_width, uint32_t dst_height,
                                          void *dst, size_t dst_buffer_size, size_t dst_stride);

bh_image_status_t bh_image_to_grayscale(const void *src, size_t src_buffer_size,
                                       uint32_t width, uint32_t height,
                                       bh_image_pixel_format_t src_format, size_t src_stride,
                                       void *dst, size_t dst_buffer_size, size_t dst_stride);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_IMAGE_H */
