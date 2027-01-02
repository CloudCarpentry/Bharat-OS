/* SPDX-License-Identifier: MIT */
/*
 * Bounded, reentrant DEFLATE/zlib decompressor.
 *
 * Design notes:
 * - No global mutable state. All scratch tables live in a caller-owned
 *   bh_deflate_workspace_t, so independent callers can decode in parallel.
 * - Huffman codes are decoded with canonical (count/symbol) tables. This
 *   avoids 128 KiB flat lookup tables per tree and does not need read-ahead
 *   bits before a table lookup, which fixes premature malformed errors.
 * - The bit reader keeps fewer than 8 bits buffered after every symbol or
 *   header, so byte alignment only discards padding bits of the current byte.
 * - A deterministic work budget and output cap bound CPU and memory use.
 */
#include "deflate.h"

/* ---------- input sources ---------- */

typedef enum {
    SRC_FLAT = 0,
    SRC_SEGMENTS = 1,
    SRC_CALLBACK = 2
} src_mode_t;

#define CB_BUF_SIZE 64

typedef struct {
    src_mode_t mode;

    const uint8_t *in;
    size_t in_size;
    size_t in_pos;

    const uint8_t **segs;
    const size_t *seglens;
    int nseg;
    int segidx;
    size_t segpos;

    bh_deflate_read_fn read_fn;
    void *read_ctx;
    uint8_t cb_buf[CB_BUF_SIZE];
    size_t cb_pos;
    size_t cb_len;

    uint32_t bitbuf;
    unsigned bitcount;
    uint64_t pulled; /* bytes moved into bitbuf */

    uint8_t *out;
    size_t out_cap;
    size_t out_limit;
    size_t out_pos;

    uint64_t work;
    uint64_t max_work;
    uint32_t window_size;
} inflate_state_t;

static int pull_byte(inflate_state_t *s) {
    int b = -1;
    if (s->mode == SRC_FLAT) {
        if (s->in_pos >= s->in_size) return -1;
        b = s->in[s->in_pos++];
    } else if (s->mode == SRC_SEGMENTS) {
        while (s->segidx < s->nseg && s->segpos >= s->seglens[s->segidx]) {
            s->segidx++;
            s->segpos = 0;
        }
        if (s->segidx >= s->nseg) return -1;
        b = s->segs[s->segidx][s->segpos++];
    } else {
        if (s->cb_pos >= s->cb_len) {
            size_t n = s->read_fn(s->read_ctx, s->cb_buf, CB_BUF_SIZE);
            if (n == 0) return -1;
            if (n > CB_BUF_SIZE) return -2;
            s->cb_len = n;
            s->cb_pos = 0;
        }
        b = s->cb_buf[s->cb_pos++];
    }
    s->bitbuf |= (uint32_t)(uint32_t)b << s->bitcount;
    s->bitcount += 8;
    s->pulled++;
    return 0;
}

static int need_bits(inflate_state_t *s, unsigned n) {
    while (s->bitcount < n) {
        int r = pull_byte(s);
        if (r != 0) return r;
    }
    return 0;
}

static uint32_t get_bits(inflate_state_t *s, unsigned n) {
    if (n == 0) return 0;
    uint32_t mask = (n >= 32) ? 0xFFFFFFFFu : ((1u << n) - 1u);
    uint32_t v = s->bitbuf & mask;
    s->bitbuf >>= n;
    s->bitcount -= n;
    return v;
}

static int get_bit(inflate_state_t *s) {
    if (s->bitcount == 0) {
        int r = pull_byte(s);
        if (r != 0) return r; /* -1 EOF, -2 callback error */
    }
    int v = (int)(s->bitbuf & 1u);
    s->bitbuf >>= 1;
    s->bitcount--;
    return v;
}

/* Drop only the padding bits of the current partial byte. */
static void align_to_byte(inflate_state_t *s) {
    unsigned drop = s->bitcount & 7u;
    s->bitbuf >>= drop;
    s->bitcount -= drop;
}

