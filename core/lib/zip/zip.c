/* SPDX-License-Identifier: MIT */
/*
 * Secure, portable, freestanding ZIP archive reader.
 *
 * The reader never writes to a filesystem and never allocates heap memory.
 * All entry metadata and filenames live in caller-owned buffers. Compressed
 * data is streamed from the bounded I/O interface into the DEFLATE decoder,
 * so only one uncompressed entry buffer is required at a time.
 *
 * ZIP64, encryption, multi-disk archives, symlinks and special files are
 * rejected explicitly.
 */
#include "zip.h"

#if BH_ZIP_ENABLE

#include "deflate.h"
#include "bh_utf8.h"
#include "crc.h"

/* Supported general purpose flags: deflate options (1,2), data descriptor (3),
   UTF-8 names (11). Encryption and all other bits are rejected. */
#define ZIP_ALLOWED_FLAGS 0x080Eu

/* ---------- small helpers ---------- */

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int add_u64(uint64_t a, uint64_t b, uint64_t *out) {
    if (a > UINT64_MAX - b) return -1;
    *out = a + b;
    return 0;
}

static bh_zip_status_t read_exact(const bh_zip_t *z, uint64_t offset,
                                  void *dst, size_t len) {
    if (len == 0) return BH_ZIP_OK;
    if (z->io.read_at == NULL) return BH_ZIP_ERR_INVALID_ARGUMENT;
    if (offset > z->io.size || (uint64_t)len > z->io.size - offset) {
        return BH_ZIP_ERR_TRUNCATED;
    }
    size_t got = z->io.read_at(z->io.ctx, offset, dst, len);
    if (got != len) return BH_ZIP_ERR_IO;
    return BH_ZIP_OK;
}

/* ---------- memory I/O ---------- */

static size_t mem_read_at(void *ctx, uint64_t offset, void *dst, size_t len) {
    bh_zip_mem_ctx_t *m = (bh_zip_mem_ctx_t *)ctx;
    if (m == NULL || m->data == NULL) return 0;
    if (offset > (uint64_t)m->size) return 0;
    uint64_t avail = (uint64_t)m->size - offset;
    if ((uint64_t)len > avail) len = (size_t)avail;
    const uint8_t *src = m->data + (size_t)offset;
    uint8_t *out = (uint8_t *)dst;
    for (size_t i = 0; i < len; i++) out[i] = src[i];
    return len;
}

void bh_zip_io_memory_init(bh_zip_io_t *io, bh_zip_mem_ctx_t *ctx,
                           const void *data, size_t size) {
    ctx->data = (const uint8_t *)data;
    ctx->size = size;
    io->read_at = mem_read_at;
    io->ctx = ctx;
    io->size = (uint64_t)size;
}

void bh_zip_limits_default(bh_zip_limits_t *out) {
    if (out == NULL) return;
    out->max_archive_size = BH_ZIP_DEFAULT_MAX_ARCHIVE_SIZE;
    out->max_entries = BH_ZIP_DEFAULT_MAX_ENTRIES;
    out->max_entry_size = BH_ZIP_DEFAULT_MAX_ENTRY_SIZE;
    out->max_total_uncompressed = BH_ZIP_DEFAULT_MAX_TOTAL_UNCOMPRESSED;
    out->max_work = BH_ZIP_DEFAULT_MAX_WORK;
    out->max_filename_length = BH_ZIP_DEFAULT_MAX_FILENAME;
    out->max_comment_length = 0xFFFFu;
    out->max_extra_field_length = 0xFFFFu;
    out->max_path_depth = BH_ZIP_DEFAULT_MAX_PATH_DEPTH;
}

/* ---------- name validation ---------- */

static int ascii_printable(uint8_t c) {
    return c >= 0x20u && c <= 0x7Eu;
}

