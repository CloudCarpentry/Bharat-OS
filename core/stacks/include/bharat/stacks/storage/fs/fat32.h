/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_STACKS_STORAGE_FS_FAT32_H
#define BHARAT_STACKS_STORAGE_FS_FAT32_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bharat/stacks/storage/volume.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Read-only FAT32 filesystem engine.
 *
 * This is an isolated, host-qualified mechanism layer. It does not perform
 * writes, create/remove/rename, formatting, repair, automatic mounting, or
 * capability/service-authority checks. Callers must authorize the volume and
 * enforce policy before they call these functions.
 *
 * Filename lookup semantics:
 *  - Paths use '/' as the separator. Relative and absolute paths both start
 *    at the volume root.
 *  - Empty components, trailing slashes, "." and ".." are rejected.
 *  - Lookup is ASCII case-insensitive only. Non-ASCII UTF-8 bytes are matched
 *    exactly (no Unicode case folding is performed).
 *  - Long File Names are decoded from validated UTF-16LE sequences. Invalid
 *    or inconsistent LFN metadata is ignored and the validated 8.3 short name
 *    is used. Valid LFN entries are exposed by long name; the 8.3 alias is not
 *    separately matched in that case. Names that cannot fit the configured
 *    UTF-8 limit are rejected.
 */

/* Build-time feature selection (default: enabled). */
#ifndef BH_STORAGE_ENABLE_FAT32
#define BH_STORAGE_ENABLE_FAT32 1
#endif

/* Build-time write support (default: disabled). Read-only behavior is preserved
 * when this is 0. */
#ifndef BH_STORAGE_ENABLE_FAT32_WRITE
#define BH_STORAGE_ENABLE_FAT32_WRITE 0
#endif
#ifndef BH_FAT32_ENABLE_WRITE
#define BH_FAT32_ENABLE_WRITE 0
#endif
#if BH_STORAGE_ENABLE_FAT32_WRITE || BH_FAT32_ENABLE_WRITE
#define BH_FAT32_WRITE_ENABLED 1
#else
#define BH_FAT32_WRITE_ENABLED 0
#endif

/* Configurable resource limits. */
#ifndef BH_FAT32_MAX_OPEN_FILES
#define BH_FAT32_MAX_OPEN_FILES 8U
#endif
#ifndef BH_FAT32_MAX_OPEN_DIRS
#define BH_FAT32_MAX_OPEN_DIRS 4U
#endif
#ifndef BH_FAT32_MAX_PATH_DEPTH
#define BH_FAT32_MAX_PATH_DEPTH 16U
#endif
#ifndef BH_FAT32_MAX_PATH_BYTES
#define BH_FAT32_MAX_PATH_BYTES 512U
#endif
#ifndef BH_FAT32_MAX_NAME_BYTES
#define BH_FAT32_MAX_NAME_BYTES 256U
#endif
/* 0 means: use the volume cluster count as the chain bound. */
#ifndef BH_FAT32_MAX_CHAIN_STEPS
#define BH_FAT32_MAX_CHAIN_STEPS 0U
#endif

typedef enum {
    BH_FAT32_OK = 0,
    BH_FAT32_END_OF_DIR = 1,
    BH_FAT32_ERR_INVALID_ARGUMENT = -1,
    BH_FAT32_ERR_IO = -2,
    BH_FAT32_ERR_BAD_BPB = -3,
    BH_FAT32_ERR_UNSUPPORTED = -4,
    BH_FAT32_ERR_CORRUPT = -5,
    BH_FAT32_ERR_OVERFLOW = -6,
    BH_FAT32_ERR_OUT_OF_RANGE = -7,
    BH_FAT32_ERR_NOT_FOUND = -8,
    BH_FAT32_ERR_NOT_DIR = -9,
    BH_FAT32_ERR_IS_DIR = -10,
    BH_FAT32_ERR_LIMIT_EXCEEDED = -11,
    BH_FAT32_ERR_DEVICE_REMOVED = -12,
    BH_FAT32_ERR_READ_ONLY = -13,
    BH_FAT32_ERR_BAD_NAME = -14,
    BH_FAT32_ERR_BAD_CHAIN = -15,
    BH_FAT32_ERR_BAD_CLUSTER = -16,
    BH_FAT32_ERR_CYCLE = -17,
    BH_FAT32_ERR_DISABLED = -18,
    BH_FAT32_ERR_NO_SPACE = -19,
    BH_FAT32_ERR_EXISTS = -20,
    BH_FAT32_ERR_DEGRADED = -21
} bh_fat32_status_t;

