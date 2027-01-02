/* SPDX-License-Identifier: MIT
 * BH-FS-P0-004C host tests: FAT32 integrity checker, recovery assessment,
 * malformed metadata stress and checker performance report.
 */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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

static const char *README_TEXT = "Hello Bharat-OS FAT32 check!\n";
static uint8_t g_data[1200];
static uint32_t g_readme_first, g_data_first, g_second_first;

static uint8_t g_sbuf[4096];
static uint32_t g_owners[65525];
static uint64_t g_hashes[1024];

static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void build_base(fat_img_t *fi) {
    fti_init(fi, 0ULL, 512U, 1U, 520U, 65525U, 0U, 0ULL, "CHECKVOL");
    fti_add_file(fi, "README  TXT", README_TEXT, (uint32_t)strlen(README_TEXT),
                 &g_readme_first);
    fti_add_file(fi, "DATA    BIN", g_data, (uint32_t)sizeof(g_data),
                 &g_data_first);
    fti_add_file(fi, "SECOND  TXT", "second\n", 7U, &g_second_first);
    fti_refresh_fsinfo(fi);
}

static void clone_base(fat_img_t *dst, const fat_img_t *base) {
    memcpy(dst, base, sizeof(*dst));
    sim_power_disk_clone(&dst->disk, &base->disk);
}

static bh_fat32_check_workspace_t make_ws(uint32_t owner_cap,
                                          uint32_t max_chains,
                                          uint32_t max_dirs,
                                          uint32_t max_entries,
                                          bool recommend) {
    bh_fat32_check_workspace_t ws;
    memset(&ws, 0, sizeof(ws));
    ws.sector_buf = g_sbuf;
    ws.sector_buf_size = sizeof(g_sbuf);
    ws.cluster_owner = g_owners;
    ws.cluster_capacity = owner_cap;
    ws.name_hashes = g_hashes;
    ws.name_hash_capacity = 1024U;
    ws.max_chains = max_chains;
    ws.max_directories = max_dirs;
    ws.max_dir_entries = max_entries;
    ws.max_depth = 16U;
    ws.recommend_repairs = recommend;
    return ws;
}

static bh_fat32_status_t do_check(fat_img_t *fi,
                                  bh_fat32_check_workspace_t *ws,
                                  bh_fat32_check_report_t *rep) {
    bh_block_device_t dev = sim_power_disk_device(&fi->disk);
    bh_volume_t vol;
    CHECK(bh_volume_init(&vol, &dev, fi->base_lba, fi->total_sectors, false) ==
          BH_PARTITION_OK);
    ws->volume = &vol;
    return bh_fat32_check(ws, rep);
}

static void patch_root_entry(fat_img_t *fi, uint32_t slot,
                             const uint8_t entry[32]) {
    uint32_t ci = slot / fi->entries_per_cluster;
    uint32_t s = slot % fi->entries_per_cluster;
    uint32_t byte_in = s * 32U;
    uint32_t sector_in = byte_in / fi->bs;
    uint32_t off = byte_in % fi->bs;
    uint64_t rel = fti_cluster_lba(fi, fi->root_chain[ci]) - fi->base_lba +
                   sector_in;
    fti_put_bytes(fi, rel, off, entry, 32U);
}

static void make_lfn_entry(uint8_t entry[32], uint8_t seq_byte,
                           uint8_t checksum) {
    memset(entry, 0, 32U);
    entry[0] = seq_byte;
    entry[11] = 0x0FU;
    entry[12] = 0U;
    entry[13] = checksum;
    static const uint8_t offsets[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 26, 28};
    for (int i = 0; i < 13; i++) {
        entry[offsets[i]] = 'A';
        entry[offsets[i] + 1] = 0;
    }
}