/* Validate and normalize path rules. Returns error or OK, sets *is_dir_name. */
static bh_zip_status_t validate_name(const uint8_t *name, size_t len,
                                     uint16_t flags, const bh_zip_limits_t *lim,
                                     int *is_dir_name) {
    *is_dir_name = 0;
    if (len == 0 || len > lim->max_filename_length || len > 0xFFFFu) {
        return BH_ZIP_ERR_LIMIT;
    }
    if (flags & 0x0800u) {
        if (bh_utf8_validate((const char *)name, len) != BH_UTF8_OK) {
            return BH_ZIP_ERR_ENCODING;
        }
        for (size_t i = 0; i < len; i++) {
            uint8_t c = name[i];
            if (c < 0x20u || c == 0x7Fu) return BH_ZIP_ERR_PATH;
        }
    } else {
        for (size_t i = 0; i < len; i++) {
            if (!ascii_printable(name[i])) return BH_ZIP_ERR_ENCODING;
        }
    }
    /* Reject absolute paths, drive letters, UNC and mixed separators. */
    if (name[0] == '/') return BH_ZIP_ERR_PATH;
    for (size_t i = 0; i < len; i++) {
        uint8_t c = name[i];
        if (c == '\\' || c == ':') return BH_ZIP_ERR_PATH;
    }
    if (name[len - 1] == '/') {
        *is_dir_name = 1;
        if (len == 1) return BH_ZIP_ERR_PATH;
    }
    /* Check each segment: no empty, "." or ".." segments. */
    size_t seg_start = 0;
    uint32_t depth = 0;
    for (size_t i = 0; i <= len; i++) {
        if (i == len || name[i] == '/') {
            size_t seg_len = i - seg_start;
            if (seg_len == 0) {
                if (i == len && name[len - 1] == '/') break; /* trailing slash */
                return BH_ZIP_ERR_PATH;
            }
            if (seg_len == 1 && name[seg_start] == '.') return BH_ZIP_ERR_PATH;
            if (seg_len == 2 && name[seg_start] == '.' && name[seg_start + 1] == '.') {
                return BH_ZIP_ERR_PATH;
            }
            depth++;
            if (depth > lim->max_path_depth) return BH_ZIP_ERR_LIMIT;
            seg_start = i + 1;
        }
    }
    return BH_ZIP_OK;
}

/* Compare normalized names: trailing slash is ignored for duplicate checks. */
static int names_equal(const char *a, size_t alen, const char *b, size_t blen) {
    if (alen > 0 && a[alen - 1] == '/') alen--;
    if (blen > 0 && b[blen - 1] == '/') blen--;
    if (alen != blen) return 0;
    for (size_t i = 0; i < alen; i++) {
        if (a[i] != b[i]) return 0;
    }
    return 1;
}

/* ---------- extra field validation ---------- */

static bh_zip_status_t validate_extra(const bh_zip_t *z, uint64_t offset,
                                      uint32_t len) {
    if (len > z->limits.max_extra_field_length) return BH_ZIP_ERR_LIMIT;
    uint64_t pos = offset;
    uint64_t end = offset + len;
    while (pos < end) {
        if (end - pos < 4) return BH_ZIP_ERR_MALFORMED;
        uint8_t hdr[4];
        bh_zip_status_t st = read_exact(z, pos, hdr, 4);
        if (st != BH_ZIP_OK) return st;
        uint16_t id = rd16(hdr);
        uint16_t sz = rd16(hdr + 2);
        pos += 4;
        if ((uint64_t)sz > end - pos) return BH_ZIP_ERR_MALFORMED;
        if (id == 0x0001u) return BH_ZIP_ERR_ZIP64;
        if (id == 0x9901u || id == 0x0017u) return BH_ZIP_ERR_ENCRYPTED;
        pos += sz;
    }
    return BH_ZIP_OK;
}

/* ---------- EOCD ---------- */

static bh_zip_status_t find_eocd(const bh_zip_t *z, uint64_t *out_off) {
    uint64_t size = z->io.size;
    if (size < 22) return BH_ZIP_ERR_TRUNCATED;
    uint64_t max_pos = size - 22;
    uint64_t min_pos = (size > (22u + 65535u)) ? size - (22u + 65535u) : 0;
    uint8_t buf[1024];
    uint64_t end = size;
    for (;;) {
        uint64_t start = (end - min_pos > sizeof(buf)) ? end - sizeof(buf) : min_pos;
        size_t len = (size_t)(end - start);
        bh_zip_status_t st = read_exact(z, start, buf, len);
        if (st != BH_ZIP_OK) return st;
        for (size_t i = len; i >= 4; i--) {
            uint64_t pos = start + (uint64_t)(i - 4);
            if (pos > max_pos) continue;
            if (rd32(buf + (i - 4)) != 0x06054b50u) continue;
            uint8_t eocd[22];
            st = read_exact(z, pos, eocd, 22);
            if (st != BH_ZIP_OK) return st;
            uint16_t clen = rd16(eocd + 20);
            if ((uint64_t)clen == size - (pos + 22)) {
                *out_off = pos;
                return BH_ZIP_OK;
            }
        }
        if (start == min_pos) break;
        end = start + 3; /* overlap so signatures spanning blocks are found */
    }
    return BH_ZIP_ERR_MALFORMED;
}

/* ---------- central directory parsing ---------- */

