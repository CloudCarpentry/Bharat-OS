/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_CAMERA_FRAME_H
#define BHARAT_CAMERA_FRAME_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include "image.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Status codes (reuse image status range). */
typedef enum {
    BH_CAMERA_OK = 0,
    BH_CAMERA_ERR_INVALID_ARGUMENT = -1,
    BH_CAMERA_ERR_UNSUPPORTED_FORMAT = -2,
    BH_CAMERA_ERR_TRUNCATED = -3,
    BH_CAMERA_ERR_MALFORMED = -4,
    BH_CAMERA_ERR_DIMENSIONS = -5,
    BH_CAMERA_ERR_OVERFLOW = -6,
    BH_CAMERA_ERR_BUFFER_TOO_SMALL = -7,
    BH_CAMERA_ERR_BUSY = -8,
    BH_CAMERA_ERR_NO_DATA = -9,
    BH_CAMERA_ERR_STALE_FRAME = -10,
    BH_CAMERA_ERR_OVERLAP = -11
} bh_camera_status_t;

/* Pixel formats for camera frames. */
typedef enum {
    BH_CAMERA_PIXFMT_UNKNOWN = 0,
    BH_CAMERA_PIXFMT_NV12,
    BH_CAMERA_PIXFMT_NV21,
    BH_CAMERA_PIXFMT_YUYV,
    BH_CAMERA_PIXFMT_UYVY,
    BH_CAMERA_PIXFMT_I420,
    BH_CAMERA_PIXFMT_RGB888,
    BH_CAMERA_PIXFMT_RGB565,
    BH_CAMERA_PIXFMT_RGBA8888,
    BH_CAMERA_PIXFMT_GRAY8
} bh_camera_pixel_format_t;

#define BH_CAMERA_MAX_PLANES 4u

typedef enum {
    BH_CAMERA_TS_DOMAIN_MONOTONIC = 0,
    BH_CAMERA_TS_DOMAIN_WALL = 1,
    BH_CAMERA_TS_DOMAIN_SENSOR = 2
} bh_camera_timestamp_domain_t;

typedef enum {
    BH_CAMERA_ORIENT_0 = 0,
    BH_CAMERA_ORIENT_90 = 1,
    BH_CAMERA_ORIENT_180 = 2,
    BH_CAMERA_ORIENT_270 = 3
} bh_camera_orientation_t;

/* Camera frame metadata. */
typedef struct {
    uint32_t width;
    uint32_t height;
    bh_camera_pixel_format_t format;
    uint32_t num_planes;
    size_t plane_offset[BH_CAMERA_MAX_PLANES];
    size_t plane_stride[BH_CAMERA_MAX_PLANES];
    size_t plane_length[BH_CAMERA_MAX_PLANES];
    size_t buffer_size;
    uint64_t sequence;
    uint64_t capture_timestamp;
    bh_camera_timestamp_domain_t timestamp_domain;
    bh_camera_orientation_t orientation;
} bh_camera_frame_t;

/* Color conversion matrix (fixed-point Q12). */
typedef struct {
    int32_t m[3][3];   /* [out channel][in channel] roughly: R,G,B from Y,U,V */
    int32_t y_offset;  /* 0 (full) or 16 (limited) */
    int32_t uv_offset; /* 128 */
} bh_camera_color_matrix_t;

/* Default matrices. */
extern const bh_camera_color_matrix_t BH_CAMERA_COLOR_MATRIX_BT601_FULL;
extern const bh_camera_color_matrix_t BH_CAMERA_COLOR_MATRIX_BT601_LIMITED;
extern const bh_camera_color_matrix_t BH_CAMERA_COLOR_MATRIX_BT709_FULL;
extern const bh_camera_color_matrix_t BH_CAMERA_COLOR_MATRIX_BT709_LIMITED;

/* AI tensor preprocessing parameters. */
typedef enum {
    BH_CAMERA_TENSOR_HWC = 0,
    BH_CAMERA_TENSOR_CHW = 1
} bh_camera_tensor_layout_t;

typedef enum {
    BH_CAMERA_TENSOR_RGB = 0,
    BH_CAMERA_TENSOR_BGR = 1
} bh_camera_channel_order_t;

typedef enum {
    BH_CAMERA_TENSOR_UINT8 = 0,
    BH_CAMERA_TENSOR_INT8 = 1,
    BH_CAMERA_TENSOR_FLOAT32 = 2
} bh_camera_tensor_dtype_t;

typedef struct {
    uint32_t width;
    uint32_t height;
    bh_camera_tensor_layout_t layout;
    bh_camera_channel_order_t channel_order;
    bh_camera_tensor_dtype_t dtype;
    float scale;       /* applied to normalized [0,1] value for float; for quantized: round(val*scale)+zp */
    int32_t zero_point;
    bool use_mean_std; /* if true, subtract mean and divide by std (float only) */
    float mean[3];
    float std[3];
} bh_camera_tensor_params_t;

/* Frame queue. */
typedef struct {
    bh_camera_frame_t frame;
    const void *buffer;
    size_t buffer_size;
    uint32_t in_use;
} bh_camera_queue_slot_t;

typedef struct {
    bh_camera_queue_slot_t *slots;
    size_t capacity;
    size_t count;
    size_t head;
    size_t tail;
    uint64_t last_sequence;
    bool has_last_sequence;
    size_t dropped_count;
    size_t stale_rejected_count;
    bool latest_frame_policy;
    bool sequence_tracking;
} bh_camera_frame_queue_t;

/* ---- Frame validation ---- */
bh_camera_status_t bh_camera_frame_validate(const bh_camera_frame_t *frame,
                                           const void *buffer, size_t buffer_size);