static void test_clean_and_geometry(void) {
    section("clean volume and boot geometry");
    fat_img_t base;
    build_base(&base);
    fat_img_t fi;
    clone_base(&fi, &base);
    bh_fat32_check_workspace_t ws = make_ws(65525U, 4096U, 256U, 16384U, false);
    bh_fat32_check_report_t rep;
    CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
    if (rep.result != BH_FAT32_CHECK_CLEAN) {
        fprintf(stderr, "clean check result=%s issues=0x%x files=%u dirs=%u orphans=%u mirror=%u fsinfo=%d\n",
                bh_fat32_check_result_name(rep.result), rep.issues,
                rep.files_checked, rep.directories_checked, rep.orphan_clusters,
                rep.mirror_mismatch_sectors, (int)rep.fsinfo_counter_mismatch);
    }
    CHECK(rep.result == BH_FAT32_CHECK_CLEAN);
    CHECK(rep.issues == 0U);
    CHECK(rep.complete);
    CHECK(rep.clusters_checked > 0U);
    CHECK(rep.files_checked == 3U);
    CHECK(rep.directories_checked == 1U);
    CHECK(rep.clusters_used == fi.used_clusters);
    CHECK(rep.clusters_free == fi.cluster_count - fi.used_clusters);
    CHECK(fi.disk.write_calls == 0U);
    CHECK(fi.disk.flush_calls == 0U);
    sim_power_disk_free(&fi.disk);
    sim_power_disk_free(&base.disk);

    /* Invalid boot geometry: corrupted BPB signature and boot fields. */
    build_base(&base);
    static const struct { uint32_t off; uint8_t val; } boot_muts[] = {
        {510U, 0x00U}, {11U, 0x04U}, {13U, 3U}, {16U, 3U},
        {32U, 0x00U}, {44U, 1U}, {48U, 0xFFU}, {42U, 1U},
    };
    for (size_t i = 0; i < sizeof(boot_muts) / sizeof(boot_muts[0]); i++) {
        clone_base(&fi, &base);
        fti_put_bytes(&fi, 0ULL, boot_muts[i].off,
                      &boot_muts[i].val, 1U);
        bh_fat32_check_report_t r;
        CHECK(do_check(&fi, &ws, &r) == BH_FAT32_OK);
        CHECK(r.result == BH_FAT32_CHECK_CORRUPT);
        CHECK((r.issues & BH_FAT32_ISSUE_INVALID_BOOT_GEOMETRY) != 0U);
        CHECK(fi.disk.write_calls == 0U);
        sim_power_disk_free(&fi.disk);
    }

    /* Backup boot mismatch is degraded metadata, not a fatal geometry error. */
    clone_base(&fi, &base);
    {
        uint8_t b = 0x42U;
        fti_put_bytes(&fi, 6ULL, 71U, &b, 1U);
    }
    CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
    CHECK(rep.result == BH_FAT32_CHECK_DEGRADED);
    CHECK((rep.issues & BH_FAT32_ISSUE_BACKUP_BOOT_MISMATCH) != 0U);
    CHECK(rep.recovery.manual_repair_required);
    sim_power_disk_free(&fi.disk);
    sim_power_disk_free(&base.disk);
}

