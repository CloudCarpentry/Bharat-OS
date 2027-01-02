/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_ZIP_H
#define BHARAT_ZIP_H

#include <stddef.h>
#include <stdint.h>
#include "deflate.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build-time product toggle: set BH_ZIP_ENABLE=0 to compile the reader out. */
#ifndef BH_ZIP_ENABLE
#define BH_ZIP_ENABLE 1
#endif

#ifndef BH_ZIP_DEFAULT_MAX_ARCHIVE_SIZE
#define BH_ZIP_DEFAULT_MAX_ARCHIVE_SIZE (128ull * 1024ull * 1024ull)
#endif
#ifndef BH_ZIP_DEFAULT_MAX_ENTRIES
#define BH_ZIP_DEFAULT_MAX_ENTRIES 4096u
#endif
#ifndef BH_ZIP_DEFAULT_MAX_ENTRY_SIZE
#define BH_ZIP_DEFAULT_MAX_ENTRY_SIZE (16ull * 1024ull * 1024ull)
#endif
#ifndef BH_ZIP_DEFAULT_MAX_TOTAL_UNCOMPRESSED
#define BH_ZIP_DEFAULT_MAX_TOTAL_UNCOMPRESSED (64ull * 1024ull * 1024ull)
#endif
#ifndef BH_ZIP_DEFAULT_MAX_WORK
#define BH_ZIP_DEFAULT_MAX_WORK (64ull * 1024ull * 1024ull)
#endif
#ifndef BH_ZIP_DEFAULT_MAX_FILENAME
#define BH_ZIP_DEFAULT_MAX_FILENAME 1024u
#endif
#ifndef BH_ZIP_DEFAULT_MAX_PATH_DEPTH
#define BH_ZIP_DEFAULT_MAX_PATH_DEPTH 32u
#endif

typedef enum {
    BH_ZIP_OK = 0,
    BH_ZIP_ERR_INVALID_ARGUMENT = -1,
    BH_ZIP_ERR_TRUNCATED = -2,
    BH_ZIP_ERR_MALFORMED = -3,
    BH_ZIP_ERR_UNSUPPORTED = -4,
    BH_ZIP_ERR_ENCRYPTED = -5,
    BH_ZIP_ERR_ZIP64 = -6,
    BH_ZIP_ERR_MULTI_DISK = -7,
    BH_ZIP_ERR_PATH = -8,
    BH_ZIP_ERR_ENCODING = -9,
    BH_ZIP_ERR_DUPLICATE = -10,
    BH_ZIP_ERR_LIMIT = -11,
    BH_ZIP_ERR_OVERLAP = -12,
    BH_ZIP_ERR_CRC = -13,
    BH_ZIP_ERR_DECOMPRESS = -14,
    BH_ZIP_ERR_BUDGET = -15,
    BH_ZIP_ERR_BUFFER_TOO_SMALL = -16,
    BH_ZIP_ERR_IO = -17,
    BH_ZIP_ERR_NOT_VALIDATED = -18
} bh_zip_status_t;

typedef struct {
    uint64_t max_archive_size;
    uint32_t max_entries;
    uint64_t max_entry_size;
    uint64_t max_total_uncompressed;
    uint64_t max_work;
    uint32_t max_filename_length;
    uint32_t max_comment_length;
    uint32_t max_extra_field_length;
    uint32_t max_path_depth;
} bh_zip_limits_t;

/* Bounded random-access byte source. read_at returns the number of bytes
   copied, and must return 0 or a short count on I/O error or end of data. */
typedef struct {
    size_t (*read_at)(void *ctx, uint64_t offset, void *dst, size_t len);
    void *ctx;
    uint64_t size;
} bh_zip_io_t;

typedef struct {
    const uint8_t *data;
    size_t size;
} bh_zip_mem_ctx_t;

typedef enum {
    BH_ZIP_ENTRY_FILE = 0,
    BH_ZIP_ENTRY_DIRECTORY = 1
} bh_zip_entry_type_t;

