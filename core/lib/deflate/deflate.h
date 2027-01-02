/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_DEFLATE_H
#define BHARAT_DEFLATE_H

#include <stddef.h>
#include <stdint.h>
#include "image.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Deterministic default limits. Override at compile time for small profiles. */
#ifndef BH_DEFLATE_DEFAULT_MAX_WORK
#define BH_DEFLATE_DEFAULT_MAX_WORK (64u * 1024u * 1024u)
#endif

/* Caller-owned decoder workspace. No global mutable state is used. */
typedef struct {
    uint16_t count[16];
    uint16_t symbol[288];
} bh_deflate_huff_t;

typedef struct {
    bh_deflate_huff_t lit;
    bh_deflate_huff_t dist;
    bh_deflate_huff_t cl;
    uint8_t lit_lengths[288];
    uint8_t dist_lengths[32];
    uint8_t combined[320];
    uint8_t cl_lengths[19];
} bh_deflate_workspace_t;

/* Resource limits for one decompression call.
   A zero field selects the deterministic default. */
typedef struct {
    uint64_t max_output_bytes; /* 0: use caller dst_cap */
    uint64_t max_work;         /* 0: BH_DEFLATE_DEFAULT_MAX_WORK */
    uint32_t window_size;      /* 0: BH_DEFLATE_WINDOW_SIZE (max 32768) */
} bh_deflate_limits_t;

/* Exact result of one decompression call. */
typedef struct {
    size_t out_size;       /* bytes written to dst */
    size_t in_consumed;    /* bytes of input consumed (rounded up to byte) */
    uint64_t work_done;    /* deterministic work units used */
} bh_deflate_result_t;

/* Bounded byte source for streaming decompression. Returns 1..len bytes, or 0 at end. */
typedef size_t (*bh_deflate_read_fn)(void *ctx, uint8_t *dst, size_t len);

/* Raw DEFLATE (RFC 1951), in-memory input. */
bh_image_status_t bh_deflate_inflate_raw(const uint8_t *src, size_t src_size,
                                         uint8_t *dst, size_t dst_cap,
                                         const bh_deflate_limits_t *limits,
                                         bh_deflate_workspace_t *ws,
                                         bh_deflate_result_t *res);

/* Raw DEFLATE with a bounded streaming input callback. */
bh_image_status_t bh_deflate_inflate_raw_cb(bh_deflate_read_fn read, void *ctx,
                                            uint8_t *dst, size_t dst_cap,
                                            const bh_deflate_limits_t *limits,
                                            bh_deflate_workspace_t *ws,
                                            bh_deflate_result_t *res);

/* Zlib-wrapped DEFLATE (RFC 1950), in-memory input. */
bh_image_status_t bh_deflate_inflate_zlib_ex(const uint8_t *src, size_t src_size,
                                             uint8_t *dst, size_t dst_cap,
                                             const bh_deflate_limits_t *limits,
                                             bh_deflate_workspace_t *ws,
                                             bh_deflate_result_t *res);

/* Returns the exact byte size of a workspace. */
size_t bh_deflate_workspace_size(void);

/* Backward-compatible helpers (use a stack workspace of fixed size). */
bh_image_status_t bh_deflate_inflate_zlib(const uint8_t *src, size_t src_size,
                                         uint8_t *dst, size_t dst_cap,
                                         size_t *dst_size);

bh_image_status_t bh_deflate_inflate_zlib_segments(const uint8_t **segs, const size_t *lens, int nseg,
                                                  uint8_t *dst, size_t dst_cap, size_t *dst_size);

bh_image_status_t bh_deflate_decompress(const uint8_t *src, size_t src_size,
                                        uint8_t *dst, size_t dst_cap,
                                        size_t *dst_size);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_DEFLATE_H */