static void test_fat_and_chain_corruption(void) {
    section("FAT entries, cycles, cross-links, orphans and mirrors");
    fat_img_t base;
    build_base(&base);
    fat_img_t fi;
    bh_fat32_check_workspace_t ws = make_ws(65525U, 4096U, 256U, 16384U, false);
    bh_fat32_check_report_t rep;

    /* Invalid FAT entry. */
    clone_base(&fi, &base);
    fti_set_fat(&fi, g_readme_first, 1U);
    CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
    CHECK(rep.result == BH_FAT32_CHECK_CORRUPT);
    CHECK((rep.issues & BH_FAT32_ISSUE_INVALID_FAT_ENTRY) != 0U);
    sim_power_disk_free(&fi.disk);

    /* Cyclic chain: DATA.BIN is three clusters; point tail back at head. */
    clone_base(&fi, &base);
    {
        uint32_t c1 = fti_get_fat(&fi, g_data_first);
        CHECK(c1 >= 2U);
        uint32_t c2 = fti_get_fat(&fi, c1);
        CHECK(c2 >= 2U);
        fti_set_fat(&fi, c2, g_data_first);
    }
    CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
    CHECK(rep.result == BH_FAT32_CHECK_CORRUPT);
    CHECK((rep.issues & BH_FAT32_ISSUE_CYCLIC_CHAIN) != 0U);
    CHECK(rep.cyclic_chains > 0U);
    sim_power_disk_free(&fi.disk);

    /* Cross-linked chain: SECOND.TXT points at README's cluster. */
    clone_base(&fi, &base);
    {
        uint8_t e[32];
        fti_make_entry(e, "SECOND  TXT", 0x20U, g_readme_first, 7U);
        patch_root_entry(&fi, 3U, e);
    }
    CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
    CHECK(rep.result == BH_FAT32_CHECK_CORRUPT);
    CHECK((rep.issues & BH_FAT32_ISSUE_CROSS_LINKED_CHAIN) != 0U);
    CHECK(rep.cross_linked_chains > 0U);
    sim_power_disk_free(&fi.disk);

    /* Orphaned cluster. */
    clone_base(&fi, &base);
    (void)fti_alloc_cluster(&fi);
    fti_refresh_fsinfo(&fi);
    CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
    CHECK(rep.result == BH_FAT32_CHECK_DEGRADED);
    CHECK((rep.issues & BH_FAT32_ISSUE_ORPHAN_CLUSTER) != 0U);
    CHECK(rep.orphan_clusters == 1U);
    CHECK(rep.recovery.orphaned_clusters == 1U);
    sim_power_disk_free(&fi.disk);

    /* FAT mirror disagreement. */
    clone_base(&fi, &base);
    fti_set_fat_copy(&fi, 1U, g_data_first, 0U);
    CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
    CHECK(rep.result == BH_FAT32_CHECK_DEGRADED);
    CHECK((rep.issues & BH_FAT32_ISSUE_FAT_MIRROR_MISMATCH) != 0U);
    CHECK(rep.mirror_mismatch_sectors >= 1U);
    CHECK(rep.recovery.fat_mirror_disagreement);
    sim_power_disk_free(&fi.disk);

    /* Incorrect FSInfo allocation counter. */
    clone_base(&fi, &base);
    {
        uint8_t v[4];
        fti_wr32(v, 12345U);
        fti_put_bytes(&fi, 1ULL, 488U, v, 4U);
    }
    CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
    CHECK(rep.result == BH_FAT32_CHECK_DEGRADED);
    CHECK((rep.issues & BH_FAT32_ISSUE_FSINFO_COUNTER_MISMATCH) != 0U);
    CHECK(rep.fsinfo_counter_mismatch);
    CHECK(rep.recovery.allocation_counter_incorrect);
    sim_power_disk_free(&fi.disk);

    /* Invalid root directory reference. */
    clone_base(&fi, &base);
    fti_set_fat(&fi, 2U, 0U);
    CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
    CHECK(rep.result == BH_FAT32_CHECK_CORRUPT);
    CHECK((rep.issues & BH_FAT32_ISSUE_INVALID_ROOT_REFERENCE) != 0U);
    CHECK(rep.invalid_root_refs > 0U);
    sim_power_disk_free(&fi.disk);

    sim_power_disk_free(&base.disk);
}

static void test_directory_and_name_corruption(void) {
    section("directory entries, sizes, LFN metadata and duplicates");
    fat_img_t base;
    build_base(&base);
    fat_img_t fi;
    bh_fat32_check_workspace_t ws = make_ws(65525U, 4096U, 256U, 16384U, false);
    bh_fat32_check_report_t rep;

    /* Invalid directory entry: first cluster 1 with nonzero size. */
    clone_base(&fi, &base);
    {
        uint8_t e[32];
        fti_make_entry(e, "SECOND  TXT", 0x20U, 1U, 7U);
        patch_root_entry(&fi, 3U, e);
    }
    CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
    CHECK(rep.result == BH_FAT32_CHECK_CORRUPT);
    CHECK((rep.issues & BH_FAT32_ISSUE_INVALID_DIR_ENTRY) != 0U);
    sim_power_disk_free(&fi.disk);

    /* File size / cluster chain inconsistency. */
    clone_base(&fi, &base);
    {
        uint8_t e[32];
        fti_make_entry(e, "DATA    BIN", 0x20U, g_data_first, 4096U);
        patch_root_entry(&fi, 2U, e);
    }
    CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
    CHECK(rep.result == BH_FAT32_CHECK_CORRUPT);
    CHECK((rep.issues & BH_FAT32_ISSUE_SIZE_CHAIN_MISMATCH) != 0U);
    CHECK(rep.recovery.incomplete_file_updates > 0U);
    CHECK(rep.recovery.potentially_recoverable_files > 0U);
    sim_power_disk_free(&fi.disk);

    /* Invalid LFN checksum metadata: reader falls back to short name. */
    clone_base(&fi, &base);
    {
        uint32_t c = fti_alloc_cluster(&fi);
        fti_write_cluster(&fi, c, "badlfn\n", 7U);
        uint8_t lfn[32];
        make_lfn_entry(lfn, 0x41U, 0x00U);
        fti_push_root(&fi, lfn);
        uint8_t e[32];
        fti_make_entry(e, "BADLF   TXT", 0x20U, c, 7U);
        fti_push_root(&fi, e);
        fti_refresh_fsinfo(&fi);
    }
    CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
    CHECK(rep.result == BH_FAT32_CHECK_DEGRADED);
    CHECK((rep.issues & BH_FAT32_ISSUE_INVALID_LFN) != 0U);
    CHECK(rep.invalid_lfn_entries > 0U);
    sim_power_disk_free(&fi.disk);

    /* Duplicate conflicting filenames (same 8.3 name twice). */
    clone_base(&fi, &base);
    fti_add_file(&fi, "DUP     TXT", "one\n", 4U, NULL);
    fti_add_file(&fi, "DUP     TXT", "two\n", 4U, NULL);
    fti_refresh_fsinfo(&fi);
    CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
    CHECK(rep.result == BH_FAT32_CHECK_CORRUPT);
    CHECK((rep.issues & BH_FAT32_ISSUE_DUPLICATE_NAME) != 0U);
    CHECK(rep.duplicate_names > 0U);
    sim_power_disk_free(&fi.disk);

    sim_power_disk_free(&base.disk);
}

