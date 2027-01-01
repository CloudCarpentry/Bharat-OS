/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_STACKS_STORAGE_PARTITION_H
#define BHARAT_STACKS_STORAGE_PARTITION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Build-time feature selection (default: both enabled). */
#ifndef BH_STORAGE_ENABLE_MBR
#define BH_STORAGE_ENABLE_MBR 1
#endif
#ifndef BH_STORAGE_ENABLE_GPT
#define BH_STORAGE_ENABLE_GPT 1
#endif

/* Resource limits (overridable at compile time). */
#ifndef BH_PARTITION_MAX_PARTITIONS
#define BH_PARTITION_MAX_PARTITIONS 128U
#endif
#ifndef BH_PARTITION_MAX_EXTENDED_ITERATIONS
#define BH_PARTITION_MAX_EXTENDED_ITERATIONS 64U
#endif
#ifndef BH_GPT_MAX_NAME_UTF16_UNITS
#define BH_GPT_MAX_NAME_UTF16_UNITS 36U
#endif
#ifndef BH_GPT_MAX_NAME_UTF8_BYTES
#define BH_GPT_MAX_NAME_UTF8_BYTES 128U
#endif

/* Status codes. */
typedef enum {
    BH_PARTITION_OK = 0,
    BH_PARTITION_ERR_INVALID_ARGUMENT = -1,
    BH_PARTITION_ERR_IO = -2,
    BH_PARTITION_ERR_BAD_SIGNATURE = -3,
    BH_PARTITION_ERR_BAD_CRC = -4,
    BH_PARTITION_ERR_BAD_SIZE = -5,
    BH_PARTITION_ERR_OVERFLOW = -6,
    BH_PARTITION_ERR_OUT_OF_RANGE = -7,
    BH_PARTITION_ERR_OVERLAP = -8,
    BH_PARTITION_ERR_UNSUPPORTED = -9,
    BH_PARTITION_ERR_CORRUPT = -10,
    BH_PARTITION_ERR_DEVICE_REMOVED = -11,
    BH_PARTITION_ERR_READ_ONLY = -12,
    BH_PARTITION_ERR_LIMIT_EXCEEDED = -13,
    BH_PARTITION_ERR_NOT_FOUND = -14,
    BH_PARTITION_ERR_DISABLED = -15
} bh_partition_status_t;

/* GUID (16 bytes, raw). */
typedef struct {
    uint8_t b[16];
} bh_guid_t;

/* Partition kind. */
typedef enum {
    BH_PARTITION_KIND_UNKNOWN = 0,
    BH_PARTITION_KIND_MBR_PRIMARY,
    BH_PARTITION_KIND_MBR_EXTENDED,
    BH_PARTITION_KIND_MBR_LOGICAL,
    BH_PARTITION_KIND_GPT
} bh_partition_kind_t;

/* Discovered partition descriptor. */
typedef struct {
    bh_partition_kind_t kind;
    uint32_t index;
    uint8_t mbr_type;
    bool bootable;
    bh_guid_t type_guid;
    bh_guid_t unique_guid;
    uint64_t attributes;
    char name[BH_GPT_MAX_NAME_UTF8_BYTES];
    uint64_t start_lba;
    uint64_t end_lba;        /* inclusive last LBA */
    uint64_t sector_count;
    bool read_only;
} bh_partition_t;

/* Partition table result container (caller owns entries array). */
typedef struct {
    uint32_t count;
    uint32_t capacity;
    bh_partition_t *entries;
    bool is_gpt;
    bool protective_mbr;
    bool degraded;           /* recovered from backup GPT */
    uint32_t sector_size;
    uint64_t total_sectors;
} bh_partition_table_t;

/* Generic block device abstraction for device independence. */
typedef struct bh_block_device bh_block_device_t;

struct bh_block_device {
    uint32_t block_size;          /* logical sector size */
    uint64_t capacity_blocks;     /* total LBA count */
    bool read_only;
    uint64_t generation;          /* increments on replacement */
    bool removed;
    bh_partition_status_t (*read_blocks)(void *ctx, uint64_t lba, uint32_t count, void *buf);
    bh_partition_status_t (*write_blocks)(void *ctx, uint64_t lba, uint32_t count, const void *buf);
    bh_partition_status_t (*flush)(void *ctx);
    void *ctx;
};

/* MBR on-disk structures (decoded, not packed). */
typedef struct {
    uint8_t status;          /* 0x80 bootable, 0x00 non-bootable */
    uint8_t type;
    uint64_t start_lba;
    uint64_t sector_count;
} bh_mbr_entry_t;

typedef struct {
    uint16_t signature;
    bh_mbr_entry_t entries[4];
} bh_mbr_table_raw_t;

/* GPT on-disk header (decoded). */
typedef struct {
    uint64_t signature;
    uint32_t revision;
    uint32_t header_size;
    uint32_t header_crc32;
    uint32_t reserved;
    uint64_t my_lba;
    uint64_t alternate_lba;
    uint64_t first_usable_lba;
    uint64_t last_usable_lba;
    bh_guid_t disk_guid;
    uint64_t partition_entry_lba;
    uint32_t num_partition_entries;
    uint32_t size_of_partition_entry;
    uint32_t partition_entry_array_crc32;
} bh_gpt_header_t;

/* Utility: CRC32 (standard, zlib). */
uint32_t bh_partition_crc32(const void *data, size_t len);
uint32_t bh_partition_crc32_update(uint32_t crc, const void *data, size_t len);

/* MBR parsing from a single sector buffer. Returns partition entries (up to 4).
   Extended traversal is performed if allow_extended and BH_STORAGE_ENABLE_MBR. */
bh_partition_status_t bh_mbr_parse(const uint8_t *sector, size_t sector_size,
                                    bh_partition_table_t *table,
                                    bool allow_extended);

/* MBR discovery from a block device (reads LBA 0). */
bh_partition_status_t bh_partition_discover_mbr(bh_block_device_t *dev,
                                                bh_partition_table_t *table,
                                                bool allow_extended);

/* GPT header parsing/validation from a sector buffer. */
bh_partition_status_t bh_gpt_parse_header(const uint8_t *sector, size_t sector_size,
                                          bh_gpt_header_t *out);

/* GPT discovery from a block device (primary + backup, CRC validation, recovery). */
bh_partition_status_t bh_partition_discover_gpt(bh_block_device_t *dev,
                                                bh_partition_table_t *table);

/* Combined discovery: tries GPT if protective MBR/GPT signature present, else MBR. */
bh_partition_status_t bh_partition_discover(bh_block_device_t *dev,
                                           bh_partition_table_t *table);

/* Validation helpers. */
bh_partition_status_t bh_partition_check_overlap(const bh_partition_t *entries, uint32_t count);
bool bh_partition_guid_equal(const bh_guid_t *a, const bh_guid_t *b);

/* GUID decode helpers (little-endian fields). */
bh_guid_t bh_guid_from_bytes(const uint8_t *b); /* raw copy */
void bh_guid_to_string(const bh_guid_t *g, char *out, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_STORAGE_PARTITION_H */
