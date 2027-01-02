/* SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "zip.h"
#include "deflate.h"
#include "test_common.h"

static double now_ms(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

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
    tc_join(path, sizeof(path), argv[1], "/valid/apk_like/archive.zip");
    size_t apk_size = 0;
    unsigned char *apk = tc_read_file(path, &apk_size);

    bh_zip_mem_ctx_t mctx;
    bh_zip_io_t io;
    bh_zip_io_memory_init(&io, &mctx, apk, apk_size);
    static bh_zip_entry_t entries[128];
    static char name_buf[16384];
    bh_deflate_workspace_t ws;
    static unsigned char out[65536];

    const int init_iters = 5000;
    double t0 = now_ms();
    for (int i = 0; i < init_iters; i++) {
        bh_zip_t zip;
        if (bh_zip_init(&zip, io, NULL, entries, 128, name_buf, sizeof(name_buf)) != BH_ZIP_OK ||
            bh_zip_validate(&zip) != BH_ZIP_OK) {
            fprintf(stderr, "apk fixture validate failed\n");
            return 1;
        }
        bh_zip_close(&zip);
    }
    double t1 = now_ms();
    double init_us = (t1 - t0) * 1000.0 / init_iters;
    printf("zip_init_validate_apk_like_us=%.3f\n", init_us);
    printf("zip_init_validate_apk_like_throughput_per_s=%.1f\n", init_iters * 1000.0 / (t1 - t0));

    bh_zip_t zip;
    bh_zip_init(&zip, io, NULL, entries, 128, name_buf, sizeof(name_buf));
    if (bh_zip_validate(&zip) != BH_ZIP_OK) return 1;
    uint32_t nentries = bh_zip_entry_count(&zip);
    printf("apk_like_entries=%u\n", nentries);

    /* Enumeration throughput: iterate all entries through the public API. */
    const int enum_iters = 200000;
    unsigned long sink = 0;
    t0 = now_ms();
    for (int i = 0; i < enum_iters; i++) {
        for (uint32_t k = 0; k < nentries; k++) {
            const bh_zip_entry_t *e = bh_zip_entry_at(&zip, k);
            size_t nl = 0;
            const char *n = bh_zip_entry_name(&zip, e, &nl);
            sink += (unsigned long)nl + (n != NULL ? (unsigned char)n[0] : 0);
            sink += (unsigned long)e->uncompressed_size;
        }
    }
    t1 = now_ms();
    double enum_total = (double)enum_iters * (double)nentries;
    printf("zip_enumeration_entries_per_s=%.1f\n", enum_total * 1000.0 / (t1 - t0));
    printf("zip_enumeration_sink=%lu\n", sink);

    /* Entry lookup latency. */
    const int find_iters = 200000;
    int found = 0;
    t0 = now_ms();
    for (int i = 0; i < find_iters; i++) {
        const bh_zip_entry_t *e = bh_zip_find(&zip, "assets/model.bin", 16);
        if (e != NULL) found++;
    }
    t1 = now_ms();
    printf("zip_find_latency_us=%.3f\n", (t1 - t0) * 1000.0 / find_iters);
    tc_must(found == find_iters, "find all");

    /* Stored-entry throughput. */
    const bh_zip_entry_t *stored = bh_zip_find(&zip, "resources.arsc", 14);
    tc_must(stored != NULL, "stored entry");
    size_t stored_cap = (size_t)stored->uncompressed_size;
    const int stored_iters = 200000;
    t0 = now_ms();
    for (int i = 0; i < stored_iters; i++) {
        size_t got = 0;
        if (bh_zip_read_entry(&zip, stored, out, stored_cap, NULL, &got) != BH_ZIP_OK) {
            return 1;
        }
    }
    t1 = now_ms();
    double stored_bytes = (double)stored_iters * (double)stored_cap;
    printf("zip_stored_entry_read_us=%.3f\n", (t1 - t0) * 1000.0 / stored_iters);
    printf("zip_stored_entry_throughput_MB_s=%.2f\n",
           stored_bytes / (1024.0 * 1024.0) / ((t1 - t0) / 1000.0));

    /* DEFLATE entry throughput through the ZIP reader. */
    const bh_zip_entry_t *df = bh_zip_find(&zip, "classes.dex", 11);
    tc_must(df != NULL, "deflate entry");
    size_t df_cap = (size_t)df->uncompressed_size;
    const int df_iters = 50000;
    t0 = now_ms();
    for (int i = 0; i < df_iters; i++) {
        size_t got = 0;
        if (bh_zip_read_entry(&zip, df, out, df_cap, &ws, &got) != BH_ZIP_OK) return 1;
    }
    t1 = now_ms();
    double df_bytes = (double)df_iters * (double)df_cap;
    printf("zip_deflate_entry_read_us=%.3f\n", (t1 - t0) * 1000.0 / df_iters);
    printf("zip_deflate_entry_throughput_MB_s=%.2f\n",
           df_bytes / (1024.0 * 1024.0) / ((t1 - t0) / 1000.0));

    /* Raw DEFLATE throughput over the whole corpus (5 passes). */
    tc_join(path, sizeof(path), argv[1], "/deflate_corpus.bin");
    size_t corpus_size = 0;
    unsigned char *corpus = tc_read_file(path, &corpus_size);
    uint32_t count = rd32(corpus + 4);
    size_t pos = 8;
    double raw_total = 0;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t raw_len = rd32(corpus + pos);
        uint32_t comp_len = rd32(corpus + pos + 4);
        pos += 8 + (size_t)raw_len + comp_len;
        raw_total += raw_len;
    }
    const int passes = 5;
    size_t pos_end = 8;
    t0 = now_ms();
    for (int p = 0; p < passes; p++) {
        size_t cp = 8;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t raw_len = rd32(corpus + cp);
            uint32_t comp_len = rd32(corpus + cp + 4);
            cp += 8;
            const unsigned char *comp = corpus + cp + raw_len;
            cp += (size_t)raw_len + comp_len;
            bh_deflate_result_t res;
            bh_image_status_t st = bh_deflate_inflate_raw(comp, comp_len, out,
                                                          raw_len ? raw_len : 1u,
                                                          NULL, &ws, &res);
            if (st != BH_IMAGE_OK) return 1;
        }
    }
    t1 = now_ms();
    (void)pos_end;
    printf("raw_deflate_corpus_cases=%u\n", count);
    printf("raw_deflate_corpus_throughput_MB_s=%.2f\n",
           (raw_total * passes) / (1024.0 * 1024.0) / ((t1 - t0) / 1000.0));

    printf("sizeof_bh_zip_t=%zu\n", sizeof(bh_zip_t));
    printf("sizeof_bh_zip_entry_t=%zu\n", sizeof(bh_zip_entry_t));
    printf("sizeof_bh_deflate_workspace_t=%zu\n", sizeof(bh_deflate_workspace_t));
    printf("sizeof_bh_deflate_huff_t=%zu\n", sizeof(bh_deflate_huff_t));
    bh_zip_limits_t lim;
    bh_zip_limits_default(&lim);
    printf("default_limits entries=%u entry_size=%llu total_uncompressed=%llu work=%llu filename=%u depth=%u\n",
           lim.max_entries, (unsigned long long)lim.max_entry_size,
           (unsigned long long)lim.max_total_uncompressed,
           (unsigned long long)lim.max_work,
           lim.max_filename_length, lim.max_path_depth);

    bh_zip_close(&zip);
    free(apk);
    free(corpus);
    return 0;
}