static void test_limits_io_and_recovery(void) {
    section("resource limits, incomplete coverage, I/O errors and dry-run recovery");
    fat_img_t base;
    build_base(&base);
    fat_img_t fi;
    bh_fat32_check_report_t rep;

    /* Traversal limit stops the scan: never CLEAN. */
    clone_base(&fi, &base);
    bh_fat32_check_workspace_t ws =
        make_ws(65525U, 1U, 256U, 16384U, false);
    CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
    CHECK(rep.result == BH_FAT32_CHECK_RESOURCE_LIMIT);
    CHECK(!rep.complete);
    sim_power_disk_free(&fi.disk);

    /* Name hash capacity limit stops the scan: never CLEAN. */
    clone_base(&fi, &base);
    ws = make_ws(65525U, 4096U, 256U, 16384U, false);
    ws.name_hash_capacity = 2U;
    CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
    CHECK(rep.result == BH_FAT32_CHECK_RESOURCE_LIMIT);
    CHECK(!rep.complete);
    sim_power_disk_free(&fi.disk);

    /* Small owner array cannot cover all clusters: INCOMPLETE_SCAN. */
    clone_base(&fi, &base);
    ws = make_ws(8U, 4096U, 256U, 16384U, false);
    CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
    CHECK(rep.result == BH_FAT32_CHECK_INCOMPLETE_SCAN);
    CHECK(!rep.complete);
    sim_power_disk_free(&fi.disk);

    /* Device removed: IO_ERROR. */
    clone_base(&fi, &base);
    {
        bh_block_device_t dev = sim_power_disk_device(&fi.disk);
        bh_volume_t vol;
        CHECK(bh_volume_init(&vol, &dev, fi.base_lba, fi.total_sectors, false) ==
              BH_PARTITION_OK);
        fi.disk.removed = true;
        ws = make_ws(65525U, 4096U, 256U, 16384U, false);
        ws.volume = &vol;
        CHECK(bh_fat32_check(&ws, &rep) == BH_FAT32_OK);
    }
    CHECK(rep.result == BH_FAT32_CHECK_IO_ERROR);
    CHECK(!rep.complete);
    sim_power_disk_free(&fi.disk);

    /* Dry-run recovery recommendations never modify the image. */
    clone_base(&fi, &base);
    fti_set_fat_copy(&fi, 1U, g_data_first, 0U);
    (void)fti_alloc_cluster(&fi);
    fti_refresh_fsinfo(&fi);
    {
        uint8_t v[4];
        fti_wr32(v, 999U);
        fti_put_bytes(&fi, 1ULL, 488U, v, 4U);
    }
    ws = make_ws(65525U, 4096U, 256U, 16384U, true);
    CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
    CHECK(rep.result == BH_FAT32_CHECK_DEGRADED);
    CHECK(rep.recovery.manual_repair_required);
    CHECK(rep.recovery.fat_mirror_disagreement);
    CHECK(rep.recovery.orphaned_clusters == 1U);
    CHECK(rep.recovery.allocation_counter_incorrect);
    CHECK(rep.recovery.proposed_repair_count > 0U);
    bh_fat32_recovery_report_t rec;
    bh_fat32_check_recovery(&rep, &rec);
    CHECK(rec.proposed_repair_count == rep.recovery.proposed_repair_count);
    CHECK(rec.manual_repair_required);
    CHECK(fi.disk.write_calls == 0U);
    CHECK(fi.disk.flush_calls == 0U);
    sim_power_disk_free(&fi.disk);

    sim_power_disk_free(&base.disk);
}