static bh_zip_status_t parse_central(bh_zip_t *z, uint32_t total_entries,
                                     uint64_t cd_offset, uint64_t cd_size,
                                     uint64_t eocd_offset) {
    const bh_zip_limits_t *lim = &z->limits;
    uint64_t cursor = cd_offset;
    uint64_t cd_end = cd_offset + cd_size;
    if (cd_end > eocd_offset || cd_end < cd_offset) return BH_ZIP_ERR_MALFORMED;
    if ((uint64_t)total_entries * 46u > cd_size) return BH_ZIP_ERR_MALFORMED;

    uint64_t total_uncompressed = 0;

    for (uint32_t i = 0; i < total_entries; i++) {
        if (cd_end - cursor < 46) return BH_ZIP_ERR_TRUNCATED;
        uint8_t h[46];
        bh_zip_status_t st = read_exact(z, cursor, h, 46);
        if (st != BH_ZIP_OK) return st;
        if (rd32(h) != 0x02014b50u) return BH_ZIP_ERR_MALFORMED;

        bh_zip_entry_t e;
        e.version_made_by = rd16(h + 4);
        e.version_needed = rd16(h + 6);
        e.flags = rd16(h + 8);
        e.method = rd16(h + 10);
        e.mod_time = rd16(h + 12);
        e.mod_date = rd16(h + 14);
        e.crc32 = rd32(h + 16);
        uint32_t comp32 = rd32(h + 20);
        uint32_t uncomp32 = rd32(h + 24);
        uint16_t nlen = rd16(h + 28);
        uint16_t elen = rd16(h + 30);
        uint16_t clen = rd16(h + 32);
        uint16_t disk_start = rd16(h + 34);
        e.internal_attrs = rd16(h + 36);
        e.external_attrs = rd32(h + 38);
        uint32_t local32 = rd32(h + 42);
        e.reserved = 0;
        e.has_data_descriptor = (uint8_t)((e.flags & 0x0008u) != 0);

        if (e.flags & 0x0001u || e.flags & 0x0040u) return BH_ZIP_ERR_ENCRYPTED;
        if (e.flags & 0x2000u) return BH_ZIP_ERR_UNSUPPORTED; /* masked headers */
        if (e.flags & (uint16_t)~ZIP_ALLOWED_FLAGS) return BH_ZIP_ERR_UNSUPPORTED;
        if (e.method != 0 && e.method != 8) return BH_ZIP_ERR_UNSUPPORTED;

        if (disk_start != 0) {
            if (disk_start == 0xFFFFu) return BH_ZIP_ERR_ZIP64;
            return BH_ZIP_ERR_MULTI_DISK;
        }
        if (comp32 == 0xFFFFFFFFu || uncomp32 == 0xFFFFFFFFu || local32 == 0xFFFFFFFFu) {
            return BH_ZIP_ERR_ZIP64;
        }
        if (nlen == 0) return BH_ZIP_ERR_MALFORMED;
        if (nlen > lim->max_filename_length) return BH_ZIP_ERR_LIMIT;
        if (elen > lim->max_extra_field_length) return BH_ZIP_ERR_LIMIT;
        if ((uint64_t)nlen + elen + clen > cd_end - cursor - 46) {
            return BH_ZIP_ERR_TRUNCATED;
        }
        if ((uint64_t)uncomp32 > lim->max_entry_size) return BH_ZIP_ERR_LIMIT;
        if (add_u64(total_uncompressed, (uint64_t)uncomp32, &total_uncompressed) != 0 ||
            total_uncompressed > lim->max_total_uncompressed) {
            return BH_ZIP_ERR_LIMIT;
        }

        e.compressed_size = comp32;
        e.uncompressed_size = uncomp32;
        e.local_header_offset = local32;
        e.name_len = nlen;

        /* Copy name into caller arena (with trailing NUL). */
        if (z->name_buf_used + (size_t)nlen + 1 > z->name_buf_cap) {
            return BH_ZIP_ERR_LIMIT;
        }
        if (z->name_buf_used + (size_t)nlen + 1 > 0xFFFFFFFFu) return BH_ZIP_ERR_LIMIT;
        e.name_offset = (uint32_t)z->name_buf_used;
        char *name = z->name_buf + z->name_buf_used;
        st = read_exact(z, cursor + 46, name, nlen);
        if (st != BH_ZIP_OK) return st;
        name[nlen] = '\0';
        z->name_buf_used += (size_t)nlen + 1;

        int is_dir_name = 0;
        st = validate_name((const uint8_t *)name, nlen, e.flags, lim, &is_dir_name);
        if (st != BH_ZIP_OK) return st;

        /* Extra field validation (reject ZIP64 and encryption extras). */
        st = validate_extra(z, cursor + 46 + nlen, elen);
        if (st != BH_ZIP_OK) return st;

        /* Entry type from external attributes. */
        uint8_t made_os = (uint8_t)(e.version_made_by >> 8);
        uint16_t unix_mode = (made_os == 3) ? (uint16_t)(e.external_attrs >> 16) : 0;
        uint16_t ftype = (uint16_t)(unix_mode & 0xF000u);
        if (ftype != 0 && ftype != 0x4000u && ftype != 0x8000u) {
            return BH_ZIP_ERR_UNSUPPORTED; /* symlink or special file */
        }
        int is_dir = is_dir_name || ftype == 0x4000u ||
                     ((e.external_attrs & 0x10u) != 0 && made_os != 3);
        if (is_dir_name && ftype == 0x8000u) return BH_ZIP_ERR_MALFORMED;
        if (is_dir) {
            if (e.uncompressed_size != 0 || e.compressed_size != 0 || e.method != 0) {
                return BH_ZIP_ERR_MALFORMED;
            }
            e.entry_type = BH_ZIP_ENTRY_DIRECTORY;
        } else {
            e.entry_type = BH_ZIP_ENTRY_FILE;
        }
        e.utf8 = (uint8_t)((e.flags & 0x0800u) != 0);

        /* Duplicate normalized names. */
        for (uint32_t j = 0; j < i; j++) {
            const bh_zip_entry_t *prev = &z->entries[j];
            if (names_equal(z->name_buf + prev->name_offset, prev->name_len,
                            name, nlen)) {
                return BH_ZIP_ERR_DUPLICATE;
            }
        }

        z->entries[i] = e;
        z->entry_count = i + 1;
        cursor += 46u + nlen + elen + clen;
    }

    if (cursor != cd_end) return BH_ZIP_ERR_MALFORMED;

    return BH_ZIP_OK;
}

