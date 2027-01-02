/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_STACKS_STORAGE_FS_FAT32_CHECK_H
#define BHARAT_STACKS_STORAGE_FS_FAT32_CHECK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bharat/stacks/storage/fs/fat32.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Bounded, read-only FAT32 integrity checker (BH-FS-P0-004C).
 *
 * The checker never writes to the volume and never allocates memory. The
 * caller owns the workspace, the sector buffer and the per-cluster owner
 * array. Coverage is limited by the owner array capacity: if the volume has
 * more clusters than the array can track, the result is never CLEAN.
 *
 * Result precedence:
 *   IO_ERROR > CORRUPT > RESOURCE_LIMIT > INCOMPLETE_SCAN > DEGRADED > CLEAN
 */

#ifndef BH_STORAGE_ENABLE_FAT32_CHECK
#define BH_STORAGE_ENABLE_FAT32_CHECK 1
#endif

#ifndef BH_FAT32_CHECK_MAX_PROPOSALS
#define BH_FAT32_CHECK_MAX_PROPOSALS 8U
#endif

typedef enum {
    BH_FAT32_CHECK_CLEAN = 0,
    BH_FAT32_CHECK_CORRUPT = 1,
    BH_FAT32_CHECK_DEGRADED = 2,
    BH_FAT32_CHECK_INCOMPLETE_SCAN = 3,
    BH_FAT32_CHECK_IO_ERROR = 4,
    BH_FAT32_CHECK_RESOURCE_LIMIT = 5
} bh_fat32_check_result_t;

#define BH_FAT32_ISSUE_INVALID_BOOT_GEOMETRY  (1u << 0)
#define BH_FAT32_ISSUE_BACKUP_BOOT_MISMATCH   (1u << 1)
#define BH_FAT32_ISSUE_INVALID_FAT_ENTRY      (1u << 2)
#define BH_FAT32_ISSUE_CYCLIC_CHAIN           (1u << 3)
#define BH_FAT32_ISSUE_CROSS_LINKED_CHAIN     (1u << 4)
#define BH_FAT32_ISSUE_ORPHAN_CLUSTER         (1u << 5)
#define BH_FAT32_ISSUE_INVALID_DIR_ENTRY      (1u << 6)
#define BH_FAT32_ISSUE_SIZE_CHAIN_MISMATCH    (1u << 7)
#define BH_FAT32_ISSUE_INVALID_ROOT_REFERENCE (1u << 8)
#define BH_FAT32_ISSUE_FAT_MIRROR_MISMATCH    (1u << 9)
#define BH_FAT32_ISSUE_FSINFO_COUNTER_MISMATCH (1u << 10)
#define BH_FAT32_ISSUE_INVALID_LFN            (1u << 11)
#define BH_FAT32_ISSUE_DUPLICATE_NAME         (1u << 12)

typedef enum {
    BH_FAT32_REPAIR_NONE = 0,
    BH_FAT32_REPAIR_CLEAR_ORPHAN_CLUSTER,
    BH_FAT32_REPAIR_SYNC_FAT_MIRROR_SECTOR,
    BH_FAT32_REPAIR_UPDATE_FSINFO,
    BH_FAT32_REPAIR_TRUNCATE_FILE_CHAIN,
    BH_FAT32_REPAIR_SYNC_BACKUP_BOOT,
    BH_FAT32_REPAIR_REWRITE_DIR_ENTRY
} bh_fat32_repair_kind_t;

/* Dry-run recommendation. The checker only reports it; it never applies it. */
typedef struct {
    bh_fat32_repair_kind_t kind;
    uint32_t cluster;
    uint32_t secondary;   /* sector index or secondary value */
    uint32_t value;       /* proposed value where relevant */
} bh_fat32_repair_proposal_t;

typedef struct {
    uint32_t orphaned_clusters;
    bool fat_mirror_disagreement;
    uint32_t incomplete_file_updates;
    uint32_t invalid_directory_references;
    bool allocation_counter_incorrect;
    uint32_t potentially_recoverable_files;
    bool manual_repair_required;
    uint32_t proposed_repair_count;
    bh_fat32_repair_proposal_t proposals[BH_FAT32_CHECK_MAX_PROPOSALS];
} bh_fat32_recovery_report_t;

typedef struct {
    bh_fat32_check_result_t result;
    uint32_t issues;
    bool complete;

    uint32_t clusters_checked;
    uint32_t clusters_used;
    uint32_t clusters_free;
    uint32_t orphan_clusters;
    uint32_t files_checked;
    uint32_t directories_checked;
    uint32_t chains_checked;
    uint64_t backend_reads;

    uint32_t invalid_fat_entries;
    uint32_t cyclic_chains;
    uint32_t cross_linked_chains;
    uint32_t size_chain_mismatches;
    uint32_t invalid_dir_entries;
    uint32_t invalid_lfn_entries;
    uint32_t duplicate_names;
    uint32_t mirror_mismatch_sectors;
    uint32_t invalid_root_refs;
    bool backup_boot_mismatch;
    bool fsinfo_counter_mismatch;

    bh_fat32_recovery_report_t recovery;
    uint32_t max_depth_seen;
} bh_fat32_check_report_t;

typedef struct {
    bh_volume_t *volume;
    uint8_t *sector_buf;
    uint32_t sector_buf_size;
    /* Caller-owned per-cluster owner tags, indexed by (cluster - 2). */
    uint32_t *cluster_owner;
    uint32_t cluster_capacity;
    /* Caller-owned 64-bit name hashes, one scratch set per directory. */
    uint64_t *name_hashes;
    uint32_t name_hash_capacity;
    /* Bounded traversal limits. Zero selects the conservative default. */
    uint32_t max_directories;
    uint32_t max_chains;
    uint32_t max_dir_entries;
    uint32_t max_chain_steps;
    uint32_t max_depth;
    bool recommend_repairs;
    /* Internal scratch used by the checker. Do not modify. */
    bh_fat32_t fs;
} bh_fat32_check_workspace_t;

/* Run a read-only integrity check. Returns OK when the scan was performed,
 * even when the report result is CORRUPT/DEGRADED/etc. Invalid arguments
 * return an error status and leave the report cleared. */
bh_fat32_status_t bh_fat32_check(const bh_fat32_check_workspace_t *workspace,
                                 bh_fat32_check_report_t *out_report);

/* Fill a read-only recovery assessment from an existing report. */
void bh_fat32_check_recovery(const bh_fat32_check_report_t *report,
                             bh_fat32_recovery_report_t *out_recovery);

const char *bh_fat32_check_result_name(bh_fat32_check_result_t result);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_STORAGE_FS_FAT32_CHECK_H */
