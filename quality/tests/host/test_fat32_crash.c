/* SPDX-License-Identifier: MIT
 * BH-FS-P0-004C host tests: deterministic power-loss qualification, write
 * ordering crash points, degraded-mode handling and randomized lifecycle.
 */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bharat/stacks/storage/fs/fat32.h"
#include "bharat/stacks/storage/fs/fat32_check.h"
#include "fat32_test_image.h"

static int g_sections = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static void section(const char *name) {
    printf("  %s...\n", name);
    g_sections++;
}

static void fill_pattern(uint8_t *buf, size_t n, uint32_t seed) {
    for (size_t i = 0; i < n; i++) {
        buf[i] = (uint8_t)(((seed * 31U) ^ (i * 17U) ^ (i >> 8)) & 0xFFU);
    }
}

static const char *README_TEXT = "existing readme\n";
#define README_LEN 16U
static const char *OTHER_TEXT = "neighbor other\n";
static uint8_t g_big[700];
static uint8_t g_new_data[700];
static uint8_t g_append_data[100];
static uint8_t g_overwrite_data[500];
static uint8_t g_frag1[600];
static uint8_t g_frag2[600];
static uint8_t g_frag_append[600];
static uint8_t g_rep_chunk[200];
static uint8_t g_multi_a[100];
static uint8_t g_multi_b[100];
static uint8_t g_multi_a2[150];

static uint8_t g_sbuf[4096];
static uint8_t g_check_sbuf[4096];
static uint32_t g_owners[65525];
static uint64_t g_hashes[1024];

static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void neighbor_pattern(uint64_t lba, uint32_t off, uint8_t *byte) {
    int j = (int)(off & 63U);
    *byte = (uint8_t)((lba * 37U + (uint64_t)j * 13U + 5U) & 0xFFU);
}

static void build_base(fat_img_t *fi, uint64_t base_lba, uint64_t extra_cap) {
    fti_init(fi, base_lba, 512U, 1U, 520U, 65525U, 0U, extra_cap, "CRASHVOL");
    fti_add_file(fi, "README  TXT", README_TEXT, README_LEN, NULL);
    fti_add_file(fi, "OTHER   TXT", OTHER_TEXT, (uint32_t)strlen(OTHER_TEXT), NULL);
    fti_add_file(fi, "BIG     BIN", g_big, (uint32_t)sizeof(g_big), NULL);
    fti_refresh_fsinfo(fi);
    for (uint64_t s = 0; s < extra_cap; s++) {
        uint64_t lba = base_lba + (uint64_t)fi->total_sectors + s;
        uint8_t sec[512];
        for (uint32_t j = 0; j < 512U; j++) {
            neighbor_pattern(lba, j, &sec[j]);
        }
        sim_power_disk_write_persisted(&fi->disk, lba, 0U, sec, 512U);
    }
    if (base_lba > 0U) {
        uint64_t lbas[2] = {0ULL, base_lba - 1U};
        for (int k = 0; k < 2; k++) {
            uint8_t sec[512];
            for (uint32_t j = 0; j < 512U; j++) {
                neighbor_pattern(lbas[k], j, &sec[j]);
            }
            sim_power_disk_write_persisted(&fi->disk, lbas[k], 0U, sec, 512U);
        }
    }
}

/* Near-full fixture: one large valid file owns all but one free cluster. */
static void build_full_base(fat_img_t *fi) {
    fti_init(fi, 0ULL, 512U, 1U, 520U, 65525U, 0U, 16ULL, "FULLVOL");
    fti_add_file(fi, "README  TXT", README_TEXT, README_LEN, NULL);
    uint32_t start = fi->next_cluster;
    uint32_t end = fi->cluster_count;
    assert(start == 7U && end == 65525U);
    for (uint32_t c = start; c < end; c++) {
        fti_set_fat(fi, c, c + 1U);
    }
    fti_set_fat(fi, end, 0x0FFFFFFFU);
    uint32_t free_cluster = fi->cluster_count + 1U;
    fti_set_fat(fi, free_cluster, 0U);
    uint64_t nclusters = (uint64_t)(end - start + 1U);
    uint32_t size = (uint32_t)(nclusters * (uint64_t)fi->bs * fi->spc);
    uint8_t entry[32];
    fti_make_entry(entry, "FULL    BIN", 0x20U, start, size);
    fti_push_root(fi, entry);
    fi->next_cluster = free_cluster;
    fi->used_clusters = fi->cluster_count - 1U;
    fti_refresh_fsinfo(fi);
    for (uint64_t s = 0; s < 16U; s++) {
        uint64_t lba = (uint64_t)fi->total_sectors + s;
        uint8_t sec[512];
        for (uint32_t j = 0; j < 512U; j++) {
            neighbor_pattern(lba, j, &sec[j]);
        }
        sim_power_disk_write_persisted(&fi->disk, lba, 0U, sec, 512U);
    }
}

static void clone_base(fat_img_t *dst, const fat_img_t *base) {
    memcpy(dst, base, sizeof(*dst));
    CHECK(sim_power_disk_clone(&dst->disk, &base->disk));
}

static bh_fat32_check_workspace_t make_check_ws(bool recommend) {
    bh_fat32_check_workspace_t ws;
    memset(&ws, 0, sizeof(ws));
    ws.sector_buf = g_check_sbuf;
    ws.sector_buf_size = sizeof(g_check_sbuf);
    ws.cluster_owner = g_owners;
    ws.cluster_capacity = 65525U;
    ws.name_hashes = g_hashes;
    ws.name_hash_capacity = 1024U;
    ws.max_chains = 4096U;
    ws.max_directories = 256U;
    ws.max_dir_entries = 16384U;
    ws.max_depth = 16U;
    ws.max_chain_steps = 0U;
    ws.recommend_repairs = recommend;
    return ws;
}