/* ---------- local header validation ---------- */

/* Validate the local header and optional data descriptor of one entry.
   Reused by read_entry to detect I/O changes after validation. */
static bh_zip_status_t validate_local(bh_zip_t *z, const bh_zip_entry_t *e,
                                      bh_zip_entry_t *out_entry) {
    uint64_t off = e->local_header_offset;
    if (off > z->cd_offset || z->cd_offset - off < 30) return BH_ZIP_ERR_MALFORMED;
    uint8_t h[30];
    bh_zip_status_t st = read_exact(z, off, h, 30);
    if (st != BH_ZIP_OK) return st;
    if (rd32(h) != 0x04034b50u) return BH_ZIP_ERR_MALFORMED;

    uint16_t lflags = rd16(h + 6);
    uint16_t lmethod = rd16(h + 8);
    uint32_t lcrc = rd32(h + 14);
    uint32_t lcomp = rd32(h + 18);
    uint32_t luncomp = rd32(h + 22);
    uint16_t lnlen = rd16(h + 26);
    uint16_t lelen = rd16(h + 28);

    if (lflags & 0x0001u || lflags & 0x0040u) return BH_ZIP_ERR_ENCRYPTED;
    if (lflags & 0x2000u) return BH_ZIP_ERR_UNSUPPORTED;
    if (lflags & (uint16_t)~ZIP_ALLOWED_FLAGS) return BH_ZIP_ERR_UNSUPPORTED;
    if (lmethod != e->method) return BH_ZIP_ERR_MALFORMED;
    if (lnlen != e->name_len) return BH_ZIP_ERR_MALFORMED;
    if (((lflags & 0x0008u) != 0) != (e->has_data_descriptor != 0)) {
        return BH_ZIP_ERR_MALFORMED;
    }
    if (lcomp == 0xFFFFFFFFu || luncomp == 0xFFFFFFFFu) return BH_ZIP_ERR_ZIP64;

    uint64_t name_off = off + 30;
    uint64_t extra_off;
    if (add_u64(name_off, lnlen, &extra_off) != 0 || extra_off > z->cd_offset) {
        return BH_ZIP_ERR_MALFORMED;
    }
    /* Compare local name with central name. */
    const char *cname = z->name_buf + e->name_offset;
    uint8_t nb[64];
    size_t done = 0;
    while (done < lnlen) {
        size_t chunk = lnlen - done;
        if (chunk > sizeof(nb)) chunk = sizeof(nb);
        st = read_exact(z, name_off + done, nb, chunk);
        if (st != BH_ZIP_OK) return st;
        for (size_t k = 0; k < chunk; k++) {
            if (nb[k] != (uint8_t)cname[done + k]) return BH_ZIP_ERR_MALFORMED;
        }
        done += chunk;
    }

    st = validate_extra(z, extra_off, lelen);
    if (st != BH_ZIP_OK) return st;

    uint64_t data_off;
    if (add_u64(extra_off, lelen, &data_off) != 0 || data_off > z->cd_offset) {
        return BH_ZIP_ERR_MALFORMED;
    }
    if (e->compressed_size > z->cd_offset - data_off) return BH_ZIP_ERR_MALFORMED;
    uint64_t data_end = data_off + e->compressed_size;

    if (!e->has_data_descriptor) {
        if (lcrc != e->crc32 || (uint64_t)lcomp != e->compressed_size ||
            (uint64_t)luncomp != e->uncompressed_size) {
            return BH_ZIP_ERR_MALFORMED;
        }
    } else {
        if (lcrc != 0 && lcrc != e->crc32) return BH_ZIP_ERR_MALFORMED;
        if (lcomp != 0 && (uint64_t)lcomp != e->compressed_size) return BH_ZIP_ERR_MALFORMED;
        if (luncomp != 0 && (uint64_t)luncomp != e->uncompressed_size) return BH_ZIP_ERR_MALFORMED;
    }

    uint64_t record_end = data_end;
    if (e->has_data_descriptor) {
        if (data_end > z->cd_offset || z->cd_offset - data_end < 12) {
            return BH_ZIP_ERR_MALFORMED;
        }
        uint8_t d[16];
        size_t need = 4;
        st = read_exact(z, data_end, d, need);
        if (st != BH_ZIP_OK) return st;
        uint32_t first = rd32(d);
        size_t desc_len;
        uint32_t dcrc, dcomp, duncomp;
        if (first == 0x08074b50u) {
            if (z->cd_offset - data_end < 16) return BH_ZIP_ERR_MALFORMED;
            st = read_exact(z, data_end, d, 16);
            if (st != BH_ZIP_OK) return st;
            dcrc = rd32(d + 4);
            dcomp = rd32(d + 8);
            duncomp = rd32(d + 12);
            if (dcomp == 0xFFFFFFFFu || duncomp == 0xFFFFFFFFu) return BH_ZIP_ERR_ZIP64;
            desc_len = 16;
        } else {
            if (z->cd_offset - data_end < 12) return BH_ZIP_ERR_MALFORMED;
            st = read_exact(z, data_end, d, 12);
            if (st != BH_ZIP_OK) return st;
            dcrc = rd32(d);
            dcomp = rd32(d + 4);
            duncomp = rd32(d + 8);
            if (dcomp == 0xFFFFFFFFu || duncomp == 0xFFFFFFFFu) return BH_ZIP_ERR_ZIP64;
            desc_len = 12;
        }
        if (dcrc != e->crc32 || (uint64_t)dcomp != e->compressed_size ||
            (uint64_t)duncomp != e->uncompressed_size) {
            return BH_ZIP_ERR_MALFORMED;
        }
        record_end = data_end + desc_len;
    }

    if (out_entry != NULL) {
        out_entry->data_offset = data_off;
        out_entry->record_end_offset = record_end;
    } else if (e->data_offset != data_off) {
        return BH_ZIP_ERR_MALFORMED;
    }
    return BH_ZIP_OK;
}

