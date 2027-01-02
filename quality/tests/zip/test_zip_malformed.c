/* SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zip.h"
#include "deflate.h"
#include "test_common.h"

#define MAX_ENTRIES 64
#define NAME_ARENA 8192

static bh_zip_status_t status_from_name(const char *name) {
    if (strcmp(name, "BH_ZIP_OK") == 0) return BH_ZIP_OK;
    if (strcmp(name, "BH_ZIP_ERR_INVALID_ARGUMENT") == 0) return BH_ZIP_ERR_INVALID_ARGUMENT;
    if (strcmp(name, "BH_ZIP_ERR_TRUNCATED") == 0) return BH_ZIP_ERR_TRUNCATED;
    if (strcmp(name, "BH_ZIP_ERR_MALFORMED") == 0) return BH_ZIP_ERR_MALFORMED;
    if (strcmp(name, "BH_ZIP_ERR_UNSUPPORTED") == 0) return BH_ZIP_ERR_UNSUPPORTED;
    if (strcmp(name, "BH_ZIP_ERR_ENCRYPTED") == 0) return BH_ZIP_ERR_ENCRYPTED;
    if (strcmp(name, "BH_ZIP_ERR_ZIP64") == 0) return BH_ZIP_ERR_ZIP64;
    if (strcmp(name, "BH_ZIP_ERR_MULTI_DISK") == 0) return BH_ZIP_ERR_MULTI_DISK;
    if (strcmp(name, "BH_ZIP_ERR_PATH") == 0) return BH_ZIP_ERR_PATH;
    if (strcmp(name, "BH_ZIP_ERR_ENCODING") == 0) return BH_ZIP_ERR_ENCODING;
    if (strcmp(name, "BH_ZIP_ERR_DUPLICATE") == 0) return BH_ZIP_ERR_DUPLICATE;
    if (strcmp(name, "BH_ZIP_ERR_LIMIT") == 0) return BH_ZIP_ERR_LIMIT;
    if (strcmp(name, "BH_ZIP_ERR_OVERLAP") == 0) return BH_ZIP_ERR_OVERLAP;
    if (strcmp(name, "BH_ZIP_ERR_CRC") == 0) return BH_ZIP_ERR_CRC;
    return BH_ZIP_ERR_MALFORMED;
}

static bh_zip_status_t validate_bytes(unsigned char *buf, size_t size,
                                      const bh_zip_limits_t *limits) {
    static bh_zip_entry_t entries[MAX_ENTRIES];
    static char name_buf[NAME_ARENA];
    bh_zip_mem_ctx_t mctx;
    bh_zip_io_t io;
    bh_zip_io_memory_init(&io, &mctx, buf, size);
    bh_zip_t zip;
    bh_zip_status_t st = bh_zip_init(&zip, io, limits, entries, MAX_ENTRIES,
                                     name_buf, sizeof(name_buf));
    if (st != BH_ZIP_OK) return st;
    return bh_zip_validate(&zip);
}

static unsigned rng_state = 0xC0FFEEu;
static unsigned rng_next(void) {
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <fixture-dir>\n", argv[0]);
        return 2;
    }
    char path[512];
    tc_join(path, sizeof(path), argv[1], "/malformed_cases.tsv");
    size_t list_size = 0;
    unsigned char *list = tc_read_file(path, &list_size);
    char *s = (char *)list;
    size_t pos = 0;
    int checked = 0;
    static bh_deflate_workspace_t ws;

    while (pos < list_size) {
        size_t end = pos;
        while (end < list_size && s[end] != '\n') end++;
        if (end == pos) break;
        s[end] = '\0';
        char *line = s + pos;
        pos = end + 1;
        char *tab1 = strchr(line, '\t');
        tc_must(tab1 != NULL, "malformed manifest tab1");
        *tab1 = '\0';
        char *tab2 = strchr(tab1 + 1, '\t');
        tc_must(tab2 != NULL, "malformed manifest tab2");
        *tab2 = '\0';
        const char *fname = line;
        const char *phase = tab1 + 1;
        const char *expect_name = tab2 + 1;

        char fpath[512];
        tc_join(fpath, sizeof(fpath), argv[1], "/malformed/");
        tc_join(fpath, sizeof(fpath), fpath, fname);
        size_t asize = 0;
        unsigned char *abuf = tc_read_file(fpath, &asize);
        bh_zip_status_t expect = status_from_name(expect_name);

        static bh_zip_entry_t entries[MAX_ENTRIES];
        static char name_buf[NAME_ARENA];
        bh_zip_mem_ctx_t mctx;
        bh_zip_io_t io;
        bh_zip_io_memory_init(&io, &mctx, abuf, asize);
        bh_zip_t zip;
        bh_zip_status_t st = bh_zip_init(&zip, io, NULL, entries, MAX_ENTRIES,
                                         name_buf, sizeof(name_buf));
        tc_must(st == BH_ZIP_OK, "init malformed case");
        st = bh_zip_validate(&zip);
        if (strcmp(phase, "validate") == 0) {
            if (st != expect) {
                fprintf(stderr, "%s: validate got %s (%d), expected %s\n",
                        fname, bh_zip_status_string(st), (int)st, expect_name);
                return 1;
            }
        } else {
            tc_must(st == BH_ZIP_OK, "read-phase validate");
            const bh_zip_entry_t *e = bh_zip_entry_at(&zip, 0);
            tc_must(e != NULL, "entry 0");
            unsigned char dst[4096];
            size_t got = 0;
            st = bh_zip_read_entry(&zip, e, dst, sizeof(dst), &ws, &got);
            if (st != expect) {
                fprintf(stderr, "%s: read got %s (%d), expected %s\n",
                        fname, bh_zip_status_string(st), (int)st, expect_name);
                return 1;
            }
        }
        bh_zip_close(&zip);
        free(abuf);
        checked++;
    }
    printf("malformed fixture cases: %d PASSED\n", checked);
    free(list);

    /* Configurable limit tests on a valid archive. */
    {
        tc_join(path, sizeof(path), argv[1], "/valid/basic_mixed/archive.zip");
        size_t asize = 0;
        unsigned char *abuf = tc_read_file(path, &asize);
        static bh_zip_entry_t entries[MAX_ENTRIES];
        static char name_buf[NAME_ARENA];
        bh_zip_mem_ctx_t mctx;
        bh_zip_io_t io;
        bh_zip_io_memory_init(&io, &mctx, abuf, asize);

        bh_zip_limits_t lim;
        bh_zip_limits_default(&lim);
        lim.max_archive_size = 16;
        tc_must(validate_bytes(abuf, asize, &lim) == BH_ZIP_ERR_LIMIT, "archive size limit");

        bh_zip_limits_default(&lim);
        lim.max_entries = 1;
        tc_must(validate_bytes(abuf, asize, &lim) == BH_ZIP_ERR_LIMIT, "entry count limit");

        bh_zip_limits_default(&lim);
        lim.max_entry_size = 16;
        tc_must(validate_bytes(abuf, asize, &lim) == BH_ZIP_ERR_LIMIT, "entry size limit");

        bh_zip_limits_default(&lim);
        lim.max_total_uncompressed = 32;
        tc_must(validate_bytes(abuf, asize, &lim) == BH_ZIP_ERR_LIMIT, "total size limit");

        bh_zip_limits_default(&lim);
        lim.max_filename_length = 3;
        tc_must(validate_bytes(abuf, asize, &lim) == BH_ZIP_ERR_LIMIT, "filename limit");

        bh_zip_limits_default(&lim);
        lim.max_path_depth = 0;
        tc_must(validate_bytes(abuf, asize, &lim) == BH_ZIP_ERR_LIMIT, "path depth limit");

        /* Work budget exhaustion on a valid deflated entry. */
        bh_zip_t zip;
        tc_must(bh_zip_init(&zip, io, NULL, entries, MAX_ENTRIES, name_buf, sizeof(name_buf)) == BH_ZIP_OK,
                "limit init");
        tc_must(bh_zip_validate(&zip) == BH_ZIP_OK, "limit validate");
        const bh_zip_entry_t *e = bh_zip_find(&zip, "deflated.bin", 12);
        tc_must(e != NULL, "find deflated");
        size_t cap = (size_t)e->uncompressed_size;
        unsigned char *dst = (unsigned char *)malloc(cap);
        tc_must(dst != NULL, "limit dst");
        /* Re-init with tiny work budget. */
        bh_zip_limits_default(&lim);
        lim.max_work = 8;
        bh_zip_t zip2;
        tc_must(bh_zip_init(&zip2, io, &lim, entries, MAX_ENTRIES, name_buf, sizeof(name_buf)) == BH_ZIP_OK,
                "budget init");
        tc_must(bh_zip_validate(&zip2) == BH_ZIP_OK, "budget validate");
        const bh_zip_entry_t *e2 = bh_zip_find(&zip2, "deflated.bin", 12);
        tc_must(e2 != NULL, "budget find");
        size_t got = 0;
        bh_zip_status_t st = bh_zip_read_entry(&zip2, e2, dst, cap, &ws, &got);
        tc_must(st == BH_ZIP_ERR_BUDGET, "work budget in zip read");
        bh_zip_close(&zip);
        bh_zip_close(&zip2);
        free(dst);
        free(abuf);
    }

    /* 100,000 deterministic malformed-input iterations:
       60,000 mutated ZIP archives and 40,000 malformed DEFLATE streams. */
    {
        tc_join(path, sizeof(path), argv[1], "/valid/basic_mixed/archive.zip");
        size_t seed_size = 0;
        unsigned char *seed = tc_read_file(path, &seed_size);
        unsigned char work[8192];
        if (seed_size > sizeof(work)) seed_size = sizeof(work);
        memcpy(work, seed, seed_size);
        unsigned char dst[1024];
        unsigned long zip_iters = 60000, def_iters = 40000;

        for (unsigned long it = 0; it < zip_iters; it++) {
            size_t len = seed_size;
            size_t mutations = 1 + (rng_next() % 8u);
            for (size_t m = 0; m < mutations; m++) {
                unsigned mode = rng_next() % 4u;
                if (mode == 0 && len > 0) {
                    work[rng_next() % len] ^= (unsigned char)(rng_next() & 0xFFu);
                } else if (mode == 1 && len > 1) {
                    len = 1 + (rng_next() % (unsigned)(len - 1));
                } else if (mode == 2 && len > 0) {
                    work[rng_next() % len] = (unsigned char)(rng_next() & 0xFFu);
                } else if (mode == 3 && len < sizeof(work)) {
                    work[len++] = (unsigned char)(rng_next() & 0xFFu);
                }
            }
            static bh_zip_entry_t entries[16];
            static char name_buf[2048];
            bh_zip_mem_ctx_t mctx;
            bh_zip_io_t io;
            bh_zip_io_memory_init(&io, &mctx, work, len);
            bh_zip_t zip;
            bh_zip_status_t st = bh_zip_init(&zip, io, NULL, entries, 16,
                                             name_buf, sizeof(name_buf));
            if (st == BH_ZIP_OK) {
                st = bh_zip_validate(&zip);
                if (st == BH_ZIP_OK) {
                    for (uint32_t k = 0; k < bh_zip_entry_count(&zip) && k < 3; k++) {
                        const bh_zip_entry_t *e = bh_zip_entry_at(&zip, k);
                        size_t got = 0;
                        (void)bh_zip_read_entry(&zip, e, dst, sizeof(dst), &ws, &got);
                    }
                }
                bh_zip_close(&zip);
            }
            if ((it & 0x3FFFu) == 0x3FFFu) {
                /* Keep the mutation source fresh. */
                memcpy(work, seed, seed_size);
            }
        }

        for (unsigned long it = 0; it < def_iters; it++) {
            size_t len = rng_next() % 129u;
            for (size_t j = 0; j < len; j++) work[j] = (unsigned char)(rng_next() & 0xFFu);
            bh_deflate_limits_t dl;
            memset(&dl, 0, sizeof(dl));
            dl.max_work = 20000;
            bh_deflate_result_t res;
            (void)bh_deflate_inflate_raw(work, len, dst, sizeof(dst), &dl, &ws, &res);
        }
        printf("malformed fuzz iterations: %lu zip + %lu deflate = %lu PASSED\n",
               zip_iters, def_iters, zip_iters + def_iters);
        free(seed);
    }
    return 0;
}