static bh_fat32_status_t check_image(fat_img_t *fi,
                                     bh_fat32_check_report_t *rep) {
    uint64_t writes_before = fi->disk.write_calls;
    uint64_t flushes_before = fi->disk.flush_calls;
    bh_block_device_t dev = sim_power_disk_device(&fi->disk);
    bh_volume_t vol;
    CHECK(bh_volume_init(&vol, &dev, fi->base_lba, fi->total_sectors, true) ==
          BH_PARTITION_OK);
    bh_fat32_check_workspace_t ws = make_check_ws(true);
    ws.volume = &vol;
    bh_fat32_status_t st = bh_fat32_check(&ws, rep);
    CHECK(fi->disk.write_calls == writes_before);
    CHECK(fi->disk.flush_calls == flushes_before);
    return st;
}

/* 0 = missing, 1 = read ok, 2 = read error. */
static int read_file_state(fat_img_t *fi, const char *path,
                           uint8_t *buf, size_t cap, size_t *out_len) {
    if (out_len) {
        *out_len = 0U;
    }
    bh_block_device_t dev = sim_power_disk_device(&fi->disk);
    bh_volume_t vol;
    if (bh_volume_init(&vol, &dev, fi->base_lba, fi->total_sectors, true) !=
        BH_PARTITION_OK) {
        return 2;
    }
    bh_fat32_t fs;
    if (bh_fat32_mount(&fs, &vol, g_sbuf, sizeof(g_sbuf)) != BH_FAT32_OK) {
        return 2;
    }
    bh_fat32_file_t *f = NULL;
    bh_fat32_status_t st = bh_fat32_open(&fs, path, &f);
    if (st == BH_FAT32_ERR_NOT_FOUND) {
        bh_fat32_unmount(&fs);
        return 0;
    }
    if (st != BH_FAT32_OK) {
        bh_fat32_unmount(&fs);
        return 2;
    }
    bh_fat32_file_info_t info;
    st = bh_fat32_file_query(&fs, f, &info);
    if (st != BH_FAT32_OK || info.size > cap) {
        bh_fat32_close(&fs, f);
        bh_fat32_unmount(&fs);
        return 2;
    }
    size_t got = 0U;
    st = bh_fat32_read(&fs, f, buf, (size_t)info.size, &got);
    if (st != BH_FAT32_OK || got != (size_t)info.size) {
        bh_fat32_close(&fs, f);
        bh_fat32_unmount(&fs);
        return 2;
    }
    if (out_len) {
        *out_len = got;
    }
    bh_fat32_close(&fs, f);
    bh_fat32_unmount(&fs);
    return 1;
}

static bool file_bytes_equal(fat_img_t *fi, const char *path,
                             const uint8_t *expect, size_t len) {
    uint8_t buf[2048];
    size_t got = 0U;
    if (read_file_state(fi, path, buf, sizeof(buf), &got) != 1) {
        return false;
    }
    if (got != len) {
        return false;
    }
    return memcmp(buf, expect, len) == 0;
}

static bool file_text_equal(fat_img_t *fi, const char *path, const char *text) {
    return file_bytes_equal(fi, path, (const uint8_t *)text, strlen(text));
}

static void verify_neighbors(fat_img_t *fi, uint64_t base_lba, uint64_t extra) {
    for (uint64_t s = 0; s < extra; s++) {
        uint64_t lba = base_lba + (uint64_t)fi->total_sectors + s;
        const uint8_t *sec = sim_power_disk_peek_persisted(&fi->disk, lba);
        CHECK(sec != NULL);
        for (uint32_t j = 0; j < 512U; j++) {
            uint8_t exp;
            neighbor_pattern(lba, j, &exp);
            CHECK(sec[j] == exp);
        }
    }
    if (base_lba > 0U) {
        uint64_t lbas[2] = {0ULL, base_lba - 1U};
        for (int k = 0; k < 2; k++) {
            const uint8_t *sec = sim_power_disk_peek_persisted(&fi->disk, lbas[k]);
            CHECK(sec != NULL);
            for (uint32_t j = 0; j < 512U; j++) {
                uint8_t exp;
                neighbor_pattern(lbas[k], j, &exp);
                CHECK(sec[j] == exp);
            }
        }
    }
}

enum {
    WL_NEW_FILE = 0,
    WL_APPEND,
    WL_OVERWRITE,
    WL_DIR_PUBLISH,
    WL_FRAGMENTED,
    WL_DISK_FULL,
    WL_REPEATED_FLUSH,
    WL_MULTI_FILE,
    WL_COUNT
};

static const char *wl_name(int wl) {
    switch (wl) {
    case WL_NEW_FILE: return "new_file";
    case WL_APPEND: return "append";
    case WL_OVERWRITE: return "overwrite";
    case WL_DIR_PUBLISH: return "dir_publish";
    case WL_FRAGMENTED: return "fragmented";
    case WL_DISK_FULL: return "disk_full";
    case WL_REPEATED_FLUSH: return "repeated_flush";
    case WL_MULTI_FILE: return "multi_file";
    default: return "?";
    }
}