/* ---------- public API ---------- */

bh_zip_status_t bh_zip_init(bh_zip_t *zip, bh_zip_io_t io,
                            const bh_zip_limits_t *limits,
                            bh_zip_entry_t *entries, uint32_t entry_cap,
                            char *name_buf, size_t name_buf_cap) {
    if (zip == NULL || io.read_at == NULL || entries == NULL || name_buf == NULL) {
        return BH_ZIP_ERR_INVALID_ARGUMENT;
    }
    zip->io = io;
    if (limits != NULL) {
        zip->limits = *limits;
    } else {
        bh_zip_limits_default(&zip->limits);
    }
    if (zip->limits.max_filename_length == 0 ||
        zip->limits.max_filename_length > 0xFFFFu ||
        zip->limits.max_entries == 0 || zip->limits.max_entry_size == 0 ||
        zip->limits.max_archive_size == 0) {
        return BH_ZIP_ERR_INVALID_ARGUMENT;
    }
    zip->entries = entries;
    zip->entry_cap = entry_cap;
    zip->entry_count = 0;
    zip->name_buf = name_buf;
    zip->name_buf_cap = name_buf_cap;
    zip->name_buf_used = 0;
    zip->eocd_offset = 0;
    zip->cd_offset = 0;
    zip->cd_size = 0;
    zip->comment_offset = 0;
    zip->comment_length = 0;
    zip->validated = 0;
    return BH_ZIP_OK;
}