/* Read one byte when byte aligned. */
static int read_aligned_byte(inflate_state_t *s, uint8_t *out) {
    if (s->bitcount >= 8) {
        *out = (uint8_t)(s->bitbuf & 0xFFu);
        s->bitbuf >>= 8;
        s->bitcount -= 8;
        return 0;
    }
    if (s->bitcount != 0) return -3; /* internal invariant violation */
    int r = pull_byte(s);
    if (r != 0) return r;
    *out = (uint8_t)(s->bitbuf & 0xFFu);
    s->bitbuf >>= 8;
    s->bitcount -= 8;
    return 0;
}

/* Bytes consumed so far, counting any byte that was loaded with its padding
   bits still pending. After align_to_byte(), bitcount < 8. */
static size_t consumed_bytes(const inflate_state_t *s) {
    size_t buffered_whole = (size_t)(s->bitcount >> 3);
    return (size_t)(s->pulled - buffered_whole);
}

/* ---------- Huffman ---------- */

static int huff_build(bh_deflate_huff_t *h, const uint8_t *lengths, int n) {
    int i, len;
    for (len = 0; len <= 15; len++) h->count[len] = 0;
    for (i = 0; i < n; i++) {
        if (lengths[i] > 15) return -1;
        h->count[lengths[i]]++;
    }
    if (h->count[0] == n) return 0; /* empty tree: valid only if unused */
    int left = 1;
    for (len = 1; len <= 15; len++) {
        left <<= 1;
        left -= (int)h->count[len];
        if (left < 0) return -1; /* over-subscribed */
    }
    /* left > 0 means incomplete; allowed for distance trees and single codes,
       matching zlib behaviour. Lit tree EOB presence is checked separately. */
    int offs[16];
    offs[0] = 0;
    offs[1] = 0;
    for (len = 1; len < 15; len++) {
        offs[len + 1] = offs[len] + (int)h->count[len];
    }
    for (i = 0; i < n; i++) {
        if (lengths[i] != 0) {
            h->symbol[offs[lengths[i]]++] = (uint16_t)i;
        }
    }
    return 0;
}

/* Returns symbol >= 0, -1 on EOF/truncated, -2 on invalid code, -3 callback error. */
static int huff_decode(inflate_state_t *s, const bh_deflate_huff_t *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++) {
        int b = get_bit(s);
        if (b < 0) return b;
        code |= b;
        int count = (int)h->count[len];
        if (code - count < first) {
            return (int)h->symbol[index + (code - first)];
        }
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -2;
}

/* ---------- length/distance tables ---------- */

static const uint16_t len_base[29] = {
    3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
};
static const uint8_t len_extra[29] = {
    0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
};
static const uint16_t dist_base[30] = {
    1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
};
static const uint8_t dist_extra[30] = {
    0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
};

static const uint8_t cl_order[19] = {
    16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
};

static bh_image_status_t map_pull_error(int r) {
    if (r == -2 || r == -3) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    return BH_IMAGE_ERR_TRUNCATED;
}

static int budget_add(inflate_state_t *s, uint64_t units) {
    if (s->max_work != 0 && (s->work > s->max_work || units > s->max_work - s->work)) {
        return -1;
    }
    s->work += units;
    return 0;
}

/* Inflate one DEFLATE stream. Stops after BFINAL=1 block without reading
   beyond the byte that holds its last bit. */