typedef struct {
    uint32_t bytes_per_sector;
    uint32_t sectors_per_cluster;
    uint32_t cluster_bytes;
    uint32_t reserved_sectors;
    uint32_t fat_count;
    uint32_t fat_size_sectors;
    uint32_t active_fat;
    uint32_t cluster_count;
    uint32_t root_cluster;
    uint32_t fsinfo_sector;
    uint64_t total_sectors;
    uint64_t fat_start_sector;
    uint64_t data_start_sector;
    bool fsinfo_present;
    uint32_t fsinfo_free_clusters;
    uint32_t fsinfo_next_free;
    char volume_label[12];
} bh_fat32_volume_info_t;

typedef struct {
    char name[BH_FAT32_MAX_NAME_BYTES];
    uint32_t first_cluster;
    uint32_t size;
    uint8_t attributes;
    bool is_dir;
} bh_fat32_entry_t;

typedef struct {
    uint64_t size;
    uint32_t first_cluster;
    uint8_t attributes;
    bool is_dir;
} bh_fat32_file_info_t;

typedef struct {
    bool in_use;
    uint8_t attributes;
    bool cached_valid;
    uint32_t first_cluster;
    uint32_t size;
    uint64_t position;
    uint32_t cached_cluster;
    uint64_t cached_cluster_index;
    bool dirty;
    bool has_entry_loc;
    uint32_t entry_cluster;
    uint32_t entry_sector;
    uint32_t entry_offset;
} bh_fat32_file_t;

/* Maximum LFN sequence size: 20 entries * 13 UTF-16 units = 260 units. */
#define BH_FAT32_MAX_LFN_UNITS 260U

typedef struct {
    bool in_use;
    bool started;
    bool done;
    uint8_t lfn_state;      /* 0 none, 1 collecting, 2 invalid */
    uint8_t lfn_expected;   /* next expected sequence number (descending) */
    uint8_t lfn_total;      /* highest sequence number seen */
    uint8_t lfn_checksum;
    uint32_t first_cluster;
    uint32_t cluster;
    uint64_t cluster_index;
    uint32_t sector_in_cluster;
    uint32_t entry_in_sector;
    uint32_t last_sector_in_cluster;
    uint32_t last_entry_in_sector;
    uint32_t last_cluster;
    /* Bounded cycle detection (Brent) for the directory cluster chain. */
    uint32_t cycle_tortoise;
    uint64_t cycle_power;
    uint64_t cycle_lambda;
    uint16_t lfn_buf[BH_FAT32_MAX_LFN_UNITS];
} bh_fat32_dir_t;

typedef struct {
    bool initialized;
    bh_volume_t *volume;
    uint8_t *sector_buf;
    uint32_t sector_buf_size;
    bool buf_valid;
    uint64_t buf_lba;

    uint32_t bytes_per_sector;
    uint32_t entries_per_sector;
    uint32_t sectors_per_cluster;
    uint32_t cluster_bytes;
    uint32_t reserved_sectors;
    uint32_t fat_count;
    uint32_t fat_size_sectors;
    uint32_t active_fat;
    uint32_t cluster_count;
    uint32_t root_cluster;
    uint32_t chain_limit;
    uint64_t total_sectors;
    uint64_t fat_start_sector;
    uint64_t data_start_sector;
    uint32_t fsinfo_sector;
    bool fsinfo_present;
    uint32_t fsinfo_free_clusters;
    uint32_t fsinfo_next_free;
    char volume_label[12];
    uint64_t sectors_read;

    bh_fat32_file_t files[BH_FAT32_MAX_OPEN_FILES];
    bh_fat32_dir_t dirs[BH_FAT32_MAX_OPEN_DIRS];
    /* Internal scratch directory used only during synchronous path lookup. */
    bh_fat32_dir_t scan_tmp;
    bool degraded;
} bh_fat32_t;