bh_zip_status_t bh_zip_validate(bh_zip_t *zip) {
    if (zip == NULL || zip->entries == NULL || zip->name_buf == NULL) {
        return BH_ZIP_ERR_INVALID_ARGUMENT;
    }
    zip->validated = 0;
    zip->entry_count = 0;
    zip->name_buf_used = 0;
    if (zip->io.size < 22) return BH_ZIP_ERR_TRUNCATED;
    if (zip->io.size > zip->limits.max_archive_size) return BH_ZIP_ERR_LIMIT;

    uint64_t eocd_off = 0;
    bh_zip_status_t st = find_eocd(zip, &eocd_off);
    if (st != BH_ZIP_OK) return st;

    uint8_t e[22];
    st = read_exact(zip, eocd_off, e, 22);
    if (st != BH_ZIP_OK) return st;
    uint16_t disk_no = rd16(e + 4);
    uint16_t cd_disk = rd16(e + 6);
    uint16_t entries_disk = rd16(e + 8);
    uint16_t entries_total = rd16(e + 10);
    uint32_t cd_size = rd32(e + 12);
    uint32_t cd_offset = rd32(e + 16);
    uint16_t comment_len = rd16(e + 20);

    if (disk_no != 0 || cd_disk != 0 || entries_disk != entries_total) {
        return BH_ZIP_ERR_MULTI_DISK;
    }
    if (entries_total == 0xFFFFu || cd_size == 0xFFFFFFFFu || cd_offset == 0xFFFFFFFFu) {
        return BH_ZIP_ERR_ZIP64;
    }
    if ((uint64_t)entries_total > zip->limits.max_entries ||
        entries_total > zip->entry_cap) {
        return BH_ZIP_ERR_LIMIT;
    }
    if (comment_len > zip->limits.max_comment_length) return BH_ZIP_ERR_LIMIT;
    uint64_t cd_end;
    if (add_u64(cd_offset, cd_size, &cd_end) != 0 || cd_end > eocd_off) {
        return BH_ZIP_ERR_MALFORMED;
    }

    zip->eocd_offset = eocd_off;
    zip->cd_offset = cd_offset;
    zip->cd_size = cd_size;
    zip->comment_offset = eocd_off + 22;
    zip->comment_length = comment_len;

    st = parse_central(zip, entries_total, cd_offset, cd_size, eocd_off);
    if (st != BH_ZIP_OK) return st;

    for (uint32_t i = 0; i < zip->entry_count; i++) {
        bh_zip_entry_t src = zip->entries[i];
        st = validate_local(zip, &src, &zip->entries[i]);
        if (st != BH_ZIP_OK) return st;
    }

    /* Reject overlapping local records (including headers and descriptors). */
    for (uint32_t i = 0; i < zip->entry_count; i++) {
        const bh_zip_entry_t *a = &zip->entries[i];
        for (uint32_t j = i + 1; j < zip->entry_count; j++) {
            const bh_zip_entry_t *b = &zip->entries[j];
            if (a->local_header_offset < b->record_end_offset &&
                b->local_header_offset < a->record_end_offset) {
                return BH_ZIP_ERR_OVERLAP;
            }
        }
    }

    zip->validated = 1;
    return BH_ZIP_OK;
}

uint32_t bh_zip_entry_count(const bh_zip_t *zip) {
    return zip != NULL ? zip->entry_count : 0;
}

const bh_zip_entry_t *bh_zip_entry_at(const bh_zip_t *zip, uint32_t index) {
    if (zip == NULL || index >= zip->entry_count) return NULL;
    return &zip->entries[index];
}

const char *bh_zip_entry_name(const bh_zip_t *zip, const bh_zip_entry_t *entry,
                              size_t *out_len) {
    if (zip == NULL || entry == NULL || zip->name_buf == NULL) return NULL;
    if (entry->name_offset + entry->name_len >= zip->name_buf_cap) return NULL;
    if (out_len != NULL) *out_len = entry->name_len;
    return zip->name_buf + entry->name_offset;
}

bh_zip_entry_type_t bh_zip_entry_type(const bh_zip_entry_t *entry) {
    if (entry == NULL) return BH_ZIP_ENTRY_FILE;
    return (bh_zip_entry_type_t)entry->entry_type;
}

const bh_zip_entry_t *bh_zip_find(const bh_zip_t *zip, const char *name, size_t name_len) {
    if (zip == NULL || name == NULL || !zip->validated) return NULL;
    for (uint32_t i = 0; i < zip->entry_count; i++) {
        const bh_zip_entry_t *e = &zip->entries[i];
        if (e->name_len == name_len) {
            const char *en = zip->name_buf + e->name_offset;
            int same = 1;
            for (size_t k = 0; k < name_len; k++) {
                if (en[k] != name[k]) { same = 0; break; }
            }
            if (same) return e;
        }
    }
    return NULL;
}

/* Streaming source constrained to one entry's compressed range. */
typedef struct {
    bh_zip_t *zip;
    uint64_t offset;
    uint64_t remaining;
    int io_error;
} zip_stream_ctx_t;

static size_t zip_stream_read(void *vctx, uint8_t *dst, size_t len) {
    zip_stream_ctx_t *c = (zip_stream_ctx_t *)vctx;
    if (c->remaining == 0) return 0;
    if ((uint64_t)len > c->remaining) len = (size_t)c->remaining;
    size_t got = c->zip->io.read_at(c->zip->io.ctx, c->offset, dst, len);
    if (got == 0 || got > len) {
        c->io_error = 1;
        return 0;
    }
    c->offset += got;
    c->remaining -= got;
    return got;
}