static bh_fat32_status_t run_workload(fat_img_t *fi, int wl, bool *out_ok) {
    if (out_ok) {
        *out_ok = false;
    }
    uint8_t l_sbuf[4096];
    bh_block_device_t dev = sim_power_disk_device(&fi->disk);
    bh_volume_t vol;
    bh_partition_status_t pst = bh_volume_init(&vol, &dev, fi->base_lba,
                                               fi->total_sectors, false);
    if (pst != BH_PARTITION_OK) {
        return BH_FAT32_ERR_IO;
    }
    bh_fat32_t fs;
    bh_fat32_status_t st = bh_fat32_mount(&fs, &vol, l_sbuf, sizeof(l_sbuf));
    if (st != BH_FAT32_OK) {
        return st;
    }
    bool ok = true;
    bh_fat32_file_t *f = NULL;
    bh_fat32_file_t *g = NULL;
    size_t w = 0U;

    switch (wl) {
    case WL_NEW_FILE:
        st = bh_fat32_create(&fs, "/NEW.TXT", &f);
        if (st == BH_FAT32_OK) st = bh_fat32_write(&fs, f, g_new_data, sizeof(g_new_data), &w);
        if (st == BH_FAT32_OK && w != sizeof(g_new_data)) ok = false;
        if (st == BH_FAT32_OK) st = bh_fat32_sync(&fs, f);
        if (f) { bh_fat32_status_t cs = bh_fat32_close(&fs, f); if (st == BH_FAT32_OK) st = cs; }
        break;
    case WL_APPEND:
        st = bh_fat32_open(&fs, "/README.TXT", &f);
        if (st == BH_FAT32_OK) st = bh_fat32_seek(&fs, f, README_LEN);
        if (st == BH_FAT32_OK) st = bh_fat32_write(&fs, f, g_append_data, sizeof(g_append_data), &w);
        if (st == BH_FAT32_OK && w != sizeof(g_append_data)) ok = false;
        if (st == BH_FAT32_OK) st = bh_fat32_sync(&fs, f);
        if (f) { bh_fat32_status_t cs = bh_fat32_close(&fs, f); if (st == BH_FAT32_OK) st = cs; }
        break;
    case WL_OVERWRITE:
        st = bh_fat32_open(&fs, "/BIG.BIN", &f);
        if (st == BH_FAT32_OK) st = bh_fat32_write_at(&fs, f, 100U, g_overwrite_data, sizeof(g_overwrite_data), &w);
        if (st == BH_FAT32_OK && w != sizeof(g_overwrite_data)) ok = false;
        if (st == BH_FAT32_OK) st = bh_fat32_sync(&fs, f);
        if (f) { bh_fat32_status_t cs = bh_fat32_close(&fs, f); if (st == BH_FAT32_OK) st = cs; }
        break;
    case WL_DIR_PUBLISH:
        st = bh_fat32_create(&fs, "/PUB.TXT", &f);
        if (st == BH_FAT32_OK) st = bh_fat32_sync(&fs, f);
        if (f) { bh_fat32_status_t cs = bh_fat32_close(&fs, f); if (st == BH_FAT32_OK) st = cs; }
        break;
    case WL_FRAGMENTED:
        st = bh_fat32_create(&fs, "/FRAG.TXT", &f);
        if (st == BH_FAT32_OK) st = bh_fat32_create(&fs, "/FRAG2.TXT", &g);
        if (st == BH_FAT32_OK) st = bh_fat32_write(&fs, f, g_frag1, sizeof(g_frag1), &w);
        if (st == BH_FAT32_OK) st = bh_fat32_write(&fs, g, g_frag2, sizeof(g_frag2), &w);
        if (st == BH_FAT32_OK) st = bh_fat32_write_at(&fs, f, 600U, g_frag_append, sizeof(g_frag_append), &w);
        if (st == BH_FAT32_OK) st = bh_fat32_sync(&fs, f);
        if (st == BH_FAT32_OK) st = bh_fat32_sync(&fs, g);
        if (f && st == BH_FAT32_OK) st = bh_fat32_close(&fs, f);
        if (g && st == BH_FAT32_OK) st = bh_fat32_close(&fs, g);
        break;
    case WL_DISK_FULL:
        st = bh_fat32_create(&fs, "/FILL.TXT", &f);
        if (st == BH_FAT32_OK) {
            w = 0U;
            st = bh_fat32_write(&fs, f, g_new_data, sizeof(g_new_data), &w);
            if (st == BH_FAT32_ERR_NO_SPACE && w > 0U && w < sizeof(g_new_data)) {
                ok = true;
            } else {
                ok = false;
            }
            bh_fat32_status_t sst = bh_fat32_sync(&fs, f);
            if (st == BH_FAT32_ERR_NO_SPACE) st = sst;
            bh_fat32_status_t cs = bh_fat32_close(&fs, f);
            if (st == BH_FAT32_OK) st = cs;
        }
        break;
    case WL_REPEATED_FLUSH:
        st = bh_fat32_create(&fs, "/REP.TXT", &f);
        for (int i = 0; i < 3 && st == BH_FAT32_OK; i++) {
            w = 0U;
            st = bh_fat32_write(&fs, f, g_rep_chunk, sizeof(g_rep_chunk), &w);
            if (st == BH_FAT32_OK && w != sizeof(g_rep_chunk)) ok = false;
            if (st == BH_FAT32_OK) st = bh_fat32_flush(&fs, f);
        }
        if (f && st == BH_FAT32_OK) st = bh_fat32_close(&fs, f);
        break;
    case WL_MULTI_FILE:
        st = bh_fat32_create(&fs, "/A.TXT", &f);
        if (st == BH_FAT32_OK) st = bh_fat32_create(&fs, "/B.TXT", &g);
        if (st == BH_FAT32_OK) st = bh_fat32_write(&fs, f, g_multi_a, sizeof(g_multi_a), &w);
        if (st == BH_FAT32_OK) st = bh_fat32_write(&fs, g, g_multi_b, sizeof(g_multi_b), &w);
        if (st == BH_FAT32_OK) st = bh_fat32_write_at(&fs, f, 100U, g_multi_a2, sizeof(g_multi_a2), &w);
        if (st == BH_FAT32_OK) st = bh_fat32_sync(&fs, f);
        if (st == BH_FAT32_OK) st = bh_fat32_sync(&fs, g);
        if (f && st == BH_FAT32_OK) st = bh_fat32_close(&fs, f);
        if (g && st == BH_FAT32_OK) st = bh_fat32_close(&fs, g);
        break;
    default:
        ok = false;
        st = BH_FAT32_ERR_INVALID_ARGUMENT;
        break;
    }
    bh_fat32_unmount(&fs);
    if (out_ok) {
        *out_ok = ok;
    }
    return st;
}

typedef struct {
    uint32_t crash_points;
    uint32_t clean;
    uint32_t degraded;
    uint32_t corrupt;
    uint32_t incomplete;
    uint32_t resource;
    uint32_t io_error;
    uint32_t target_unreadable;
    uint32_t recovery_required;
    uint32_t write_boundaries;
    uint32_t flush_boundaries;
} crash_stats_t;