/* Mount/validate a FAT32 volume over a bounded block volume. The caller owns
 * the volume and a sector buffer of at least the volume block size. */
bh_fat32_status_t bh_fat32_mount(bh_fat32_t *fs,
                                 bh_volume_t *volume,
                                 void *sector_buf,
                                 size_t sector_buf_size);

/* Release the filesystem context and invalidate all handles. */
void bh_fat32_unmount(bh_fat32_t *fs);

bh_fat32_status_t bh_fat32_get_volume_info(const bh_fat32_t *fs,
                                           bh_fat32_volume_info_t *out);

/* Look up a path. "/" resolves to the root directory. */
bh_fat32_status_t bh_fat32_stat(bh_fat32_t *fs,
                                const char *path,
                                bh_fat32_entry_t *out);

/* Open an existing regular file (directories return IS_DIR). */
bh_fat32_status_t bh_fat32_open(bh_fat32_t *fs,
                                const char *path,
                                bh_fat32_file_t **out_file);

bh_fat32_status_t bh_fat32_file_query(const bh_fat32_t *fs,
                                      const bh_fat32_file_t *file,
                                      bh_fat32_file_info_t *out);

bh_fat32_status_t bh_fat32_seek(bh_fat32_t *fs,
                                bh_fat32_file_t *file,
                                uint64_t offset);

bh_fat32_status_t bh_fat32_tell(const bh_fat32_t *fs,
                                const bh_fat32_file_t *file,
                                uint64_t *out_offset);

bh_fat32_status_t bh_fat32_read(bh_fat32_t *fs,
                                bh_fat32_file_t *file,
                                void *buf,
                                size_t len,
                                size_t *out_read);

bh_fat32_status_t bh_fat32_read_at(bh_fat32_t *fs,
                                   bh_fat32_file_t *file,
                                   uint64_t offset,
                                   void *buf,
                                   size_t len,
                                   size_t *out_read);

bh_fat32_status_t bh_fat32_close(bh_fat32_t *fs, bh_fat32_file_t *file);

/* Open a directory for enumeration. "/" is valid. */
bh_fat32_status_t bh_fat32_opendir(bh_fat32_t *fs,
                                   const char *path,
                                   bh_fat32_dir_t **out_dir);

/* Read the next entry. Returns BH_FAT32_END_OF_DIR after the last entry. */
bh_fat32_status_t bh_fat32_readdir(bh_fat32_t *fs,
                                   bh_fat32_dir_t *dir,
                                   bh_fat32_entry_t *out_entry);

bh_fat32_status_t bh_fat32_closedir(bh_fat32_t *fs, bh_fat32_dir_t *dir);

/* Write support (available only when BH_FAT32_WRITE_ENABLED is 1). */
bh_fat32_status_t bh_fat32_create(bh_fat32_t *fs,
                                  const char *path,
                                  bh_fat32_file_t **out_file);
bh_fat32_status_t bh_fat32_create_file(bh_fat32_t *fs,
                                       const char *path,
                                       bh_fat32_file_t **out_file);
bh_fat32_status_t bh_fat32_write(bh_fat32_t *fs,
                                 bh_fat32_file_t *file,
                                 const void *buf,
                                 size_t len,
                                 size_t *out_written);
bh_fat32_status_t bh_fat32_write_at(bh_fat32_t *fs,
                                    bh_fat32_file_t *file,
                                    uint64_t offset,
                                    const void *buf,
                                    size_t len,
                                    size_t *out_written);
bh_fat32_status_t bh_fat32_sync(bh_fat32_t *fs, bh_fat32_file_t *file);
bh_fat32_status_t bh_fat32_flush(bh_fat32_t *fs, bh_fat32_file_t *file);
bh_fat32_status_t bh_fat32_fsync(bh_fat32_t *fs, bh_fat32_file_t *file);
bh_fat32_status_t bh_fat32_flush_volume(bh_fat32_t *fs);
bool bh_fat32_is_degraded(const bh_fat32_t *fs);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_STORAGE_FS_FAT32_H */