static bh_image_status_t inflate_raw_core(inflate_state_t *s, bh_deflate_workspace_t *ws) {
    int bfinal = 0;
    do {
        int r = need_bits(s, 3);
        if (r != 0) return map_pull_error(r);
        bfinal = (int)get_bits(s, 1);
        int btype = (int)get_bits(s, 2);

        if (btype == 0) {
            align_to_byte(s);
            uint8_t b[4];
            for (int i = 0; i < 4; i++) {
                r = read_aligned_byte(s, &b[i]);
                if (r != 0) return map_pull_error(r);
            }
            uint32_t len = (uint32_t)b[0] | ((uint32_t)b[1] << 8);
            uint32_t nlen = (uint32_t)b[2] | ((uint32_t)b[3] << 8);
            if (nlen != (uint32_t)(~len & 0xFFFFu)) return BH_IMAGE_ERR_MALFORMED;
            if (len > s->out_limit - s->out_pos) return BH_IMAGE_ERR_BUFFER_TOO_SMALL;
            if (budget_add(s, len) != 0) return BH_IMAGE_ERR_BUDGET_EXCEEDED;
            for (uint32_t i = 0; i < len; i++) {
                uint8_t byte;
                r = read_aligned_byte(s, &byte);
                if (r != 0) return map_pull_error(r);
                s->out[s->out_pos++] = byte;
            }
        } else if (btype == 1 || btype == 2) {
            uint8_t *combined = ws->combined;
            uint8_t *dist_lengths = ws->dist_lengths;
            uint8_t *lit_lengths = ws->lit_lengths;

            if (btype == 1) {
                for (int i = 0; i <= 143; i++) lit_lengths[i] = 8;
                for (int i = 144; i <= 255; i++) lit_lengths[i] = 9;
                for (int i = 256; i <= 279; i++) lit_lengths[i] = 7;
                for (int i = 280; i <= 287; i++) lit_lengths[i] = 8;
                for (int i = 0; i < 32; i++) dist_lengths[i] = 5;
                for (int i = 0; i < 19; i++) ws->cl_lengths[i] = 0;
            } else {
                r = need_bits(s, 5 + 5 + 4);
                if (r != 0) return map_pull_error(r);
                int hlit = (int)get_bits(s, 5) + 257;
                int hdist = (int)get_bits(s, 5) + 1;
                int hclen = (int)get_bits(s, 4) + 4;
                if (hlit > 286 || hdist > 30) return BH_IMAGE_ERR_MALFORMED;
                for (int i = 0; i < 19; i++) ws->cl_lengths[i] = 0;
                for (int i = 0; i < hclen; i++) {
                    r = need_bits(s, 3);
                    if (r != 0) return map_pull_error(r);
                    ws->cl_lengths[cl_order[i]] = (uint8_t)get_bits(s, 3);
                }
                if (huff_build(&ws->cl, ws->cl_lengths, 19) != 0) return BH_IMAGE_ERR_MALFORMED;

                int total = hlit + hdist;
                for (int i = 0; i < 320; i++) combined[i] = 0;
                int idx = 0;
                while (idx < total) {
                    if (budget_add(s, 1) != 0) return BH_IMAGE_ERR_BUDGET_EXCEEDED;
                    int sym = huff_decode(s, &ws->cl);
                    if (sym < 0) {
                        if (sym == -1) return BH_IMAGE_ERR_TRUNCATED;
                        if (sym == -2) return BH_IMAGE_ERR_MALFORMED;
                        return BH_IMAGE_ERR_INVALID_ARGUMENT;
                    }
                    if (sym < 16) {
                        combined[idx++] = (uint8_t)sym;
                    } else {
                        int cnt;
                        uint8_t prev = 0;
                        if (sym == 16) {
                            if (idx == 0) return BH_IMAGE_ERR_MALFORMED;
                            r = need_bits(s, 2);
                            if (r != 0) return map_pull_error(r);
                            cnt = (int)get_bits(s, 2) + 3;
                            prev = combined[idx - 1];
                        } else if (sym == 17) {
                            r = need_bits(s, 3);
                            if (r != 0) return map_pull_error(r);
                            cnt = (int)get_bits(s, 3) + 3;
                        } else if (sym == 18) {
                            r = need_bits(s, 7);
                            if (r != 0) return map_pull_error(r);
                            cnt = (int)get_bits(s, 7) + 11;
                        } else {
                            return BH_IMAGE_ERR_MALFORMED;
                        }
                        if (idx + cnt > total) return BH_IMAGE_ERR_MALFORMED;
                        for (int k = 0; k < cnt; k++) combined[idx++] = prev;
                    }
                }
                for (int i = 0; i < hlit; i++) lit_lengths[i] = combined[i];
                for (int i = hlit; i < 288; i++) lit_lengths[i] = 0;
                for (int i = 0; i < 32; i++) {
                    dist_lengths[i] = (i < hdist) ? combined[hlit + i] : 0;
                }
                if (lit_lengths[256] == 0) return BH_IMAGE_ERR_MALFORMED;
            }

            if (huff_build(&ws->lit, lit_lengths, 288) != 0) return BH_IMAGE_ERR_MALFORMED;
            if (lit_lengths[256] == 0) return BH_IMAGE_ERR_MALFORMED;
            if (huff_build(&ws->dist, dist_lengths, 32) != 0) return BH_IMAGE_ERR_MALFORMED;

            for (;;) {
                if (budget_add(s, 1) != 0) return BH_IMAGE_ERR_BUDGET_EXCEEDED;
                int lit = huff_decode(s, &ws->lit);
                if (lit < 0) {
                    if (lit == -1) return BH_IMAGE_ERR_TRUNCATED;
                    if (lit == -2) return BH_IMAGE_ERR_MALFORMED;
                    return BH_IMAGE_ERR_INVALID_ARGUMENT;
                }
                if (lit < 256) {
                    if (s->out_pos >= s->out_limit) return BH_IMAGE_ERR_BUFFER_TOO_SMALL;
                    s->out[s->out_pos++] = (uint8_t)lit;
                } else if (lit == 256) {
                    break;
                } else {
                    int li = lit - 257;
                    if (li < 0 || li > 28) return BH_IMAGE_ERR_MALFORMED;
                    r = need_bits(s, len_extra[li]);
                    if (r != 0) return map_pull_error(r);
                    uint32_t length = len_base[li] + get_bits(s, len_extra[li]);

                    int dsym = huff_decode(s, &ws->dist);
                    if (dsym < 0) {
                        if (dsym == -1) return BH_IMAGE_ERR_TRUNCATED;
                        if (dsym == -2) return BH_IMAGE_ERR_MALFORMED;
                        return BH_IMAGE_ERR_INVALID_ARGUMENT;
                    }
                    if (dsym > 29) return BH_IMAGE_ERR_MALFORMED;
                    r = need_bits(s, dist_extra[dsym]);
                    if (r != 0) return map_pull_error(r);
                    uint32_t distance = dist_base[dsym] + get_bits(s, dist_extra[dsym]);
                    if (distance == 0 || distance > s->window_size) return BH_IMAGE_ERR_MALFORMED;
                    if ((size_t)distance > s->out_pos) return BH_IMAGE_ERR_MALFORMED;
                    if (length > s->out_limit - s->out_pos) return BH_IMAGE_ERR_BUFFER_TOO_SMALL;
                    if (budget_add(s, length) != 0) return BH_IMAGE_ERR_BUDGET_EXCEEDED;
                    for (uint32_t k = 0; k < length; k++) {
                        uint8_t byte = s->out[s->out_pos - distance];
                        s->out[s->out_pos++] = byte;
                    }
                }
            }
        } else {
            return BH_IMAGE_ERR_MALFORMED; /* btype 3 reserved */
        }
    } while (!bfinal);
    return BH_IMAGE_OK;
}