static void verify_unrelated_and_target(fat_img_t *fi, int wl,
                                        crash_stats_t *stats) {
    if (wl == WL_DISK_FULL) {
        CHECK(file_text_equal(fi, "/README.TXT", README_TEXT));
    } else {
        if (wl != WL_APPEND) {
            CHECK(file_text_equal(fi, "/README.TXT", README_TEXT));
        }
        CHECK(file_text_equal(fi, "/OTHER.TXT", OTHER_TEXT));
        if (wl != WL_OVERWRITE) {
            CHECK(file_bytes_equal(fi, "/BIG.BIN", g_big, sizeof(g_big)));
        }
    }

    uint8_t buf[2048];
    size_t got = 0U;
    switch (wl) {
    case WL_NEW_FILE:
    case WL_DISK_FULL: {
        int rs = read_file_state(fi, "/NEW.TXT", buf, sizeof(buf), &got);
        if (wl == WL_DISK_FULL) {
            rs = read_file_state(fi, "/FILL.TXT", buf, sizeof(buf), &got);
        }
        if (rs == 2) {
            stats->target_unreadable++;
            stats->recovery_required++;
        } else if (rs == 1) {
            if (wl == WL_NEW_FILE) {
                CHECK(got == 0U || got == sizeof(g_new_data));
                if (got == sizeof(g_new_data)) {
                    CHECK(memcmp(buf, g_new_data, got) == 0);
                }
            } else {
                CHECK(got == 0U || got == 512U);
                if (got == 512U) {
                    CHECK(memcmp(buf, g_new_data, 512U) == 0);
                }
            }
        }
        break;
    }
    case WL_APPEND: {
        int rs = read_file_state(fi, "/README.TXT", buf, sizeof(buf), &got);
        if (rs == 2) {
            stats->target_unreadable++;
            stats->recovery_required++;
        } else if (rs == 1) {
            if (got == README_LEN) {
                CHECK(memcmp(buf, README_TEXT, README_LEN) == 0);
            } else {
                CHECK(got == README_LEN + sizeof(g_append_data));
                CHECK(memcmp(buf, README_TEXT, README_LEN) == 0);
                CHECK(memcmp(buf + README_LEN, g_append_data,
                             sizeof(g_append_data)) == 0);
            }
        } else {
            /* README already existed; a missing entry is not acceptable. */
            CHECK(false);
        }
        break;
    }
    case WL_OVERWRITE: {
        int rs = read_file_state(fi, "/BIG.BIN", buf, sizeof(buf), &got);
        CHECK(rs == 1);
        CHECK(got == sizeof(g_big));
        CHECK(memcmp(buf, g_big, 100U) == 0);
        CHECK(memcmp(buf + 600U, g_big + 600U,
                     sizeof(g_big) - 600U) == 0);
        break;
    }
    case WL_DIR_PUBLISH: {
        int rs = read_file_state(fi, "/PUB.TXT", buf, sizeof(buf), &got);
        if (rs == 1) {
            CHECK(got == 0U);
        } else if (rs == 2) {
            stats->target_unreadable++;
            stats->recovery_required++;
        }
        break;
    }
    case WL_FRAGMENTED: {
        int rs = read_file_state(fi, "/FRAG.TXT", buf, sizeof(buf), &got);
        if (rs == 2) {
            stats->target_unreadable++;
            stats->recovery_required++;
        } else if (rs == 1) {
            CHECK(got == 0U || got == 1200U);
            if (got == 1200U) {
                CHECK(memcmp(buf, g_frag1, sizeof(g_frag1)) == 0);
                CHECK(memcmp(buf + 600U, g_frag_append,
                             sizeof(g_frag_append)) == 0);
            }
        }
        rs = read_file_state(fi, "/FRAG2.TXT", buf, sizeof(buf), &got);
        if (rs == 2) {
            stats->target_unreadable++;
            stats->recovery_required++;
        } else if (rs == 1) {
            CHECK(got == 0U || got == sizeof(g_frag2));
            if (got == sizeof(g_frag2)) {
                CHECK(memcmp(buf, g_frag2, sizeof(g_frag2)) == 0);
            }
        }
        break;
    }
    case WL_REPEATED_FLUSH: {
        int rs = read_file_state(fi, "/REP.TXT", buf, sizeof(buf), &got);
        if (rs == 2) {
            stats->target_unreadable++;
            stats->recovery_required++;
        } else if (rs == 1) {
            CHECK(got == 0U || got == 200U || got == 400U || got == 600U);
            size_t chunks = got / 200U;
            for (size_t c = 0; c < chunks; c++) {
                CHECK(memcmp(buf + c * 200U, g_rep_chunk, 200U) == 0);
            }
        }
        break;
    }
    case WL_MULTI_FILE: {
        int rs = read_file_state(fi, "/A.TXT", buf, sizeof(buf), &got);
        if (rs == 1) {
            CHECK(got == 0U || got == 100U || got == 250U);
            if (got == 100U || got == 250U) {
                CHECK(memcmp(buf, g_multi_a, 100U) == 0);
            }
            if (got == 250U) {
                CHECK(memcmp(buf + 100U, g_multi_a2, 150U) == 0);
            }
        } else if (rs == 2) {
            stats->target_unreadable++;
            stats->recovery_required++;
        }
        rs = read_file_state(fi, "/B.TXT", buf, sizeof(buf), &got);
        if (rs == 1) {
            CHECK(got == 0U || got == 100U);
            if (got == 100U) {
                CHECK(memcmp(buf, g_multi_b, 100U) == 0);
            }
        } else if (rs == 2) {
            stats->target_unreadable++;
            stats->recovery_required++;
        }
        break;
    }
    default:
        break;
    }
}

