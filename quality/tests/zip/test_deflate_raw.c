/* SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "deflate.h"
#include "test_common.h"

static uint32_t rd32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <fixture-dir>\n", argv[0]);
        return 2;
    }
    char path[512];
    tc_join(path, sizeof(path), argv[1], "/deflate_corpus.bin");
    size_t corpus_size = 0;
    unsigned char *corpus = tc_read_file(path, &corpus_size);
    tc_must(corpus_size >= 8, "corpus header");
    tc_must(rd32(corpus) == 0x44464C54u, "corpus magic");
    uint32_t count = rd32(corpus + 4);

    bh_deflate_workspace_t ws;
    unsigned char *out = (unsigned char *)malloc(8192);
    tc_must(out != NULL, "out alloc");
    size_t pos = 8;
    uint32_t stored_blocks = 0, fixed_blocks = 0, dynamic_blocks = 0;
    uint32_t valid_cases = 0;

    for (uint32_t i = 0; i < count; i++) {
        tc_must(corpus_size - pos >= 8, "corpus entry header");
        uint32_t raw_len = rd32(corpus + pos);
        uint32_t comp_len = rd32(corpus + pos + 4);
        pos += 8;
        tc_must(corpus_size - pos >= (size_t)raw_len + comp_len, "corpus entry body");
        const unsigned char *raw = corpus + pos;
        const unsigned char *comp = corpus + pos + raw_len;
        pos += (size_t)raw_len + comp_len;

        bh_deflate_result_t res;
        memset(&res, 0, sizeof(res));
        bh_image_status_t st = bh_deflate_inflate_raw(comp, comp_len, out,
                                                      raw_len ? raw_len : 1u,
                                                      NULL, &ws, &res);
        tc_must(st == BH_IMAGE_OK, "valid raw deflate must decode");
        tc_must(res.out_size == raw_len, "output size mismatch");
        tc_must(res.in_consumed == comp_len, "input consumption mismatch");
        tc_must(raw_len == 0 || memcmp(out, raw, raw_len) == 0, "output bytes mismatch");
        valid_cases++;

        if (comp_len > 0) {
            unsigned btype = (comp[0] >> 1) & 3u;
            if (btype == 0) stored_blocks++;
            else if (btype == 1) fixed_blocks++;
            else if (btype == 2) dynamic_blocks++;
        }

        /* Trailing bytes after the stream must not be consumed or change output. */
        if (i % 97 == 0) {
            size_t extra = 7;
            unsigned char *with_tail = (unsigned char *)malloc(comp_len + extra);
            tc_must(with_tail != NULL, "tail alloc");
            if (comp_len) memcpy(with_tail, comp, comp_len);
            memset(with_tail + comp_len, 0xA5, extra);
            bh_deflate_result_t r2;
            st = bh_deflate_inflate_raw(with_tail, comp_len + extra, out,
                                        raw_len ? raw_len : 1u, NULL, &ws, &r2);
            tc_must(st == BH_IMAGE_OK, "trailing bytes must be ignored");
            tc_must(r2.in_consumed == comp_len, "trailing consumption");
            tc_must(r2.out_size == raw_len, "trailing size");
            if (raw_len) tc_must(memcmp(out, raw, raw_len) == 0, "trailing bytes");
            free(with_tail);
        }

        /* Caller output capacity smaller than result must fail. */
        if (i % 31 == 0 && raw_len > 0) {
            bh_deflate_result_t r3;
            st = bh_deflate_inflate_raw(comp, comp_len, out, raw_len - 1u,
                                        NULL, &ws, &r3);
            tc_must(st == BH_IMAGE_ERR_BUFFER_TOO_SMALL, "small buffer rejection");
            if (raw_len >= 2) {
                bh_deflate_limits_t lim;
                memset(&lim, 0, sizeof(lim));
                lim.max_output_bytes = raw_len - 1u;
                st = bh_deflate_inflate_raw(comp, comp_len, out, raw_len,
                                            &lim, &ws, &r3);
                tc_must(st == BH_IMAGE_ERR_BUFFER_TOO_SMALL, "max_output rejection");
            }
        }

        /* Deterministic work budget exhaustion. */
        if (i % 53 == 0 && raw_len >= 16) {
            bh_deflate_limits_t lim;
            memset(&lim, 0, sizeof(lim));
            lim.max_work = 4;
            bh_deflate_result_t r4;
            st = bh_deflate_inflate_raw(comp, comp_len, out, raw_len,
                                        &lim, &ws, &r4);
            tc_must(st == BH_IMAGE_ERR_BUDGET_EXCEEDED, "work budget exhaustion");
        }

        /* Truncated compressed input must fail. */
        if (i % 41 == 0 && comp_len >= 4) {
            bh_deflate_result_t r5;
            st = bh_deflate_inflate_raw(comp, comp_len / 2u, out, raw_len ? raw_len : 1u,
                                        NULL, &ws, &r5);
            tc_must(st != BH_IMAGE_OK, "truncated stream must fail");
        }
    }
    tc_must(valid_cases == count, "case count");
    tc_must(stored_blocks > 0, "stored block coverage");
    tc_must(fixed_blocks > 0, "fixed huffman coverage");
    tc_must(dynamic_blocks > 0, "dynamic huffman coverage");
    printf("deflate raw corpus: %u cases (stored=%u fixed=%u dynamic=%u)\n",
           valid_cases, stored_blocks, fixed_blocks, dynamic_blocks);
    free(corpus);

    /* Zlib-wrapped corpus including exact input consumption. */
    tc_join(path, sizeof(path), argv[1], "/zlib_corpus.bin");
    corpus_size = 0;
    corpus = tc_read_file(path, &corpus_size);
    tc_must(corpus_size >= 8 && rd32(corpus) == 0x5A4C4942u, "zlib corpus magic");
    count = rd32(corpus + 4);
    pos = 8;
    for (uint32_t i = 0; i < count; i++) {
        tc_must(corpus_size - pos >= 8, "zlib entry header");
        uint32_t raw_len = rd32(corpus + pos);
        uint32_t comp_len = rd32(corpus + pos + 4);
        pos += 8;
        tc_must(corpus_size - pos >= (size_t)raw_len + comp_len, "zlib entry body");
        const unsigned char *raw = corpus + pos;
        const unsigned char *comp = corpus + pos + raw_len;
        pos += (size_t)raw_len + comp_len;
        bh_deflate_result_t res;
        bh_image_status_t st = bh_deflate_inflate_zlib_ex(comp, comp_len, out,
                                                          raw_len ? raw_len : 1u,
                                                          NULL, &ws, &res);
        tc_must(st == BH_IMAGE_OK, "valid zlib must decode");
        tc_must(res.out_size == raw_len && res.in_consumed == comp_len, "zlib sizes");
        tc_must(raw_len == 0 || memcmp(out, raw, raw_len) == 0, "zlib bytes");

        /* Corrupt ADLER32 trailer must fail. */
        if (i % 17 == 0 && comp_len >= 6) {
            unsigned char saved = comp[comp_len - 1];
            ((unsigned char *)comp)[comp_len - 1] = (unsigned char)(saved ^ 0x01);
            bh_deflate_result_t r2;
            st = bh_deflate_inflate_zlib_ex(comp, comp_len, out, raw_len ? raw_len : 1u,
                                            NULL, &ws, &r2);
            tc_must(st == BH_IMAGE_ERR_MALFORMED, "bad adler must fail");
            ((unsigned char *)comp)[comp_len - 1] = saved;
        }
    }
    printf("zlib corpus: %u cases\n", count);
    free(corpus);

    /* Explicit malformed streams and argument checks. */
    {
        unsigned char bad_bt[1] = { 0x07 }; /* BFINAL=1, BTYPE=3 */
        bh_deflate_result_t r;
        tc_must(bh_deflate_inflate_raw(bad_bt, 1, out, 16, NULL, &ws, &r) == BH_IMAGE_ERR_MALFORMED,
                "btype 3");
        tc_must(bh_deflate_inflate_raw(bad_bt, 0, out, 16, NULL, &ws, &r) == BH_IMAGE_ERR_TRUNCATED,
                "empty input");
        /* Stored block with bad NLEN. */
        unsigned char bad_stored[5] = { 0x01, 0x05, 0x00, 0x00, 0x00 };
        tc_must(bh_deflate_inflate_raw(bad_stored, 5, out, 16, NULL, &ws, &r) == BH_IMAGE_ERR_MALFORMED,
                "stored nlen");
        /* Stored block header only. */
        unsigned char short_stored[1] = { 0x01 };
        tc_must(bh_deflate_inflate_raw(short_stored, 1, out, 16, NULL, &ws, &r) == BH_IMAGE_ERR_TRUNCATED,
                "stored truncated");
        /* Valid stored block then verify exact bytes. */
        unsigned char good_stored[8] = { 0x01, 0x03, 0x00, 0xFC, 0xFF, 'a', 'b', 'c' };
        tc_must(bh_deflate_inflate_raw(good_stored, 8, out, 3, NULL, &ws, &r) == BH_IMAGE_OK,
                "stored ok");
        tc_must(r.out_size == 3 && r.in_consumed == 8 && memcmp(out, "abc", 3) == 0, "stored data");

        bh_deflate_limits_t lim;
        memset(&lim, 0, sizeof(lim));
        lim.window_size = 100;
        tc_must(bh_deflate_inflate_raw(good_stored, 8, out, 3, &lim, &ws, &r) == BH_IMAGE_ERR_INVALID_ARGUMENT,
                "bad window arg");
        tc_must(bh_deflate_inflate_raw(NULL, 8, out, 3, NULL, &ws, &r) == BH_IMAGE_ERR_INVALID_ARGUMENT,
                "null src");
        tc_must(bh_deflate_inflate_raw(good_stored, 8, out, 3, NULL, NULL, &r) == BH_IMAGE_ERR_INVALID_ARGUMENT,
                "null workspace");

        /* Zlib preset dictionary flag must be rejected, not decoded. */
        unsigned char zdict[6] = { 0x78, 0xBB, 0x00, 0x00, 0x00, 0x00 }; /* 0x78BB % 31 == 0, FDICT set */
        tc_must(bh_deflate_inflate_zlib_ex(zdict, 6, out, 16, NULL, &ws, &r) == BH_IMAGE_ERR_UNSUPPORTED_FORMAT,
                "preset dictionary rejected");
    }
    printf("deflate raw/zlib regression PASSED\n");
    free(out);
    return 0;
}