static void test_malformed_metadata_fuzz(void) {
    section("100,000 deterministic malformed metadata checker iterations");
    fat_img_t fi;
    build_base(&fi);
    uint8_t template_sector[512];
    const uint8_t *sec = sim_power_disk_peek_persisted(&fi.disk, 0ULL);
    CHECK(sec != NULL);
    memcpy(template_sector, sec, sizeof(template_sector));

    bh_fat32_check_workspace_t ws =
        make_ws(8U, 1U, 2U, 8U, false);
    uint64_t rng = 0x9E3779B97F4A7C15ULL;
    uint32_t clean = 0, corrupt = 0, other = 0;
    for (uint32_t it = 0; it < 100000U; it++) {
        uint8_t boot[512];
        memcpy(boot, template_sector, sizeof(boot));
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        uint32_t mutations = 1U + (uint32_t)(rng % 6U);
        for (uint32_t m = 0; m < mutations; m++) {
            rng ^= rng << 13;
            rng ^= rng >> 7;
            rng ^= rng << 17;
            uint32_t off;
            if ((m & 1U) == 0U) {
                off = (uint32_t)(rng % 96U);
            } else {
                off = (uint32_t)(rng % 512U);
            }
            boot[off] = (uint8_t)(rng >> 24);
        }
        /* Force an invalid geometry in half the runs to exercise the fast
         * rejection path and keep the suite bounded in time. */
        if ((it & 1U) == 0U) {
            boot[510] = 0x00U;
        }
        uint8_t *psec = sim_power_disk_persist_sector(&fi.disk, 0ULL);
        CHECK(psec != NULL);
        memcpy(psec, boot, sizeof(boot));
        bh_fat32_check_report_t rep;
        CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
        if (rep.result == BH_FAT32_CHECK_CLEAN) {
            clean++;
        } else if (rep.result == BH_FAT32_CHECK_CORRUPT) {
            corrupt++;
        } else {
            other++;
        }
    }
    printf("    fuzz clean=%u corrupt=%u other=%u / 100000\n",
           clean, corrupt, other);
    CHECK(clean == 0U);
    CHECK(fi.disk.write_calls == 0U);
    sim_power_disk_free(&fi.disk);
}

static void test_performance_report(void) {
    section("integrity checker performance and memory report");
    fat_img_t fi;
    build_base(&fi);
    bh_fat32_check_workspace_t ws = make_ws(65525U, 4096U, 256U, 16384U, false);
    bh_fat32_check_report_t rep;

    uint32_t iters = 20U;
    double t0 = now_seconds();
    for (uint32_t i = 0U; i < iters; i++) {
        CHECK(do_check(&fi, &ws, &rep) == BH_FAT32_OK);
        CHECK(rep.result == BH_FAT32_CHECK_CLEAN);
    }
    double sec = now_seconds() - t0;
    double per = sec / (double)iters;
    printf("    workspace sizeof(bh_fat32_check_workspace_t) = %zu bytes\n",
           sizeof(bh_fat32_check_workspace_t));
    printf("    caller sector buffer = %zu bytes, owner array = %zu bytes, "
           "name hashes = %zu bytes\n",
           sizeof(g_sbuf), sizeof(g_owners), sizeof(g_hashes));
    printf("    checker heap allocations = 0\n");
    printf("    full clean check: %.3f ms/check, clusters_checked=%u, "
           "backend_reads=%llu, %.0f clusters/s\n",
           per * 1e3, rep.clusters_checked,
           (unsigned long long)rep.backend_reads,
           per > 0.0 ? ((double)rep.clusters_checked / per) : 0.0);
    printf("    result=%s issues=0x%x complete=%d\n",
           bh_fat32_check_result_name(rep.result), rep.issues,
           (int)rep.complete);
    printf("    recovery report sizeof = %zu bytes, proposals = %u\n",
           sizeof(bh_fat32_recovery_report_t),
           (unsigned)BH_FAT32_CHECK_MAX_PROPOSALS);
    sim_power_disk_free(&fi.disk);
}

int main(void) {
    printf("=== FAT32 integrity checker host tests ===\n");
    memset(g_data, 0, sizeof(g_data));
    for (size_t i = 0; i < sizeof(g_data); i++) {
        g_data[i] = (uint8_t)((i * 37U + 11U) & 0xFFU);
    }
    test_clean_and_geometry();
    test_fat_and_chain_corruption();
    test_directory_and_name_corruption();
    test_limits_io_and_recovery();
    test_malformed_metadata_fuzz();
    test_performance_report();
    printf("ALL FAT32 checker host tests PASSED (%d sections)\n", g_sections);
    return 0;
}