static void crash_run_one(const fat_img_t *base, int wl, uint32_t boundary,
                          sim_power_fault_mode_t mode, uint32_t torn_bytes,
                          bool atomic_writes, bool write_cache,
                          crash_stats_t *stats) {
    fat_img_t fi;
    clone_base(&fi, base);
    fi.disk.atomic_sector_writes = atomic_writes;
    fi.disk.volatile_write_cache = write_cache;
    sim_power_disk_set_fault(&fi.disk, boundary, mode, torn_bytes);
    bool ok = false;
    (void)run_workload(&fi, wl, &ok);
    if (mode == SIM_POWER_FAULT_NONE) {
        CHECK(fi.disk.fault_triggered);
    } else if (!fi.disk.fault_triggered) {
        /* The selected fault mode does not apply to this boundary type
         * (for example a torn-write injection on a flush boundary). */
        sim_power_disk_free(&fi.disk);
        return;
    }
    if (fi.disk.crashed_by_write) stats->write_boundaries++;
    if (fi.disk.crashed_by_flush) stats->flush_boundaries++;
    sim_power_disk_power_loss(&fi.disk);
    sim_power_disk_restart(&fi.disk);

    verify_neighbors(&fi, base->base_lba,
                     base->disk.capacity - base->base_lba - base->total_sectors);
    verify_unrelated_and_target(&fi, wl, stats);

    bh_fat32_check_report_t rep;
    CHECK(check_image(&fi, &rep) == BH_FAT32_OK);
    stats->crash_points++;
    switch (rep.result) {
    case BH_FAT32_CHECK_CLEAN: stats->clean++; break;
    case BH_FAT32_CHECK_DEGRADED: stats->degraded++; break;
    case BH_FAT32_CHECK_CORRUPT: stats->corrupt++; break;
    case BH_FAT32_CHECK_INCOMPLETE_SCAN: stats->incomplete++; break;
    case BH_FAT32_CHECK_RESOURCE_LIMIT: stats->resource++; break;
    case BH_FAT32_CHECK_IO_ERROR: stats->io_error++; break;
    default: break;
    }
    CHECK(rep.result != BH_FAT32_CHECK_IO_ERROR);
    CHECK(rep.result != BH_FAT32_CHECK_RESOURCE_LIMIT);
    CHECK(rep.result != BH_FAT32_CHECK_INCOMPLETE_SCAN);
    CHECK(rep.cross_linked_chains == 0U);
    CHECK(rep.invalid_fat_entries == 0U);
    CHECK(rep.invalid_root_refs == 0U);
    CHECK(rep.duplicate_names == 0U);
    if (rep.result != BH_FAT32_CHECK_CLEAN) {
        stats->recovery_required++;
        CHECK(rep.recovery.manual_repair_required);
    } else {
        CHECK(!rep.recovery.manual_repair_required);
    }
    sim_power_disk_free(&fi.disk);
}

static uint32_t baseline_boundaries(const fat_img_t *base, int wl,
                                    bool *out_ok) {
    fat_img_t fi;
    clone_base(&fi, base);
    fi.disk.volatile_write_cache = true;
    bool ok = false;
    bh_fat32_status_t st = run_workload(&fi, wl, &ok);
    if (out_ok) *out_ok = ok;
    CHECK(st == BH_FAT32_OK || wl == WL_DISK_FULL);
    CHECK(ok);
    bh_fat32_check_report_t rep;
    CHECK(check_image(&fi, &rep) == BH_FAT32_OK);
    if (rep.result != BH_FAT32_CHECK_CLEAN) {
        fprintf(stderr, "baseline %s result=%s issues=0x%x files=%u orphans=%u size=%u mirror=%u fsinfo=%d\n",
                wl_name(wl), bh_fat32_check_result_name(rep.result), rep.issues,
                rep.files_checked, rep.orphan_clusters,
                rep.size_chain_mismatches, rep.mirror_mismatch_sectors,
                (int)rep.fsinfo_counter_mismatch);
    }
    CHECK(rep.result == BH_FAT32_CHECK_CLEAN);
    crash_stats_t tmp;
    memset(&tmp, 0, sizeof(tmp));
    verify_unrelated_and_target(&fi, wl, &tmp);
    uint32_t n = (uint32_t)fi.disk.observed_boundaries;
    CHECK(n > 0U);
    sim_power_disk_free(&fi.disk);
    return n;
}

static void test_exhaustive_crash_points(void) {
    section("exhaustive crash points for bounded write workloads");
    fat_img_t base;
    build_base(&base, 0ULL, 64ULL);
    fat_img_t full_base;
    build_full_base(&full_base);

    crash_stats_t stats;
    memset(&stats, 0, sizeof(stats));

    for (int wl = 0; wl < WL_COUNT; wl++) {
        const fat_img_t *use_base = (wl == WL_DISK_FULL) ? &full_base : &base;
        bool base_ok = false;
        uint32_t n = baseline_boundaries(use_base, wl, &base_ok);
        printf("    %s: %u write/flush boundaries\n", wl_name(wl), n);
        for (uint32_t k = 1; k <= n; k++) {
            /* Volatile write cache: power loss discards unflushed writes. */
            crash_run_one(use_base, wl, k, SIM_POWER_FAULT_NONE, 0U,
                          true, true, &stats);
        }
    }

    /* Write-through device assumption exposes metadata write ordering. */
    static const int wt_workloads[] = {
        WL_NEW_FILE, WL_APPEND, WL_FRAGMENTED, WL_MULTI_FILE, WL_DISK_FULL
    };
    for (size_t i = 0; i < sizeof(wt_workloads) / sizeof(wt_workloads[0]); i++) {
        int wl = wt_workloads[i];
        const fat_img_t *use_base = (wl == WL_DISK_FULL) ? &full_base : &base;
        bool ok = false;
        uint32_t n = baseline_boundaries(use_base, wl, &ok);
        for (uint32_t k = 1; k <= n; k++) {
            crash_run_one(use_base, wl, k, SIM_POWER_FAULT_NONE, 0U,
                          true, false, &stats);
        }
    }

    printf("    crash_points=%u clean=%u degraded=%u corrupt=%u "
           "target_unreadable=%u recovery_required=%u\n",
           stats.crash_points, stats.clean, stats.degraded, stats.corrupt,
           stats.target_unreadable, stats.recovery_required);
    printf("    crash boundaries observed: write=%u flush=%u\n",
           stats.write_boundaries, stats.flush_boundaries);
    CHECK(stats.crash_points > 0U);
    CHECK(stats.clean > 0U);
    CHECK(stats.degraded + stats.corrupt > 0U);
    CHECK(stats.io_error == 0U);

    sim_power_disk_free(&base.disk);
    sim_power_disk_free(&full_base.disk);
}