/* ---------- helpers ---------- */

static void state_init(inflate_state_t *s, uint8_t *dst, size_t dst_cap,
                       const bh_deflate_limits_t *limits) {
    s->mode = SRC_FLAT;
    s->in = NULL;
    s->in_size = 0;
    s->in_pos = 0;
    s->segs = NULL;
    s->seglens = NULL;
    s->nseg = 0;
    s->segidx = 0;
    s->segpos = 0;
    s->read_fn = NULL;
    s->read_ctx = NULL;
    s->cb_pos = 0;
    s->cb_len = 0;
    s->bitbuf = 0;
    s->bitcount = 0;
    s->pulled = 0;
    s->out = dst;
    s->out_cap = dst_cap;
    s->out_limit = dst_cap;
    s->out_pos = 0;
    s->work = 0;
    s->max_work = BH_DEFLATE_DEFAULT_MAX_WORK;
    s->window_size = BH_DEFLATE_WINDOW_SIZE;
    if (limits != NULL) {
        if (limits->max_work != 0) s->max_work = limits->max_work;
        if (limits->window_size != 0) s->window_size = limits->window_size;
        if (limits->max_output_bytes != 0) {
            s->out_limit = (limits->max_output_bytes < (uint64_t)dst_cap)
                               ? (size_t)limits->max_output_bytes
                               : dst_cap;
        }
    }
    if (s->window_size == 0 || s->window_size > BH_DEFLATE_WINDOW_SIZE) {
        s->window_size = BH_DEFLATE_WINDOW_SIZE;
    }
}