bh_zip_status_t bh_zip_read_entry(bh_zip_t *zip, const bh_zip_entry_t *entry,
                                  uint8_t *dst, size_t dst_cap,
                                  bh_deflate_workspace_t *ws,
                                  size_t *out_size) {
    if (zip == NULL || entry == NULL || !zip->validated) {
        return BH_ZIP_ERR_INVALID_ARGUMENT;
    }
    if (dst == NULL && entry->uncompressed_size != 0) return BH_ZIP_ERR_INVALID_ARGUMENT;
    if (entry < zip->entries || entry >= zip->entries + zip->entry_count) {
        return BH_ZIP_ERR_INVALID_ARGUMENT;
    }
    if (entry->entry_type != BH_ZIP_ENTRY_FILE) return BH_ZIP_ERR_UNSUPPORTED;
    if (entry->uncompressed_size > zip->limits.max_entry_size) return BH_ZIP_ERR_LIMIT;
    if (entry->uncompressed_size > (uint64_t)dst_cap) return BH_ZIP_ERR_BUFFER_TOO_SMALL;

    bh_zip_status_t st = validate_local(zip, entry, NULL);
    if (st != BH_ZIP_OK) return st;

    size_t expected = (size_t)entry->uncompressed_size;
    bh_zip_status_t result = BH_ZIP_OK;

    if (entry->method == 0) {
        if (entry->compressed_size != entry->uncompressed_size) {
            return BH_ZIP_ERR_MALFORMED;
        }
        uint64_t off = entry->data_offset;
        size_t done = 0;
        while (done < expected) {
            size_t chunk = expected - done;
            if (chunk > 4096) chunk = 4096;
            st = read_exact(zip, off + done, dst + done, chunk);
            if (st != BH_ZIP_OK) return st;
            done += chunk;
        }
    } else if (entry->method == 8) {
        if (ws == NULL) return BH_ZIP_ERR_INVALID_ARGUMENT;
        zip_stream_ctx_t sc;
        sc.zip = zip;
        sc.offset = entry->data_offset;
        sc.remaining = entry->compressed_size;
        sc.io_error = 0;
        bh_deflate_limits_t dl;
        dl.max_output_bytes = 0; /* capacity is limited by passing dst_cap=expected */
        dl.max_work = zip->limits.max_work;
        dl.window_size = 0;
        bh_deflate_result_t dr;
        bh_image_status_t ist = bh_deflate_inflate_raw_cb(zip_stream_read, &sc,
                                                          dst, expected, &dl, ws, &dr);
        if (sc.io_error) return BH_ZIP_ERR_IO;
        if (ist == BH_IMAGE_ERR_BUDGET_EXCEEDED) return BH_ZIP_ERR_BUDGET;
        if (ist == BH_IMAGE_ERR_BUFFER_TOO_SMALL) return BH_ZIP_ERR_DECOMPRESS;
        if (ist == BH_IMAGE_ERR_TRUNCATED) return BH_ZIP_ERR_TRUNCATED;
        if (ist == BH_IMAGE_ERR_UNSUPPORTED_FORMAT) return BH_ZIP_ERR_UNSUPPORTED;
        if (ist != BH_IMAGE_OK) return BH_ZIP_ERR_DECOMPRESS;
        if (dr.out_size != expected) return BH_ZIP_ERR_MALFORMED;
        if ((uint64_t)dr.in_consumed != entry->compressed_size) {
            return BH_ZIP_ERR_MALFORMED;
        }
    } else {
        return BH_ZIP_ERR_UNSUPPORTED;
    }

    uint32_t crc = bharat_msg_crc32_generic(dst, expected);
    if (crc != entry->crc32) result = BH_ZIP_ERR_CRC;
    if (result == BH_ZIP_OK && out_size != NULL) *out_size = expected;
    return result;
}

bh_zip_status_t bh_zip_read_entry_by_name(bh_zip_t *zip, const char *name, size_t name_len,
                                          uint8_t *dst, size_t dst_cap,
                                          bh_deflate_workspace_t *ws,
                                          size_t *out_size) {
    const bh_zip_entry_t *e = bh_zip_find(zip, name, name_len);
    if (e == NULL) return BH_ZIP_ERR_INVALID_ARGUMENT;
    return bh_zip_read_entry(zip, e, dst, dst_cap, ws, out_size);
}

bh_zip_status_t bh_zip_read_comment(const bh_zip_t *zip, char *dst, size_t dst_cap,
                                    size_t *out_len) {
    if (zip == NULL || dst == NULL || !zip->validated) return BH_ZIP_ERR_INVALID_ARGUMENT;
    size_t len = zip->comment_length;
    if (len > dst_cap) return BH_ZIP_ERR_BUFFER_TOO_SMALL;
    if (len > 0) {
        bh_zip_status_t st = read_exact(zip, zip->comment_offset, dst, len);
        if (st != BH_ZIP_OK) return st;
    }
    if (out_len != NULL) *out_len = len;
    return BH_ZIP_OK;
}

void bh_zip_close(bh_zip_t *zip) {
    if (zip == NULL) return;
    zip->validated = 0;
    zip->entry_count = 0;
    zip->name_buf_used = 0;
    zip->entries = NULL;
    zip->name_buf = NULL;
    zip->entry_cap = 0;
    zip->name_buf_cap = 0;
    zip->io.read_at = NULL;
    zip->io.ctx = NULL;
    zip->io.size = 0;
}