static void test_fault_injection_modes(void) {
    section("failed writes, torn writes, failed flushes, removal and restart");
    fat_img_t base;
    build_base(&base, 2048ULL, 32ULL);

    /* Failed write in write-through mode persists the previous sector; the
     * filesystem enters degraded mode and rejects further writes. */
    {
        fat_img_t fi;
        clone_base(&fi, &base);
        fi.disk.volatile_write_cache = false;
        fi.disk.atomic_sector_writes = true;
        bh_block_device_t dev = sim_power_disk_device(&fi.disk);
        bh_volume_t vol;
        CHECK(bh_volume_init(&vol, &dev, fi.base_lba, fi.total_sectors, false) ==
              BH_PARTITION_OK);
        bh_fat32_t fs;
        CHECK(bh_fat32_mount(&fs, &vol, g_sbuf, sizeof(g_sbuf)) == BH_FAT32_OK);
        sim_power_disk_set_fault(&fi.disk, 1U, SIM_POWER_FAULT_FAIL_WRITE, 0U);
        bh_fat32_file_t *f = NULL;
        bh_fat32_status_t st = bh_fat32_create(&fs, "/FAIL.TXT", &f);
        CHECK(st == BH_FAT32_ERR_IO);
        CHECK(bh_fat32_is_degraded(&fs));
        size_t w = 0U;
        bh_fat32_status_t wst = bh_fat32_write(&fs, f, "x", 1U, &w);
        CHECK(wst == BH_FAT32_ERR_DEGRADED ||
              wst == BH_FAT32_ERR_INVALID_ARGUMENT);
        CHECK(fi.disk.fault_triggered);
        bh_fat32_unmount(&fs);
        sim_power_disk_power_loss(&fi.disk);
        sim_power_disk_restart(&fi.disk);
        verify_neighbors(&fi, base.base_lba,
                         fi.disk.capacity - fi.base_lba - fi.total_sectors);
        CHECK(file_text_equal(&fi, "/README.TXT", README_TEXT));
        bh_fat32_check_report_t rep;
        CHECK(check_image(&fi, &rep) == BH_FAT32_OK);
        CHECK(rep.result == BH_FAT32_CHECK_CLEAN);
        sim_power_disk_free(&fi.disk);
    }

    /* Failed flush: sync returns IO error, degraded mode latches. */
    {
        fat_img_t fi;
        clone_base(&fi, &base);
        bh_block_device_t dev = sim_power_disk_device(&fi.disk);
        bh_volume_t vol;
        CHECK(bh_volume_init(&vol, &dev, fi.base_lba, fi.total_sectors, false) ==
              BH_PARTITION_OK);
        bh_fat32_t fs;
        CHECK(bh_fat32_mount(&fs, &vol, g_sbuf, sizeof(g_sbuf)) == BH_FAT32_OK);
        bh_fat32_file_t *f = NULL;
        CHECK(bh_fat32_create(&fs, "/FL.TXT", &f) == BH_FAT32_OK);
        size_t w = 0U;
        CHECK(bh_fat32_write(&fs, f, g_new_data, 100U, &w) == BH_FAT32_OK);
        /* Reset counter relative to now: next flush is boundary 1. */
        sim_power_disk_set_fault(&fi.disk, 1U, SIM_POWER_FAULT_FAIL_FLUSH, 0U);
        CHECK(bh_fat32_sync(&fs, f) == BH_FAT32_ERR_IO);
        CHECK(bh_fat32_is_degraded(&fs));
        CHECK(bh_fat32_sync(&fs, f) == BH_FAT32_ERR_DEGRADED);
        CHECK(bh_fat32_flush_volume(&fs) == BH_FAT32_ERR_DEGRADED);
        CHECK(fi.disk.fault_triggered && fi.disk.crashed_by_flush);
        bh_fat32_unmount(&fs);
        sim_power_disk_power_loss(&fi.disk);
        sim_power_disk_restart(&fi.disk);
        verify_neighbors(&fi, base.base_lba,
                         fi.disk.capacity - fi.base_lba - fi.total_sectors);
        CHECK(file_text_equal(&fi, "/README.TXT", README_TEXT));
        bh_fat32_check_report_t rep;
        CHECK(check_image(&fi, &rep) == BH_FAT32_OK);
        CHECK(rep.result != BH_FAT32_CHECK_IO_ERROR);
        sim_power_disk_free(&fi.disk);
    }

    /* Unexpected device removal and stale volume after restart. */
    {
        fat_img_t fi;
        clone_base(&fi, &base);
        bh_block_device_t dev = sim_power_disk_device(&fi.disk);
        bh_volume_t vol;
        CHECK(bh_volume_init(&vol, &dev, fi.base_lba, fi.total_sectors, false) ==
              BH_PARTITION_OK);
        bh_fat32_t fs;
        CHECK(bh_fat32_mount(&fs, &vol, g_sbuf, sizeof(g_sbuf)) == BH_FAT32_OK);
        sim_power_disk_set_fault(&fi.disk, 1U, SIM_POWER_FAULT_REMOVE_DEVICE, 0U);
        bh_fat32_file_t *f = NULL;
        bh_fat32_status_t st = bh_fat32_create(&fs, "/RM.TXT", &f);
        CHECK(st == BH_FAT32_ERR_DEVICE_REMOVED || st == BH_FAT32_ERR_IO);
        CHECK(fi.disk.removed);
        dev.removed = true;
        bh_fat32_entry_t e;
        bh_fat32_status_t rst = bh_fat32_stat(&fs, "/README.TXT", &e);
        CHECK(rst == BH_FAT32_ERR_DEVICE_REMOVED ||
              rst == BH_FAT32_ERR_DEGRADED);
        bh_fat32_unmount(&fs);
        sim_power_disk_restart(&fi.disk);
        CHECK(!bh_volume_is_valid(&vol));
        verify_neighbors(&fi, base.base_lba,
                         fi.disk.capacity - fi.base_lba - fi.total_sectors);
        CHECK(file_text_equal(&fi, "/README.TXT", README_TEXT));
        bh_fat32_check_report_t rep;
        CHECK(check_image(&fi, &rep) == BH_FAT32_OK);
        CHECK(rep.result == BH_FAT32_CHECK_CLEAN);
        sim_power_disk_free(&fi.disk);
    }

    /* Torn writes: non-atomic device tears, atomic device does not. */
    {
        sim_power_disk_t d;
        sim_power_disk_init(&d, 512U, 8U);
        uint8_t oldsec[512], newsec[512];
        memset(oldsec, 0xAA, sizeof(oldsec));
        memset(newsec, 0x55, sizeof(newsec));
        sim_power_disk_write_persisted(&d, 2ULL, 0U, oldsec, 512U);

        sim_power_disk_set_fault(&d, 1U, SIM_POWER_FAULT_TORN_WRITE, 100U);
        d.atomic_sector_writes = false;
        bh_block_device_t dev = sim_power_disk_device(&d);
        CHECK(dev.write_blocks(dev.ctx, 2ULL, 1U, newsec) == BH_PARTITION_OK);
        const uint8_t *p = sim_power_disk_peek_persisted(&d, 2ULL);
        CHECK(p != NULL);
        for (int i = 0; i < 100; i++) CHECK(p[i] == 0x55U);
        for (int i = 100; i < 512; i++) CHECK(p[i] == 0xAAU);
        sim_power_disk_restart(&d);

        sim_power_disk_write_persisted(&d, 2ULL, 0U, oldsec, 512U);
        sim_power_disk_set_fault(&d, 1U, SIM_POWER_FAULT_TORN_WRITE, 100U);
        d.atomic_sector_writes = true;
        dev = sim_power_disk_device(&d);
        CHECK(dev.write_blocks(dev.ctx, 2ULL, 1U, newsec) == BH_PARTITION_OK);
        p = sim_power_disk_peek_persisted(&d, 2ULL);
        CHECK(p != NULL);
        for (int i = 0; i < 512; i++) CHECK(p[i] == 0x55U);
        sim_power_disk_free(&d);
    }

    /* Exhaustive torn-write sweep on a bounded workload with unrelated-file
     * and neighbor checks. Non-atomic tearing can corrupt the target entry. */
    {
        bool ok = false;
        fat_img_t base0;
        build_base(&base0, 0ULL, 16ULL);
        uint32_t n = baseline_boundaries(&base0, WL_DIR_PUBLISH, &ok);
        crash_stats_t stats;
        memset(&stats, 0, sizeof(stats));
        for (uint32_t k = 1; k <= n; k++) {
            crash_run_one(&base0, WL_DIR_PUBLISH, k,
                          SIM_POWER_FAULT_TORN_WRITE, 130U, false, false,
                          &stats);
        }
        printf("    torn-write sweep: points=%u clean=%u degraded=%u corrupt=%u\n",
               stats.crash_points, stats.clean, stats.degraded, stats.corrupt);
        CHECK(stats.crash_points > 0U);
        CHECK(stats.crash_points <= n);
        sim_power_disk_free(&base0.disk);
    }

    sim_power_disk_free(&base.disk);
}

