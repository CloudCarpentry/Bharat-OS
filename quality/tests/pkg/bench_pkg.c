/* SPDX-License-Identifier: MIT */
/* Host performance and temporary-memory measurements for BH-PKG-P0-001B. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "pkg.h"
#include "../zip/test_common.h"

#define ZE_CAP 256u
#define NAME_CAP 32768u
#define MANIFEST_CAP (80u * 1024u)
#define ENTRY_CAP (128u * 1024u)

static double now_sec(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <fixture-dir>\n", argv[0]);
        return 2;
    }
    char cdir[512], apath[512], mpath[512];
    tc_join(cdir, sizeof(cdir), argv[1], "/valid/native_x86_64");
    tc_join(apath, sizeof(apath), cdir, "/package.zip");
    tc_join(mpath, sizeof(mpath), cdir, "/manifest.json");

    size_t psize = 0, msize = 0;
    unsigned char *pkg = tc_read_file(apath, &psize);
    unsigned char *man = tc_read_file(mpath, &msize);

    bh_zip_entry_t *entries = (bh_zip_entry_t *)malloc(ZE_CAP * sizeof(bh_zip_entry_t));
    char *names = (char *)malloc(NAME_CAP);
    uint8_t *manifest_buf = (uint8_t *)malloc(MANIFEST_CAP);
    uint8_t *entry_buf = (uint8_t *)malloc(ENTRY_CAP);
    bh_deflate_workspace_t *dws = (bh_deflate_workspace_t *)malloc(sizeof(*dws));
    bh_pkg_result_t *res = (bh_pkg_result_t *)malloc(sizeof(*res));
    bh_pkg_manifest_t *parsed = (bh_pkg_manifest_t *)malloc(sizeof(*parsed));
    if (!entries || !names || !manifest_buf || !entry_buf || !dws || !res || !parsed) {
        fprintf(stderr, "allocation failed\n");
        return 1;
    }
    bh_pkg_workspace_t ws;
    ws.zip_entries = entries;
    ws.zip_entry_cap = ZE_CAP;
    ws.zip_name_buf = names;
    ws.zip_name_buf_cap = NAME_CAP;
    ws.manifest_buf = manifest_buf;
    ws.manifest_buf_cap = MANIFEST_CAP;
    ws.entry_buf = entry_buf;
    ws.entry_buf_cap = ENTRY_CAP;
    ws.deflate_ws = dws;

    /* Measure parsing cost (manifest only). */
    const unsigned long parse_iters = 200000;
    double t0 = now_sec();
    bh_pkg_status_t st = BH_PKG_OK;
    for (unsigned long i = 0; i < parse_iters; i++) {
        st = bh_pkg_manifest_parse(man, msize, 16, parsed);
        if (st != BH_PKG_OK) break;
    }
    double t1 = now_sec();
    if (st != BH_PKG_OK) {
        fprintf(stderr, "manifest parse failed: %s\n", bh_pkg_status_string(st));
        return 1;
    }
    double parse_us = (t1 - t0) * 1e6 / (double)parse_iters;

    /* Measure full package validation throughput. */
    const unsigned long val_iters = 50000;
    t0 = now_sec();
    for (unsigned long i = 0; i < val_iters; i++) {
        st = bh_pkg_validate(pkg, psize, NULL, &ws, res);
        if (st != BH_PKG_OK) break;
    }
    t1 = now_sec();
    if (st != BH_PKG_OK) {
        fprintf(stderr, "package validation failed: %s\n", bh_pkg_status_string(st));
        return 1;
    }
    double val_us = (t1 - t0) * 1e6 / (double)val_iters;
    double pkg_per_s = (double)val_iters / (t1 - t0);
    double mb_per_s = ((double)psize * (double)val_iters) / (t1 - t0) / (1024.0 * 1024.0);

    size_t temp = ZE_CAP * sizeof(bh_zip_entry_t) + NAME_CAP + MANIFEST_CAP +
                  ENTRY_CAP + sizeof(bh_deflate_workspace_t) +
                  sizeof(bh_pkg_result_t) + sizeof(bh_pkg_manifest_t);
    printf("pkg measurements (host, fixture native_x86_64 %zu bytes):\n", psize);
    printf("  manifest parse cost: %.3f us per manifest (%.0f parses/s)\n",
           parse_us, 1e6 / parse_us);
    printf("  full validation: %.3f us per package (%.0f packages/s, %.1f MB/s)\n",
           val_us, pkg_per_s, mb_per_s);
    printf("  temporary memory: %zu bytes (zip entries %zu, names %u, manifest %u, entry %u, workspace %zu, result %zu)\n",
           temp, ZE_CAP * sizeof(bh_zip_entry_t), NAME_CAP, MANIFEST_CAP, ENTRY_CAP,
           sizeof(bh_deflate_workspace_t), sizeof(bh_pkg_result_t));
    printf("  struct sizes: bh_pkg_manifest_t=%zu bh_pkg_result_t=%zu bh_pkg_workspace_t=%zu\n",
           sizeof(bh_pkg_manifest_t), sizeof(bh_pkg_result_t), sizeof(bh_pkg_workspace_t));

    free(parsed);
    free(res);
    free(dws);
    free(entry_buf);
    free(manifest_buf);
    free(names);
    free(entries);
    free(pkg);
    free(man);
    return 0;
}
