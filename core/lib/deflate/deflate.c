/* SPDX-License-Identifier: MIT */
#include "deflate.h"
#include <stdio.h>

#include <string.h>

/* ---------- bit reader ---------- */

typedef struct {
    const uint8_t *in;
    size_t in_size;
    size_t in_pos;
    uint32_t bitbuf;
    unsigned bitcount;

    uint8_t *out;
    size_t out_cap;
    size_t out_pos;

    /* refill segments for multi-buffer input */
    const uint8_t **segs;
    const size_t *seglens;
    int nseg;
    int segidx;
    size_t segpos;
    int use_segments;
} inflate_state_t;

static int pull_byte(inflate_state_t *s) {
    if (s->use_segments) {
        while (s->segidx < s->nseg && s->segpos >= s->seglens[s->segidx]) {
            s->segidx++;
            s->segpos = 0;
        }
        if (s->segidx >= s->nseg) return -1;
        uint8_t b = s->segs[s->segidx][s->segpos++];
        s->bitbuf |= (uint32_t)b << s->bitcount;
        s->bitcount += 8;
        return 0;
    }
    if (s->in_pos >= s->in_size) return -1;
    uint8_t b = s->in[s->in_pos++];
    s->bitbuf |= (uint32_t)b << s->bitcount;
    s->bitcount += 8;
    return 0;
}