static int limits_valid(const bh_deflate_limits_t *limits) {
    if (limits == NULL) return 1;
    if (limits->window_size != 0 &&
        (limits->window_size < 256u || limits->window_size > BH_DEFLATE_WINDOW_SIZE)) {
        return 0;
    }
    return 1;
}

static bh_image_status_t inflate_zlib_core(inflate_state_t *s, bh_deflate_workspace_t *ws,
                                           bh_deflate_result_t *res) {
    int r = need_bits(s, 8);
    if (r != 0) return map_pull_error(r);
    uint8_t cmf = (uint8_t)get_bits(s, 8);
    r = need_bits(s, 8);
    if (r != 0) return map_pull_error(r);
    uint8_t flg = (uint8_t)get_bits(s, 8);

    if ((cmf & 0x0Fu) != 8) return BH_IMAGE_ERR_MALFORMED;
    int cinfo = (int)((cmf >> 4) & 0x0Fu);
    if (cinfo > 7) return BH_IMAGE_ERR_MALFORMED;
    uint32_t declared_window = 1u << (cinfo + 8);
    if (declared_window > BH_DEFLATE_WINDOW_SIZE) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if ((((uint32_t)cmf << 8) | flg) % 31u != 0) return BH_IMAGE_ERR_MALFORMED;
    if (flg & 0x20u) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT; /* preset dictionary */

    bh_image_status_t st = inflate_raw_core(s, ws);
    if (st != BH_IMAGE_OK) return st;

    align_to_byte(s);
    uint8_t trailer[4];
    for (int i = 0; i < 4; i++) {
        r = read_aligned_byte(s, &trailer[i]);
        if (r != 0) return map_pull_error(r);
    }
    uint32_t stored_adler = ((uint32_t)trailer[0] << 24) | ((uint32_t)trailer[1] << 16) |
                            ((uint32_t)trailer[2] << 8) | (uint32_t)trailer[3];
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < s->out_pos; i++) {
        a += s->out[i];
        if (a >= 65521u) a -= 65521u;
        b += a;
        if (b >= 65521u) b -= 65521u;
    }
    uint32_t computed = (b << 16) | a;
    if (computed != stored_adler) return BH_IMAGE_ERR_MALFORMED;

    if (res != NULL) {
        res->out_size = s->out_pos;
        res->in_consumed = consumed_bytes(s);
        res->work_done = s->work;
    }
    return BH_IMAGE_OK;
}

/* ---------- public ---------- */

size_t bh_deflate_workspace_size(void) {
    return sizeof(bh_deflate_workspace_t);
}

bh_image_status_t bh_deflate_inflate_raw(const uint8_t *src, size_t src_size,
                                         uint8_t *dst, size_t dst_cap,
                                         const bh_deflate_limits_t *limits,
                                         bh_deflate_workspace_t *ws,
                                         bh_deflate_result_t *res) {
    if (src == NULL || (dst == NULL && dst_cap != 0) || ws == NULL) {
        return BH_IMAGE_ERR_INVALID_ARGUMENT;
    }
    if (!limits_valid(limits)) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    inflate_state_t s;
    state_init(&s, dst, dst_cap, limits);
    s.mode = SRC_FLAT;
    s.in = src;
    s.in_size = src_size;
    bh_image_status_t st = inflate_raw_core(&s, ws);
    if (st != BH_IMAGE_OK) return st;
    align_to_byte(&s);
    if (res != NULL) {
        res->out_size = s.out_pos;
        res->in_consumed = consumed_bytes(&s);
        res->work_done = s.work;
    }
    return BH_IMAGE_OK;
}