static uint32_t lifecycle_lcg(uint64_t *state) {
    uint64_t x = *state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return (uint32_t)(x >> 16);
}

static void test_random_lifecycle(void) {
    section("20,000 randomized filesystem lifecycle operations");
    fat_img_t fi;
    fti_init(&fi, 0ULL, 512U, 1U, 520U, 65525U, 0U, 16ULL, "LIFE");
    fti_add_file(&fi, "README  TXT", README_TEXT, README_LEN, NULL);
    fti_add_file(&fi, "OTHER   TXT", OTHER_TEXT, (uint32_t)strlen(OTHER_TEXT), NULL);
    fti_add_file(&fi, "BIG     BIN", g_big, (uint32_t)sizeof(g_big), NULL);
    fti_refresh_fsinfo(&fi);

    bh_block_device_t dev = sim_power_disk_device(&fi.disk);
    bh_volume_t vol;
    CHECK(bh_volume_init(&vol, &dev, 0ULL, fi.total_sectors, false) ==
          BH_PARTITION_OK);
    bh_fat32_t fs;
    CHECK(bh_fat32_mount(&fs, &vol, g_sbuf, sizeof(g_sbuf)) == BH_FAT32_OK);

    enum { MODEL_FILES = 12, MAX_MODEL = 2048 };
    typedef struct {
        char path[24];
        bool exists;
        uint32_t size;
        uint8_t data[MAX_MODEL];
    } model_t;
    model_t m[MODEL_FILES];
    memset(m, 0, sizeof(m));
    strcpy(m[0].path, "/README.TXT");
    m[0].exists = true;
    m[0].size = README_LEN;
    memcpy(m[0].data, README_TEXT, README_LEN);
    strcpy(m[1].path, "/OTHER.TXT");
    m[1].exists = true;
    m[1].size = (uint32_t)strlen(OTHER_TEXT);
    memcpy(m[1].data, OTHER_TEXT, m[1].size);
    strcpy(m[2].path, "/BIG.BIN");
    m[2].exists = true;
    m[2].size = (uint32_t)sizeof(g_big);
    memcpy(m[2].data, g_big, m[2].size);
    for (int i = 3; i < MODEL_FILES; i++) {
        snprintf(m[i].path, sizeof(m[i].path), "/R%d.TXT", i);
    }

    uint64_t rng = 0x1234ABCD9876FEDCULL;
    uint32_t checks = 0U;
    for (uint32_t iter = 0; iter < 20000U; iter++) {
        uint32_t fi_sel = lifecycle_lcg(&rng) % MODEL_FILES;
        model_t *mf = &m[fi_sel];
        uint32_t op = lifecycle_lcg(&rng) % 6U;
        if (!mf->exists && op != 4U) {
            bh_fat32_file_t *f = NULL;
            bh_fat32_status_t st = bh_fat32_create(&fs, mf->path, &f);
            CHECK(st == BH_FAT32_OK);
            CHECK(bh_fat32_sync(&fs, f) == BH_FAT32_OK);
            CHECK(bh_fat32_close(&fs, f) == BH_FAT32_OK);
            mf->exists = true;
            mf->size = 0U;
            memset(mf->data, 0, sizeof(mf->data));
        }
        if (op == 0U || op == 1U) {
            if (!mf->exists) continue;
            bh_fat32_file_t *f = NULL;
            CHECK(bh_fat32_open(&fs, mf->path, &f) == BH_FAT32_OK);
            size_t len = 1U + (lifecycle_lcg(&rng) % 200U);
            uint32_t offset;
            if (op == 1U) {
                offset = mf->size;
            } else {
                offset = mf->size ? (lifecycle_lcg(&rng) % (mf->size + 1U)) : 0U;
            }
            if (offset + len > MAX_MODEL) {
                len = MAX_MODEL - offset;
            }
            uint8_t tmp[200];
            fill_pattern(tmp, len, iter);
            size_t w = 0U;
            bh_fat32_status_t st;
            if (op == 1U) {
                CHECK(bh_fat32_seek(&fs, f, offset) == BH_FAT32_OK);
                st = bh_fat32_write(&fs, f, tmp, len, &w);
            } else {
                st = bh_fat32_write_at(&fs, f, offset, tmp, len, &w);
            }
            CHECK(st == BH_FAT32_OK);
            CHECK(w == len);
            memcpy(mf->data + offset, tmp, len);
            if (offset + len > mf->size) {
                mf->size = offset + (uint32_t)len;
            }
            CHECK(bh_fat32_sync(&fs, f) == BH_FAT32_OK);
            CHECK(bh_fat32_close(&fs, f) == BH_FAT32_OK);
        } else if (op == 2U) {
            if (!mf->exists) continue;
            bh_fat32_file_t *f = NULL;
            CHECK(bh_fat32_open(&fs, mf->path, &f) == BH_FAT32_OK);
            bh_fat32_file_info_t info;
            CHECK(bh_fat32_file_query(&fs, f, &info) == BH_FAT32_OK);
            CHECK(info.size == mf->size);
            uint8_t buf[512];
            uint32_t offset = mf->size ? (lifecycle_lcg(&rng) % mf->size) : 0U;
            size_t want = mf->size - offset;
            if (want > sizeof(buf)) want = sizeof(buf);
            size_t got = 0U;
            CHECK(bh_fat32_read_at(&fs, f, offset, buf, want, &got) ==
                  BH_FAT32_OK);
            CHECK(got == want);
            CHECK(memcmp(buf, mf->data + offset, want) == 0);
            CHECK(bh_fat32_close(&fs, f) == BH_FAT32_OK);
        } else if (op == 3U) {
            bh_fat32_entry_t e;
            if (mf->exists) {
                CHECK(bh_fat32_stat(&fs, mf->path, &e) == BH_FAT32_OK);
                CHECK(e.size == mf->size);
            } else {
                CHECK(bh_fat32_stat(&fs, mf->path, &e) == BH_FAT32_ERR_NOT_FOUND);
            }
        } else if (op == 4U) {
            CHECK(bh_fat32_flush_volume(&fs) == BH_FAT32_OK);
        } else {
            if (!mf->exists) continue;
            bh_fat32_file_t *f = NULL;
            CHECK(bh_fat32_open(&fs, mf->path, &f) == BH_FAT32_OK);
            CHECK(bh_fat32_close(&fs, f) == BH_FAT32_OK);
        }
        if ((iter % 1000U) == 999U) {
            bh_fat32_check_report_t rep;
            bh_fat32_check_workspace_t ws = make_check_ws(false);
            ws.volume = &vol;
            CHECK(bh_fat32_check(&ws, &rep) == BH_FAT32_OK);
            CHECK(rep.result == BH_FAT32_CHECK_CLEAN);
            checks++;
        }
    }
    printf("    lifecycle operations=20000 integrity_checkpoints=%u\n", checks);
    CHECK(checks == 20U);
    bh_fat32_unmount(&fs);
    sim_power_disk_free(&fi.disk);
}