const char *bh_zip_status_string(bh_zip_status_t status) {
    switch (status) {
    case BH_ZIP_OK: return "ok";
    case BH_ZIP_ERR_INVALID_ARGUMENT: return "invalid argument";
    case BH_ZIP_ERR_TRUNCATED: return "truncated";
    case BH_ZIP_ERR_MALFORMED: return "malformed";
    case BH_ZIP_ERR_UNSUPPORTED: return "unsupported";
    case BH_ZIP_ERR_ENCRYPTED: return "encrypted";
    case BH_ZIP_ERR_ZIP64: return "zip64 unsupported";
    case BH_ZIP_ERR_MULTI_DISK: return "multi-disk unsupported";
    case BH_ZIP_ERR_PATH: return "unsafe path";
    case BH_ZIP_ERR_ENCODING: return "invalid filename encoding";
    case BH_ZIP_ERR_DUPLICATE: return "duplicate entry";
    case BH_ZIP_ERR_LIMIT: return "limit exceeded";
    case BH_ZIP_ERR_OVERLAP: return "overlapping records";
    case BH_ZIP_ERR_CRC: return "crc mismatch";
    case BH_ZIP_ERR_DECOMPRESS: return "deflate error";
    case BH_ZIP_ERR_BUDGET: return "work budget exceeded";
    case BH_ZIP_ERR_BUFFER_TOO_SMALL: return "buffer too small";
    case BH_ZIP_ERR_IO: return "io error";
    case BH_ZIP_ERR_NOT_VALIDATED: return "not validated";
    default: return "unknown";
    }
}

#else /* !BH_ZIP_ENABLE */

void bh_zip_limits_default(bh_zip_limits_t *out) { (void)out; }
void bh_zip_io_memory_init(bh_zip_io_t *io, bh_zip_mem_ctx_t *ctx,
                           const void *data, size_t size) {
    (void)io; (void)ctx; (void)data; (void)size;
}
bh_zip_status_t bh_zip_init(bh_zip_t *zip, bh_zip_io_t io, const bh_zip_limits_t *limits,
                            bh_zip_entry_t *entries, uint32_t entry_cap,
                            char *name_buf, size_t name_buf_cap) {
    (void)zip; (void)io; (void)limits; (void)entries; (void)entry_cap;
    (void)name_buf; (void)name_buf_cap;
    return BH_ZIP_ERR_UNSUPPORTED;
}
bh_zip_status_t bh_zip_validate(bh_zip_t *zip) { (void)zip; return BH_ZIP_ERR_UNSUPPORTED; }
uint32_t bh_zip_entry_count(const bh_zip_t *zip) { (void)zip; return 0; }
const bh_zip_entry_t *bh_zip_entry_at(const bh_zip_t *zip, uint32_t index) {
    (void)zip; (void)index; return NULL;
}
const char *bh_zip_entry_name(const bh_zip_t *zip, const bh_zip_entry_t *entry, size_t *out_len) {
    (void)zip; (void)entry; (void)out_len; return NULL;
}
bh_zip_entry_type_t bh_zip_entry_type(const bh_zip_entry_t *entry) {
    (void)entry; return BH_ZIP_ENTRY_FILE;
}
const bh_zip_entry_t *bh_zip_find(const bh_zip_t *zip, const char *name, size_t name_len) {
    (void)zip; (void)name; (void)name_len; return NULL;
}
bh_zip_status_t bh_zip_read_entry(bh_zip_t *zip, const bh_zip_entry_t *entry,
                                  uint8_t *dst, size_t dst_cap,
                                  bh_deflate_workspace_t *ws, size_t *out_size) {
    (void)zip; (void)entry; (void)dst; (void)dst_cap; (void)ws; (void)out_size;
    return BH_ZIP_ERR_UNSUPPORTED;
}
bh_zip_status_t bh_zip_read_entry_by_name(bh_zip_t *zip, const char *name, size_t name_len,
                                          uint8_t *dst, size_t dst_cap,
                                          bh_deflate_workspace_t *ws, size_t *out_size) {
    (void)zip; (void)name; (void)name_len; (void)dst; (void)dst_cap; (void)ws; (void)out_size;
    return BH_ZIP_ERR_UNSUPPORTED;
}
bh_zip_status_t bh_zip_read_comment(const bh_zip_t *zip, char *dst, size_t dst_cap, size_t *out_len) {
    (void)zip; (void)dst; (void)dst_cap; (void)out_len; return BH_ZIP_ERR_UNSUPPORTED;
}
void bh_zip_close(bh_zip_t *zip) { (void)zip; }
const char *bh_zip_status_string(bh_zip_status_t status) {
    (void)status; return "zip support disabled";
}

#endif /* BH_ZIP_ENABLE */