bh_image_status_t bh_deflate_inflate_raw_cb(bh_deflate_read_fn read, void *ctx,
                                            uint8_t *dst, size_t dst_cap,
                                            const bh_deflate_limits_t *limits,
                                            bh_deflate_workspace_t *ws,
                                            bh_deflate_result_t *res) {
    if (read == NULL || (dst == NULL && dst_cap != 0) || ws == NULL) {
        return BH_IMAGE_ERR_INVALID_ARGUMENT;
    }
    if (!limits_valid(limits)) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    inflate_state_t s;
    state_init(&s, dst, dst_cap, limits);
    s.mode = SRC_CALLBACK;
    s.read_fn = read;
    s.read_ctx = ctx;
    bh_image_status_t st = inflate_raw_core(&s, ws);
    if (st != BH_IMAGE_OK) return st;
    align_to_byte(&s);
    if (res != NULL) {
        res->out_size = s.out_pos;
        res->in_consumed = consumed_bytes(&s);
        res->work_done = s.work;
    }
    return BH_IMAGE_OK;
}

bh_image_status_t bh_deflate_inflate_zlib_ex(const uint8_t *src, size_t src_size,
                                             uint8_t *dst, size_t dst_cap,
                                             const bh_deflate_limits_t *limits,
                                             bh_deflate_workspace_t *ws,
                                             bh_deflate_result_t *res) {
    if (src == NULL || (dst == NULL && dst_cap != 0) || ws == NULL) {
        return BH_IMAGE_ERR_INVALID_ARGUMENT;
    }
    if (!limits_valid(limits)) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    inflate_state_t s;
    state_init(&s, dst, dst_cap, limits);
    s.mode = SRC_FLAT;
    s.in = src;
    s.in_size = src_size;
    return inflate_zlib_core(&s, ws, res);
}

bh_image_status_t bh_deflate_inflate_zlib(const uint8_t *src, size_t src_size,
                                         uint8_t *dst, size_t dst_cap,
                                         size_t *dst_size) {
    if (src == NULL || (dst == NULL && dst_cap != 0)) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    bh_deflate_workspace_t ws;
    bh_deflate_result_t res;
    bh_image_status_t st = bh_deflate_inflate_zlib_ex(src, src_size, dst, dst_cap,
                                                      NULL, &ws, &res);
    if (st == BH_IMAGE_OK && dst_size != NULL) *dst_size = res.out_size;
    return st;
}

bh_image_status_t bh_deflate_inflate_zlib_segments(const uint8_t **segs, const size_t *lens, int nseg,
                                                  uint8_t *dst, size_t dst_cap, size_t *dst_size) {
    if (segs == NULL || lens == NULL || (dst == NULL && dst_cap != 0) || nseg < 0) {
        return BH_IMAGE_ERR_INVALID_ARGUMENT;
    }
    inflate_state_t s;
    state_init(&s, dst, dst_cap, NULL);
    s.mode = SRC_SEGMENTS;
    s.segs = segs;
    s.seglens = lens;
    s.nseg = nseg;
    bh_deflate_workspace_t ws;
    bh_deflate_result_t res;
    bh_image_status_t st = inflate_zlib_core(&s, &ws, &res);
    if (st == BH_IMAGE_OK && dst_size != NULL) *dst_size = res.out_size;
    return st;
}

bh_image_status_t bh_deflate_decompress(const uint8_t *src, size_t src_size,
                                        uint8_t *dst, size_t dst_cap,
                                        size_t *dst_size) {
    return bh_deflate_inflate_zlib(src, src_size, dst, dst_cap, dst_size);
}