typedef struct {
    uint32_t name_offset;      /* offset into reader name arena */
    uint16_t name_len;         /* bytes, not counting NUL */
    uint16_t flags;
    uint16_t method;
    uint16_t version_made_by;
    uint16_t version_needed;
    uint16_t mod_time;
    uint16_t mod_date;
    uint16_t internal_attrs;
    uint32_t external_attrs;
    uint32_t crc32;
    uint64_t compressed_size;
    uint64_t uncompressed_size;
    uint64_t local_header_offset;
    uint64_t data_offset;
    uint64_t record_end_offset; /* end of local header + data + descriptor */
    uint8_t entry_type;
    uint8_t utf8;
    uint8_t has_data_descriptor;
    uint8_t reserved;
} bh_zip_entry_t;

typedef struct {
    bh_zip_io_t io;
    bh_zip_limits_t limits;
    bh_zip_entry_t *entries;
    uint32_t entry_cap;
    uint32_t entry_count;
    char *name_buf;
    size_t name_buf_cap;
    size_t name_buf_used;
    uint64_t eocd_offset;
    uint64_t cd_offset;
    uint64_t cd_size;
    uint64_t comment_offset;
    uint16_t comment_length;
    uint8_t validated;
} bh_zip_t;

/* Fill a limits structure with deterministic profile defaults. */
void bh_zip_limits_default(bh_zip_limits_t *out);

/* Build a memory-backed I/O object. ctx must outlive the reader. */
void bh_zip_io_memory_init(bh_zip_io_t *io, bh_zip_mem_ctx_t *ctx,
                           const void *data, size_t size);

/* Initialize a reader over caller-owned entry array and filename arena.
   limits may be NULL for defaults. No heap allocation is performed. */
bh_zip_status_t bh_zip_init(bh_zip_t *zip, bh_zip_io_t io,
                            const bh_zip_limits_t *limits,
                            bh_zip_entry_t *entries, uint32_t entry_cap,
                            char *name_buf, size_t name_buf_cap);

/* Parse and validate the archive: EOCD, central directory, local headers,
   data descriptors, path safety, duplicates, sizes and overlapping ranges. */
bh_zip_status_t bh_zip_validate(bh_zip_t *zip);

uint32_t bh_zip_entry_count(const bh_zip_t *zip);
const bh_zip_entry_t *bh_zip_entry_at(const bh_zip_t *zip, uint32_t index);
const char *bh_zip_entry_name(const bh_zip_t *zip, const bh_zip_entry_t *entry,
                              size_t *out_len);
bh_zip_entry_type_t bh_zip_entry_type(const bh_zip_entry_t *entry);
const bh_zip_entry_t *bh_zip_find(const bh_zip_t *zip, const char *name, size_t name_len);

/* Read one entry into a caller-owned buffer. Decompresses method 8 entries
   with the supplied workspace (required for method 8, may be NULL for stored)
   and verifies CRC32. The full uncompressed entry must fit in dst. */
bh_zip_status_t bh_zip_read_entry(bh_zip_t *zip, const bh_zip_entry_t *entry,
                                  uint8_t *dst, size_t dst_cap,
                                  bh_deflate_workspace_t *ws,
                                  size_t *out_size);

bh_zip_status_t bh_zip_read_entry_by_name(bh_zip_t *zip, const char *name, size_t name_len,
                                          uint8_t *dst, size_t dst_cap,
                                          bh_deflate_workspace_t *ws,
                                          size_t *out_size);

/* Copy the archive comment (EOCD comment) into dst. */
bh_zip_status_t bh_zip_read_comment(const bh_zip_t *zip, char *dst, size_t dst_cap,
                                    size_t *out_len);

void bh_zip_close(bh_zip_t *zip);
const char *bh_zip_status_string(bh_zip_status_t status);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_ZIP_H */