/* ---- Synthetic frame generation ---- */
bh_camera_status_t bh_camera_generate_synthetic_frame(uint32_t width, uint32_t height,
                                                    bh_camera_pixel_format_t format,
                                                    uint64_t sequence, uint64_t timestamp,
                                                    void *buffer, size_t buffer_size,
                                                    bh_camera_frame_t *out_frame);

/* ---- YUV conversion ---- */
/* Convert a validated camera frame (YUV input) into an image-format output buffer. */
bh_camera_status_t bh_camera_convert_frame(const bh_camera_frame_t *frame,
                                          const void *buffer, size_t buffer_size,
                                          bh_camera_pixel_format_t output_format,
                                          const bh_camera_color_matrix_t *matrix,
                                          void *out_pixels, size_t out_size,
                                          size_t out_stride);

/* Convert raw YUV buffer given explicit params (no frame metadata). */
bh_camera_status_t bh_camera_yuv_to_rgb(const void *src, size_t src_size,
                                        uint32_t width, uint32_t height,
                                        bh_camera_pixel_format_t src_format,
                                        size_t src_stride0, size_t src_stride1,
                                        bh_camera_pixel_format_t dst_format,
                                        const bh_camera_color_matrix_t *matrix,
                                        void *dst, size_t dst_size, size_t dst_stride);

/* ---- Frame transforms (reuse image mechanisms) ---- */
bh_camera_status_t bh_camera_crop(const void *src, size_t src_size,
                                  uint32_t src_width, uint32_t src_height,
                                  bh_image_pixel_format_t format, size_t src_stride,
                                  uint32_t x, uint32_t y, uint32_t crop_w, uint32_t crop_h,
                                  void *dst, size_t dst_size, size_t dst_stride);

bh_camera_status_t bh_camera_resize(const void *src, size_t src_size,
                                    uint32_t src_width, uint32_t src_height,
                                    bh_image_pixel_format_t format, size_t src_stride,
                                    uint32_t dst_width, uint32_t dst_height,
                                    void *dst, size_t dst_size, size_t dst_stride,
                                    bool bilinear);

bh_camera_status_t bh_camera_flip_horizontal(const void *src, size_t src_size,
                                            uint32_t width, uint32_t height,
                                            bh_image_pixel_format_t format, size_t src_stride,
                                            void *dst, size_t dst_size, size_t dst_stride);

bh_camera_status_t bh_camera_flip_vertical(const void *src, size_t src_size,
                                          uint32_t width, uint32_t height,
                                          bh_image_pixel_format_t format, size_t src_stride,
                                          void *dst, size_t dst_size, size_t dst_stride);

bh_camera_status_t bh_camera_rotate_90(const void *src, size_t src_size,
                                      uint32_t width, uint32_t height,
                                      bh_image_pixel_format_t format, size_t src_stride,
                                      void *dst, size_t dst_size, size_t dst_stride);

bh_camera_status_t bh_camera_to_grayscale(const void *src, size_t src_size,
                                         uint32_t width, uint32_t height,
                                         bh_image_pixel_format_t src_format, size_t src_stride,
                                         void *dst, size_t dst_size, size_t dst_stride);

/* Letterbox: scale to fit within dst preserving aspect, pad with color. */
bh_camera_status_t bh_camera_letterbox(const void *src, size_t src_size,
                                      uint32_t src_width, uint32_t src_height,
                                      bh_image_pixel_format_t format, size_t src_stride,
                                      uint32_t dst_width, uint32_t dst_height,
                                      void *dst, size_t dst_size, size_t dst_stride,
                                      uint32_t pad_color_argb);

/* Region of interest extraction (alias to crop). */
bh_camera_status_t bh_camera_extract_roi(const void *src, size_t src_size,
                                        uint32_t src_width, uint32_t src_height,
                                        bh_image_pixel_format_t format, size_t src_stride,
                                        uint32_t x, uint32_t y, uint32_t roi_w, uint32_t roi_h,
                                        void *dst, size_t dst_size, size_t dst_stride);

/* ---- AI tensor preprocessing ---- */
bh_camera_status_t bh_camera_preprocess_tensor(const void *src_pixels, size_t src_size,
                                              uint32_t src_width, uint32_t src_height,
                                              bh_image_pixel_format_t src_format, size_t src_stride,
                                              const bh_camera_tensor_params_t *params,
                                              void *out_tensor, size_t out_size);

/* ---- Frame queue ---- */
bh_camera_status_t bh_camera_frame_queue_init(bh_camera_frame_queue_t *q,
                                             bh_camera_queue_slot_t *slots, size_t capacity,
                                             bool latest_frame_policy, bool sequence_tracking);

bh_camera_status_t bh_camera_frame_queue_enqueue(bh_camera_frame_queue_t *q,
                                                const bh_camera_frame_t *frame,
                                                const void *buffer, size_t buffer_size);

bh_camera_status_t bh_camera_frame_queue_dequeue(bh_camera_frame_queue_t *q,
                                                bh_camera_frame_t *out_frame,
                                                const void **out_buffer, size_t *out_buffer_size);

bh_camera_status_t bh_camera_frame_queue_release(bh_camera_frame_queue_t *q,
                                                const void *buffer);

size_t bh_camera_frame_queue_count(const bh_camera_frame_queue_t *q);
size_t bh_camera_frame_queue_dropped(const bh_camera_frame_queue_t *q);
size_t bh_camera_frame_queue_stale_rejected(const bh_camera_frame_queue_t *q);

/* Convert camera pixel format to image pixel format (for RGB outputs). */
bh_image_pixel_format_t bh_camera_to_image_format(bh_camera_pixel_format_t fmt);

const char *bh_camera_status_string(bh_camera_status_t status);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_CAMERA_FRAME_H */