static void test_write_overhead_report(void) {
    section("write ordering and flush overhead report");
    fat_img_t base;
    build_base(&base, 0ULL, 0ULL);
    static const int wls[] = {
        WL_NEW_FILE, WL_APPEND, WL_OVERWRITE, WL_DIR_PUBLISH,
        WL_FRAGMENTED, WL_REPEATED_FLUSH, WL_MULTI_FILE
    };
    double t0 = now_seconds();
    for (size_t i = 0; i < sizeof(wls) / sizeof(wls[0]); i++) {
        int wl = wls[i];
        fat_img_t fi;
        clone_base(&fi, &base);
        bool ok = false;
        bh_fat32_status_t st = run_workload(&fi, wl, &ok);
        CHECK(st == BH_FAT32_OK && ok);
        printf("    %s: writes=%llu flushes=%llu boundaries=%llu\n",
               wl_name(wl),
               (unsigned long long)fi.disk.write_calls,
               (unsigned long long)fi.disk.flush_calls,
               (unsigned long long)fi.disk.observed_boundaries);
        sim_power_disk_free(&fi.disk);
    }
    double sec = now_seconds() - t0;
    printf("    baseline workload measurement time: %.3f ms\n", sec * 1e3);
    printf("    sync hardening: data/FAT flush before directory publication "
           "adds 1 flush per sync (2 total)\n");
    sim_power_disk_free(&base.disk);
}

int main(void) {
    printf("=== FAT32 power-loss qualification host tests ===\n");
    fill_pattern(g_big, sizeof(g_big), 101U);
    fill_pattern(g_new_data, sizeof(g_new_data), 202U);
    fill_pattern(g_append_data, sizeof(g_append_data), 303U);
    fill_pattern(g_overwrite_data, sizeof(g_overwrite_data), 404U);
    fill_pattern(g_frag1, sizeof(g_frag1), 505U);
    fill_pattern(g_frag2, sizeof(g_frag2), 606U);
    fill_pattern(g_frag_append, sizeof(g_frag_append), 707U);
    fill_pattern(g_rep_chunk, sizeof(g_rep_chunk), 808U);
    fill_pattern(g_multi_a, sizeof(g_multi_a), 909U);
    fill_pattern(g_multi_b, sizeof(g_multi_b), 1010U);
    fill_pattern(g_multi_a2, sizeof(g_multi_a2), 1111U);

    test_exhaustive_crash_points();
    test_fault_injection_modes();
    test_random_lifecycle();
    test_write_overhead_report();
    printf("ALL FAT32 power-loss host tests PASSED (%d sections)\n", g_sections);
    return 0;
}
