/* SPDX-License-Identifier: MIT */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zip.h"
#include "deflate.h"
#include "test_common.h"

#define THREADS 8
#define ITERS 120

static unsigned char *g_archive = NULL;
static size_t g_archive_size = 0;
static unsigned char *g_expected = NULL;
static size_t g_expected_size = 0;
static unsigned char *g_corpus = NULL;
static size_t g_corpus_size = 0;
static uint32_t g_corpus_count = 0;

static uint32_t rd32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

typedef struct {
    int index;
    int failures;
    int deflate_cases;
} thread_arg_t;

static void *worker(void *varg) {
    thread_arg_t *arg = (thread_arg_t *)varg;
    bh_deflate_workspace_t ws;
    static _Thread_local bh_zip_entry_t entries[32];
    static _Thread_local char name_buf[8192];
    static _Thread_local unsigned char out[8192];

    for (int it = 0; it < ITERS; it++) {
        bh_zip_mem_ctx_t mctx;
        bh_zip_io_t io;
        bh_zip_io_memory_init(&io, &mctx, g_archive, g_archive_size);
        bh_zip_t zip;
        if (bh_zip_init(&zip, io, NULL, entries, 32, name_buf, sizeof(name_buf)) != BH_ZIP_OK) {
            arg->failures++;
            continue;
        }
        if (bh_zip_validate(&zip) != BH_ZIP_OK) {
            arg->failures++;
            bh_zip_close(&zip);
            continue;
        }
        size_t got = 0;
        bh_zip_status_t st = bh_zip_read_entry_by_name(&zip, "deflated.bin", 12,
                                                       out, sizeof(out), &ws, &got);
        if (st != BH_ZIP_OK || got != g_expected_size ||
            memcmp(out, g_expected, g_expected_size) != 0) {
            arg->failures++;
        }
        bh_zip_close(&zip);
    }

    /* Independent raw DEFLATE decodes in parallel, each with its own workspace. */
    size_t pos = 8;
    unsigned char *dst = (unsigned char *)malloc(1024);
    if (dst == NULL) {
        arg->failures++;
        return NULL;
    }
    for (uint32_t i = 0; i < g_corpus_count; i++) {
        if ((i % (uint32_t)THREADS) != (uint32_t)arg->index) {
            /* still advance pos below */
        }
        uint32_t raw_len = rd32(g_corpus + pos);
        uint32_t comp_len = rd32(g_corpus + pos + 4);
        pos += 8;
        const unsigned char *raw = g_corpus + pos;
        const unsigned char *comp = g_corpus + pos + raw_len;
        pos += (size_t)raw_len + comp_len;
        if ((i % (uint32_t)THREADS) != (uint32_t)arg->index) continue;
        bh_deflate_result_t res;
        bh_image_status_t st = bh_deflate_inflate_raw(comp, comp_len, dst,
                                                      raw_len ? raw_len : 1u,
                                                      NULL, &ws, &res);
        if (st != BH_IMAGE_OK || res.out_size != raw_len || res.in_consumed != comp_len ||
            (raw_len > 0 && memcmp(dst, raw, raw_len) != 0)) {
            arg->failures++;
        }
        arg->deflate_cases++;
    }
    free(dst);
    return NULL;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <fixture-dir>\n", argv[0]);
        return 2;
    }
    char path[512];
    tc_join(path, sizeof(path), argv[1], "/valid/basic_mixed/archive.zip");
    g_archive = tc_read_file(path, &g_archive_size);
    tc_join(path, sizeof(path), argv[1], "/valid/basic_mixed/expected/deflated.bin");
    g_expected = tc_read_file(path, &g_expected_size);
    tc_join(path, sizeof(path), argv[1], "/deflate_corpus.bin");
    g_corpus = tc_read_file(path, &g_corpus_size);
    tc_must(g_corpus_size >= 8 && rd32(g_corpus) == 0x44464C54u, "corpus magic");
    g_corpus_count = rd32(g_corpus + 4);

    pthread_t threads[THREADS];
    thread_arg_t args[THREADS];
    for (int i = 0; i < THREADS; i++) {
        args[i].index = i;
        args[i].failures = 0;
        args[i].deflate_cases = 0;
        tc_must(pthread_create(&threads[i], NULL, worker, &args[i]) == 0, "pthread_create");
    }
    int failures = 0, cases = 0;
    for (int i = 0; i < THREADS; i++) {
        tc_must(pthread_join(threads[i], NULL) == 0, "pthread_join");
        failures += args[i].failures;
        cases += args[i].deflate_cases;
    }
    tc_must(failures == 0, "parallel decode failures");
    tc_must((uint32_t)cases == g_corpus_count, "parallel corpus coverage");
    printf("parallel decode: %d threads, %d zip iterations, %d deflate cases PASSED\n",
           THREADS, THREADS * ITERS, cases);
    free(g_archive);
    free(g_expected);
    free(g_corpus);
    return 0;
}