static int need_bits(inflate_state_t *s, unsigned n) {
    while (s->bitcount < n) {
        if (pull_byte(s) != 0) return -1;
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

/* ---------- Huffman ---------- */

/* We'll use a flat lookup table approach instead. */

typedef struct {
    int16_t symbol; /* -1 if invalid */
    uint8_t length;
} huff_entry_t;
static huff_entry_t g_lit_table[1<<15];
static huff_entry_t g_dist_table[1<<15];
static huff_entry_t g_cl_table[1<<7];

/* Build a flat table of size 1<<maxbits. */
static int build_flat_table(const uint8_t *lengths, int n, int maxbits,
                           huff_entry_t *table) {
    int size = 1 << maxbits;
    for (int i = 0; i < size; i++) {
        table[i].symbol = -1;
        table[i].length = 0;
    }
    int count[16];
    for (int i = 0; i <= maxbits; i++) count[i] = 0;
    for (int i = 0; i < n; i++) {
        if (lengths[i] > maxbits) return -1;
        if (lengths[i] > 0) count[lengths[i]]++;
    }
    /* check Kraft inequality */
    int code = 0;
    /* compute next code */
    int next[16];
    next[0] = 0;
    for (int i = 1; i <= maxbits; i++) {
        code = (code + count[i-1]) << 1;
        next[i] = code;
    }
    /* assign codes and fill table */
    for (int sym = 0; sym < n; sym++) {
        uint8_t L = lengths[sym];
        if (L == 0) continue;
        int c = next[L]++;
        /* fill all entries with this prefix */
        /* Reverse the canonical code for LSB-first indexing. */
        uint32_t rev = 0;
        uint32_t cc = (uint32_t)c;
        for (int i = 0; i < L; i++) {
            rev = (rev << 1) | (cc & 1u);
            cc >>= 1;
        }
        int step = 1 << L;
        for (int idx = (int)rev; idx < size; idx += step) {
            if (table[idx].symbol != -1) return -1; /* overlap -> invalid tree */
            table[idx].symbol = (int16_t)sym;
            table[idx].length = L;
        }
    }
    return 0;
}

static int decode_huff(inflate_state_t *s, huff_entry_t *table, int maxbits) {
    uint32_t maskmax = (maxbits >= 32) ? 0xFFFFFFFFu : ((1u << maxbits) - 1u);
    while (s->bitcount == 0) {
        if (pull_byte(s) != 0) return -1;
    }
    int sym, L;
    while (1) {
        uint32_t code = s->bitbuf & maskmax;
        if (table[code].symbol < 0) return -2;
        sym = table[code].symbol;
        L = table[code].length;
        if (L == 0) return -2;
        if (s->bitcount >= (unsigned)L) break;
        if (pull_byte(s) != 0) return -1;
    }
    s->bitbuf >>= L;
    s->bitcount -= L;
    return sym;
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

/* ---------- inflate core ---------- */

static bh_image_status_t inflate_stream(inflate_state_t *s) {
    /* zlib header */
    if (s->use_segments) {
        /* ensure 2 bytes */
    }
    /* Read first two bytes via bit reader? Header is byte aligned at start. */
    /* We'll read using pull_byte directly (not bit reader) */
    /* Reset bit reader should be empty initially. */
    if (s->bitcount != 0) return BH_IMAGE_ERR_MALFORMED;
    /* pull two bytes */
    if (pull_byte(s) != 0) return BH_IMAGE_ERR_TRUNCATED;
    /* reconstruct: bitbuf now has first byte in low 8 bits */
    uint8_t cmf = (uint8_t)(s->bitbuf & 0xFF);
    s->bitbuf >>= 8; s->bitcount -= 8;
    if (pull_byte(s) != 0) return BH_IMAGE_ERR_TRUNCATED;
    uint8_t flg = (uint8_t)(s->bitbuf & 0xFF);
    s->bitbuf >>= 8; s->bitcount -= 8;

    if ((cmf & 0x0F) != 8) return BH_IMAGE_ERR_MALFORMED;
    int cinfo = (cmf >> 4) & 0x0F;
    if (cinfo > 7) return BH_IMAGE_ERR_MALFORMED;
    uint32_t window_size = 1u << (cinfo + 8);
    if (window_size > BH_DEFLATE_WINDOW_SIZE) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT;
    if ((((uint32_t)cmf << 8) | flg) % 31 != 0) return BH_IMAGE_ERR_MALFORMED;
    if (flg & 0x20) return BH_IMAGE_ERR_UNSUPPORTED_FORMAT; /* preset dict */

    uint32_t adler_a = 1, adler_b = 0;

    int bfinal = 0;
    do {
        if (need_bits(s, 3) != 0) return BH_IMAGE_ERR_TRUNCATED;
        bfinal = get_bits(s, 1);
        int btype = get_bits(s, 2);
        if (btype == 0) {
            /* uncompressed */
            /* align */
            s->bitbuf = 0; s->bitcount = 0;
            /* read LEN, NLEN */
            /* need 4 bytes */
            if (pull_byte(s) != 0) return BH_IMAGE_ERR_TRUNCATED;
            uint8_t l0 = (uint8_t)(s->bitbuf & 0xFF); s->bitbuf >>= 8; s->bitcount -= 8;
            if (pull_byte(s) != 0) return BH_IMAGE_ERR_TRUNCATED;
            uint8_t l1 = (uint8_t)(s->bitbuf & 0xFF); s->bitbuf >>= 8; s->bitcount -= 8;
            if (pull_byte(s) != 0) return BH_IMAGE_ERR_TRUNCATED;
            uint8_t n0 = (uint8_t)(s->bitbuf & 0xFF); s->bitbuf >>= 8; s->bitcount -= 8;
            if (pull_byte(s) != 0) return BH_IMAGE_ERR_TRUNCATED;
            uint8_t n1 = (uint8_t)(s->bitbuf & 0xFF); s->bitbuf >>= 8; s->bitcount -= 8;
            uint32_t len = l0 | ((uint32_t)l1 << 8);
            uint32_t nlen = n0 | ((uint32_t)n1 << 8);
            if (nlen != (uint32_t)(~len & 0xFFFF)) return BH_IMAGE_ERR_MALFORMED;
            /* copy len bytes */
            for (uint32_t i = 0; i < len; i++) {
                if (pull_byte(s) != 0) return BH_IMAGE_ERR_TRUNCATED;
                uint8_t byte = (uint8_t)(s->bitbuf & 0xFF);
                s->bitbuf >>= 8; s->bitcount -= 8;
                if (s->out_pos >= s->out_cap) return BH_IMAGE_ERR_BUFFER_TOO_SMALL;
                s->out[s->out_pos++] = byte;
            }
        } else if (btype == 1 || btype == 2) {
            /* huffman */
            uint8_t lit_lengths[288];
            uint8_t dist_lengths[32];
            /* code length table for dynamic */
            if (btype == 1) {
                for (int i = 0; i <= 143; i++) lit_lengths[i] = 8;
                for (int i = 144; i <= 255; i++) lit_lengths[i] = 9;
                for (int i = 256; i <= 279; i++) lit_lengths[i] = 7;
                for (int i = 280; i <= 287; i++) lit_lengths[i] = 8;
                for (int i = 0; i < 32; i++) dist_lengths[i] = 5;
            } else {
                /* dynamic */
                if (need_bits(s, 5+5+4) != 0) return BH_IMAGE_ERR_TRUNCATED;
                int hlit = get_bits(s, 5) + 257;
                int hdist = get_bits(s, 5) + 1;
                int hclen = get_bits(s, 4) + 4;
                if (hlit > 288 || hdist > 32) return BH_IMAGE_ERR_MALFORMED;
                /* code length code lengths */
                uint8_t cl_lengths[19];
                for (int i = 0; i < 19; i++) cl_lengths[i] = 0;
                static const int order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
                for (int i = 0; i < hclen; i++) {
                    if (need_bits(s, 3) != 0) return BH_IMAGE_ERR_TRUNCATED;
                    cl_lengths[order[i]] = (uint8_t)get_bits(s, 3);
                }
                /* build table for code lengths (max 7 bits) */
                huff_entry_t *cl_table = g_cl_table;
                if (build_flat_table(cl_lengths, 19, 7, cl_table) != 0) return BH_IMAGE_ERR_MALFORMED;
                /* decode lit/dist code lengths */
                for (int i = 0; i < 288; i++) lit_lengths[i] = 0;
                for (int i = 0; i < 32; i++) dist_lengths[i] = 0;
                int idx = 0;
                int total = hlit + hdist;
                /* We'll fill a combined array then split */
                uint8_t combined[320];
                for (int i = 0; i < 320; i++) combined[i] = 0;
                while (idx < total) {
                    int sym = decode_huff(s, cl_table, 7);
                    if (sym < 0) {
                        if (sym == -1) return BH_IMAGE_ERR_TRUNCATED;
                        return BH_IMAGE_ERR_MALFORMED;
                    }
                    if (sym < 16) {
                        if (idx >= total) return BH_IMAGE_ERR_MALFORMED;
                        combined[idx++] = (uint8_t)sym;
                    } else if (sym == 16) {
                        if (idx == 0) return BH_IMAGE_ERR_MALFORMED;
                        if (need_bits(s, 2) != 0) return BH_IMAGE_ERR_TRUNCATED;
                        int cnt = get_bits(s, 2) + 3;
                        uint8_t prev = combined[idx-1];
                        if (idx + cnt > total) return BH_IMAGE_ERR_MALFORMED;
                        for (int k = 0; k < cnt; k++) combined[idx++] = prev;
                    } else if (sym == 17) {
                        if (need_bits(s, 3) != 0) return BH_IMAGE_ERR_TRUNCATED;
                        int cnt = get_bits(s, 3) + 3;
                        if (idx + cnt > total) return BH_IMAGE_ERR_MALFORMED;
                        for (int k = 0; k < cnt; k++) combined[idx++] = 0;
                    } else if (sym == 18) {
                        if (need_bits(s, 7) != 0) return BH_IMAGE_ERR_TRUNCATED;
                        int cnt = get_bits(s, 7) + 11;
                        if (idx + cnt > total) return BH_IMAGE_ERR_MALFORMED;
                        for (int k = 0; k < cnt; k++) combined[idx++] = 0;
                    } else {
                        return BH_IMAGE_ERR_MALFORMED;
                    }
                }
                for (int i = 0; i < hlit; i++) lit_lengths[i] = combined[i];
                for (int i = 0; i < hdist; i++) dist_lengths[i] = combined[hlit + i];
            }

            /* build lit table max 15 */
            huff_entry_t *lit_table = g_lit_table;
            huff_entry_t *dist_table = g_dist_table;
            if (build_flat_table(lit_lengths, 288, 15, lit_table) != 0) return BH_IMAGE_ERR_MALFORMED;
            if (build_flat_table(dist_lengths, 32, 15, dist_table) != 0) return BH_IMAGE_ERR_MALFORMED;

            /* ensure end-of-block code 256 has length >0 */
            if (lit_lengths[256] == 0) return BH_IMAGE_ERR_MALFORMED;


            /* decode symbols */
            int done_block = 0;
            int nsym=0;
            while (!done_block) {
                int lit = decode_huff(s, lit_table, 15);
                nsym++;
                if (lit < 0) {
                    if (lit == -1) return BH_IMAGE_ERR_TRUNCATED;
                    return BH_IMAGE_ERR_MALFORMED;
                }
                if (lit < 256) {
                    if (s->out_pos >= s->out_cap) return BH_IMAGE_ERR_BUFFER_TOO_SMALL;
                    s->out[s->out_pos++] = (uint8_t)lit;
                } else if (lit == 256) {
                    done_block = 1;
                } else {
                    /* length code */
                    int li = lit - 257;
                    if (li < 0 || li > 28) return BH_IMAGE_ERR_MALFORMED;
                    if (need_bits(s, len_extra[li]) != 0) return BH_IMAGE_ERR_TRUNCATED;
                    uint32_t length = len_base[li] + get_bits(s, len_extra[li]);
                    /* distance */
        
                    int dist_sym = decode_huff(s, dist_table, 15);
                    if (dist_sym < 0) {
                        if (dist_sym == -1) return BH_IMAGE_ERR_TRUNCATED;
                        return BH_IMAGE_ERR_MALFORMED;
                    }
                    if (dist_sym > 29) return BH_IMAGE_ERR_MALFORMED;
                    if (need_bits(s, dist_extra[dist_sym]) != 0) return BH_IMAGE_ERR_TRUNCATED;
                    uint32_t distance = dist_base[dist_sym] + get_bits(s, dist_extra[dist_sym]);
                    if (distance == 0 || distance > s->out_pos) return BH_IMAGE_ERR_MALFORMED;
                    if (distance > BH_DEFLATE_WINDOW_SIZE) return BH_IMAGE_ERR_MALFORMED;
                    /* copy */
                    for (uint32_t k = 0; k < length; k++) {
                        if (s->out_pos >= s->out_cap) return BH_IMAGE_ERR_BUFFER_TOO_SMALL;
                        uint8_t byte = s->out[s->out_pos - distance];
                        s->out[s->out_pos++] = byte;
                    }
                }
            }
        } else {
            return BH_IMAGE_ERR_MALFORMED; /* btype 3 */
        }
    } while (!bfinal);

    /* read Adler-32 (4 bytes) big-endian */
    /* align already (bitcount may be 0? after loop bitcount could be nonzero for huffman; but zlib trailer is byte-aligned in spec after last block; align) */
    s->bitbuf = 0; s->bitcount = 0;
    uint32_t stored_adler = 0;
    for (int i = 0; i < 4; i++) {
        if (pull_byte(s) != 0) return BH_IMAGE_ERR_TRUNCATED;
        stored_adler = (stored_adler << 8) | (s->bitbuf & 0xFF);
        s->bitbuf >>= 8; s->bitcount -= 8;
    }
    /* compute adler */
    for (size_t i = 0; i < s->out_pos; i++) {
        adler_a = (adler_a + s->out[i]) % 65521u;
        adler_b = (adler_b + adler_a) % 65521u;
    }
    uint32_t computed = (adler_b << 16) | adler_a;
    if (computed != stored_adler) return BH_IMAGE_ERR_MALFORMED;

    return BH_IMAGE_OK;
}

/* ---------- public ---------- */

bh_image_status_t bh_deflate_inflate_zlib(const uint8_t *src, size_t src_size,
                                         uint8_t *dst, size_t dst_cap,
                                         size_t *dst_size) {
    if (src == NULL || dst == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    inflate_state_t st;
    memset(&st, 0, sizeof(st));
    st.in = src;
    st.in_size = src_size;
    st.in_pos = 0;
    st.out = dst;
    st.out_cap = dst_cap;
    st.out_pos = 0;
    st.use_segments = 0;
    bh_image_status_t r = inflate_stream(&st);
    if (r == BH_IMAGE_OK) {
        if (dst_size) *dst_size = st.out_pos;
    }
    return r;
}

/* Multi-segment helper (internal use by PNG). Not in public header but exposed via image.h? We'll add static. */
bh_image_status_t bh_deflate_inflate_zlib_segments(const uint8_t **segs, const size_t *lens, int nseg,
                                                  uint8_t *dst, size_t dst_cap, size_t *dst_size) {
    if (segs == NULL || lens == NULL || dst == NULL) return BH_IMAGE_ERR_INVALID_ARGUMENT;
    inflate_state_t st;
    memset(&st, 0, sizeof(st));
    st.segs = segs;
    st.seglens = lens;
    st.nseg = nseg;
    st.segidx = 0;
    st.segpos = 0;
    st.use_segments = 1;
    st.out = dst;
    st.out_cap = dst_cap;
    st.out_pos = 0;
    bh_image_status_t r = inflate_stream(&st);
    if (r == BH_IMAGE_OK && dst_size) *dst_size = st.out_pos;
    return r;
}
bh_image_status_t bh_deflate_decompress(const uint8_t *src, size_t src_size,
                                        uint8_t *dst, size_t dst_cap,
                                        size_t *dst_size) {
    return bh_deflate_inflate_zlib(src, src_size, dst, dst_cap, dst_size);
}
