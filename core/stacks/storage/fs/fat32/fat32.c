/* SPDX-License-Identifier: MIT */
#include "bharat/stacks/storage/fs/fat32.h"

#include <lib/base/string.h>

#if !BH_STORAGE_ENABLE_FAT32

bh_fat32_status_t bh_fat32_mount(bh_fat32_t *fs,
                                 bh_volume_t *volume,
                                 void *sector_buf,
                                 size_t sector_buf_size) {
    (void)fs;
    (void)volume;
    (void)sector_buf;
    (void)sector_buf_size;
    return BH_FAT32_ERR_DISABLED;
}

void bh_fat32_unmount(bh_fat32_t *fs) {
    if (fs) {
        memset(fs, 0, sizeof(*fs));
    }
}

bh_fat32_status_t bh_fat32_get_volume_info(const bh_fat32_t *fs,
                                           bh_fat32_volume_info_t *out) {
    (void)fs;
    (void)out;
    return BH_FAT32_ERR_DISABLED;
}

bh_fat32_status_t bh_fat32_stat(bh_fat32_t *fs,
                                const char *path,
                                bh_fat32_entry_t *out) {
    (void)fs;
    (void)path;
    (void)out;
    return BH_FAT32_ERR_DISABLED;
}

bh_fat32_status_t bh_fat32_open(bh_fat32_t *fs,
                                const char *path,
                                bh_fat32_file_t **out_file) {
    (void)fs;
    (void)path;
    (void)out_file;
    return BH_FAT32_ERR_DISABLED;
}

bh_fat32_status_t bh_fat32_file_query(const bh_fat32_t *fs,
                                      const bh_fat32_file_t *file,
                                      bh_fat32_file_info_t *out) {
    (void)fs;
    (void)file;
    (void)out;
    return BH_FAT32_ERR_DISABLED;
}

bh_fat32_status_t bh_fat32_seek(bh_fat32_t *fs,
                                bh_fat32_file_t *file,
                                uint64_t offset) {
    (void)fs;
    (void)file;
    (void)offset;
    return BH_FAT32_ERR_DISABLED;
}

bh_fat32_status_t bh_fat32_tell(const bh_fat32_t *fs,
                                const bh_fat32_file_t *file,
                                uint64_t *out_offset) {
    (void)fs;
    (void)file;
    (void)out_offset;
    return BH_FAT32_ERR_DISABLED;
}

bh_fat32_status_t bh_fat32_read(bh_fat32_t *fs,
                                bh_fat32_file_t *file,
                                void *buf,
                                size_t len,
                                size_t *out_read) {
    (void)fs;
    (void)file;
    (void)buf;
    (void)len;
    (void)out_read;
    return BH_FAT32_ERR_DISABLED;
}

bh_fat32_status_t bh_fat32_read_at(bh_fat32_t *fs,
                                   bh_fat32_file_t *file,
                                   uint64_t offset,
                                   void *buf,
                                   size_t len,
                                   size_t *out_read) {
    (void)fs;
    (void)file;
    (void)offset;
    (void)buf;
    (void)len;
    (void)out_read;
    return BH_FAT32_ERR_DISABLED;
}

bh_fat32_status_t bh_fat32_close(bh_fat32_t *fs, bh_fat32_file_t *file) {
    (void)fs;
    (void)file;
    return BH_FAT32_ERR_DISABLED;
}

bh_fat32_status_t bh_fat32_opendir(bh_fat32_t *fs,
                                   const char *path,
                                   bh_fat32_dir_t **out_dir) {
    (void)fs;
    (void)path;
    (void)out_dir;
    return BH_FAT32_ERR_DISABLED;
}

bh_fat32_status_t bh_fat32_readdir(bh_fat32_t *fs,
                                   bh_fat32_dir_t *dir,
                                   bh_fat32_entry_t *out_entry) {
    (void)fs;
    (void)dir;
    (void)out_entry;
    return BH_FAT32_ERR_DISABLED;
}

bh_fat32_status_t bh_fat32_closedir(bh_fat32_t *fs, bh_fat32_dir_t *dir) {
    (void)fs;
    (void)dir;
    return BH_FAT32_ERR_DISABLED;
}

bh_fat32_status_t bh_fat32_create(bh_fat32_t *fs, const char *path,
                                  bh_fat32_file_t **out_file) {
    (void)fs; (void)path; (void)out_file;
    return BH_FAT32_ERR_DISABLED;
}
bh_fat32_status_t bh_fat32_create_file(bh_fat32_t *fs, const char *path,
                                       bh_fat32_file_t **out_file) {
    (void)fs; (void)path; (void)out_file;
    return BH_FAT32_ERR_DISABLED;
}
bh_fat32_status_t bh_fat32_write(bh_fat32_t *fs, bh_fat32_file_t *file,
                                 const void *buf, size_t len,
                                 size_t *out_written) {
    (void)fs; (void)file; (void)buf; (void)len; (void)out_written;
    return BH_FAT32_ERR_DISABLED;
}
bh_fat32_status_t bh_fat32_write_at(bh_fat32_t *fs, bh_fat32_file_t *file,
                                    uint64_t offset, const void *buf, size_t len,
                                    size_t *out_written) {
    (void)fs; (void)file; (void)offset; (void)buf; (void)len; (void)out_written;
    return BH_FAT32_ERR_DISABLED;
}
bh_fat32_status_t bh_fat32_sync(bh_fat32_t *fs, bh_fat32_file_t *file) {
    (void)fs; (void)file;
    return BH_FAT32_ERR_DISABLED;
}
bh_fat32_status_t bh_fat32_flush(bh_fat32_t *fs, bh_fat32_file_t *file) {
    (void)fs; (void)file;
    return BH_FAT32_ERR_DISABLED;
}
bh_fat32_status_t bh_fat32_fsync(bh_fat32_t *fs, bh_fat32_file_t *file) {
    (void)fs; (void)file;
    return BH_FAT32_ERR_DISABLED;
}
bh_fat32_status_t bh_fat32_flush_volume(bh_fat32_t *fs) {
    (void)fs;
    return BH_FAT32_ERR_DISABLED;
}
bool bh_fat32_is_degraded(const bh_fat32_t *fs) {
    (void)fs;
    return true;
}

#else /* BH_STORAGE_ENABLE_FAT32 */

#define BH_FAT32_EOC_MIN 0x0FFFFFF8U
#define BH_FAT32_BAD_CLUSTER_ENTRY 0x0FFFFFF7U
#define BH_FAT32_RESERVED_MIN 0x0FFFFFF0U
#define BH_FAT32_MIN_CLUSTERS 65525U
#define BH_FAT32_MAX_CLUSTERS 0x0FFFFFEEU
#define BH_FAT32_LFN_MAX_SEQ 20U

typedef struct {
    uint32_t tortoise;
    uint64_t power;
    uint64_t lambda;
} bh_cycle_t;

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static bh_fat32_status_t map_partition_status(bh_partition_status_t st) {
    switch (st) {
    case BH_PARTITION_OK:
        return BH_FAT32_OK;
    case BH_PARTITION_ERR_IO:
        return BH_FAT32_ERR_IO;
    case BH_PARTITION_ERR_OUT_OF_RANGE:
    case BH_PARTITION_ERR_BAD_SIZE:
    case BH_PARTITION_ERR_OVERFLOW:
        return BH_FAT32_ERR_OUT_OF_RANGE;
    case BH_PARTITION_ERR_DEVICE_REMOVED:
        return BH_FAT32_ERR_DEVICE_REMOVED;
    case BH_PARTITION_ERR_READ_ONLY:
        return BH_FAT32_ERR_READ_ONLY;
    case BH_PARTITION_ERR_UNSUPPORTED:
    case BH_PARTITION_ERR_DISABLED:
        return BH_FAT32_ERR_UNSUPPORTED;
    case BH_PARTITION_ERR_INVALID_ARGUMENT:
    case BH_PARTITION_ERR_NOT_FOUND:
    case BH_PARTITION_ERR_CORRUPT:
    case BH_PARTITION_ERR_BAD_SIGNATURE:
    case BH_PARTITION_ERR_BAD_CRC:
    case BH_PARTITION_ERR_OVERLAP:
    case BH_PARTITION_ERR_LIMIT_EXCEEDED:
    default:
        return BH_FAT32_ERR_IO;
    }
}

static bh_fat32_status_t fs_check(bh_fat32_t *fs) {
    if (!fs || !fs->initialized || !fs->volume || !fs->sector_buf) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    if (!bh_volume_is_valid(fs->volume)) {
        return BH_FAT32_ERR_DEVICE_REMOVED;
    }
    return BH_FAT32_OK;
}

static bh_fat32_status_t read_sector_cached(bh_fat32_t *fs,
                                            uint64_t rel_lba,
                                            const uint8_t **out) {
    if (!fs || !fs->initialized || !fs->volume || !fs->sector_buf) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    if (!bh_volume_is_valid(fs->volume)) {
        return BH_FAT32_ERR_DEVICE_REMOVED;
    }
    if (rel_lba >= fs->total_sectors) {
        return BH_FAT32_ERR_OUT_OF_RANGE;
    }
    if (!(fs->buf_valid && fs->buf_lba == rel_lba)) {
        bh_partition_status_t pst =
            bh_volume_read(fs->volume, rel_lba, 1U, fs->sector_buf);
        if (pst != BH_PARTITION_OK) {
            return map_partition_status(pst);
        }
        fs->buf_lba = rel_lba;
        fs->buf_valid = true;
        fs->sectors_read++;
    }
    *out = fs->sector_buf;
    return BH_FAT32_OK;
}

static bh_fat32_status_t cluster_to_lba(const bh_fat32_t *fs,
                                        uint32_t cluster,
                                        uint64_t *out_lba) {
    if (cluster < 2U || cluster > fs->cluster_count + 1U) {
        return BH_FAT32_ERR_BAD_CLUSTER;
    }
    uint64_t rel = (uint64_t)(cluster - 2U) * (uint64_t)fs->sectors_per_cluster;
    uint64_t lba = fs->data_start_sector + rel;
    if (lba < fs->data_start_sector || lba >= fs->total_sectors) {
        return BH_FAT32_ERR_OUT_OF_RANGE;
    }
    if ((uint64_t)fs->sectors_per_cluster > fs->total_sectors - lba) {
        return BH_FAT32_ERR_OUT_OF_RANGE;
    }
    *out_lba = lba;
    return BH_FAT32_OK;
}

static bh_fat32_status_t fat_get_entry(bh_fat32_t *fs,
                                       uint32_t cluster,
                                       uint32_t *out_value) {
    if (cluster < 2U || cluster > fs->cluster_count + 1U) {
        return BH_FAT32_ERR_BAD_CLUSTER;
    }
    uint64_t byte_off = (uint64_t)cluster * 4ULL;
    uint64_t sector_index = byte_off / (uint64_t)fs->bytes_per_sector;
    uint32_t in_sector = (uint32_t)(byte_off % (uint64_t)fs->bytes_per_sector);
    if (sector_index >= (uint64_t)fs->fat_size_sectors) {
        return BH_FAT32_ERR_CORRUPT;
    }
    uint64_t rel_lba = fs->fat_start_sector + sector_index;
    if (rel_lba < fs->fat_start_sector || rel_lba >= fs->data_start_sector) {
        return BH_FAT32_ERR_OUT_OF_RANGE;
    }
    const uint8_t *buf = NULL;
    bh_fat32_status_t st = read_sector_cached(fs, rel_lba, &buf);
    if (st != BH_FAT32_OK) {
        return st;
    }
    *out_value = rd32(buf + in_sector) & 0x0FFFFFFFU;
    return BH_FAT32_OK;
}

static bh_fat32_status_t fat_next_cluster(bh_fat32_t *fs,
                                          uint32_t cluster,
                                          uint32_t *out_next,
                                          bool *out_eoc) {
    uint32_t value = 0U;
    bh_fat32_status_t st = fat_get_entry(fs, cluster, &value);
    if (st != BH_FAT32_OK) {
        return st;
    }
    if (value >= BH_FAT32_EOC_MIN) {
        *out_eoc = true;
        return BH_FAT32_OK;
    }
    if (value == 0U) {
        return BH_FAT32_ERR_BAD_CHAIN;
    }
    if (value == 1U) {
        return BH_FAT32_ERR_BAD_CLUSTER;
    }
    if (value == BH_FAT32_BAD_CLUSTER_ENTRY || value >= BH_FAT32_RESERVED_MIN) {
        return BH_FAT32_ERR_BAD_CLUSTER;
    }
    if (value > fs->cluster_count + 1U) {
        return BH_FAT32_ERR_BAD_CLUSTER;
    }
    *out_eoc = false;
    *out_next = value;
    return BH_FAT32_OK;
}

static void cycle_init(bh_cycle_t *cd, uint32_t start) {
    cd->tortoise = start;
    cd->power = 1ULL;
    cd->lambda = 0ULL;
}

static bool cycle_advance(bh_cycle_t *cd, uint32_t node) {
    cd->lambda++;
    if (node == cd->tortoise) {
        return true;
    }
    if (cd->lambda == cd->power) {
        cd->tortoise = node;
        cd->power <<= 1;
        cd->lambda = 0ULL;
    }
    return false;
}

/* ---------------- filename helpers ---------------- */

static char ascii_lower(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static bool name_match_ci(const char *entry_name,
                          const char *component,
                          size_t component_len) {
    size_t i = 0U;
    while (entry_name[i] != '\0' && i < component_len) {
        if (ascii_lower(entry_name[i]) != ascii_lower(component[i])) {
            return false;
        }
        i++;
    }
    return entry_name[i] == '\0' && i == component_len;
}

static bool valid_decoded_cp(uint32_t cp) {
    if (cp == 0U || cp < 0x20U || cp == 0x7FU) {
        return false;
    }
    if (cp == (uint32_t)'/' || cp == (uint32_t)'\\') {
        return false;
    }
    return cp <= 0x10FFFFU;
}

static bool utf16_to_utf8(const uint16_t *units,
                          size_t unit_count,
                          char *out,
                          size_t out_cap) {
    size_t o = 0U;
    size_t i = 0U;
    while (i < unit_count) {
        uint16_t u = units[i];
        uint32_t cp;
        if (u == 0U) {
            break;
        }
        if (u == 0xFFFFU) {
            return false;
        }
        if (u >= 0xD800U && u <= 0xDBFFU) {
            if (i + 1U >= unit_count) {
                return false;
            }
            uint16_t lo = units[i + 1U];
            if (lo < 0xDC00U || lo > 0xDFFFU) {
                return false;
            }
            cp = 0x10000U + (((uint32_t)u - 0xD800U) << 10) +
                 ((uint32_t)lo - 0xDC00U);
            i += 2U;
        } else if (u >= 0xDC00U && u <= 0xDFFFU) {
            return false;
        } else {
            cp = (uint32_t)u;
            i++;
        }
        if (!valid_decoded_cp(cp)) {
            return false;
        }
        uint8_t enc[4];
        size_t n;
        if (cp <= 0x7FU) {
            enc[0] = (uint8_t)cp;
            n = 1U;
        } else if (cp <= 0x7FFU) {
            enc[0] = (uint8_t)(0xC0U | (cp >> 6));
            enc[1] = (uint8_t)(0x80U | (cp & 0x3FU));
            n = 2U;
        } else if (cp <= 0xFFFFU) {
            enc[0] = (uint8_t)(0xE0U | (cp >> 12));
            enc[1] = (uint8_t)(0x80U | ((cp >> 6) & 0x3FU));
            enc[2] = (uint8_t)(0x80U | (cp & 0x3FU));
            n = 3U;
        } else {
            enc[0] = (uint8_t)(0xF0U | (cp >> 18));
            enc[1] = (uint8_t)(0x80U | ((cp >> 12) & 0x3FU));
            enc[2] = (uint8_t)(0x80U | ((cp >> 6) & 0x3FU));
            enc[3] = (uint8_t)(0x80U | (cp & 0x3FU));
            n = 4U;
        }
        if (o + n >= out_cap) {
            return false;
        }
        memcpy(out + o, enc, n);
        o += n;
    }
    if (o == 0U) {
        return false;
    }
    out[o] = '\0';
    if (strcmp(out, ".") == 0 || strcmp(out, "..") == 0) {
        return false;
    }
    return true;
}

static bool decode_lfn_name(const bh_fat32_dir_t *dir,
                            char *out,
                            size_t out_cap) {
    if (dir->lfn_total == 0U || dir->lfn_total > BH_FAT32_LFN_MAX_SEQ) {
        return false;
    }
    size_t units = (size_t)dir->lfn_total * 13U;
    if (units > BH_FAT32_MAX_LFN_UNITS) {
        return false;
    }
    return utf16_to_utf8(dir->lfn_buf, units, out, out_cap);
}

static bool build_short_name(const uint8_t *e, char *out, size_t out_cap) {
    uint8_t base[8];
    uint8_t ext[3];
    memcpy(base, e, 8U);
    memcpy(ext, e + 8U, 3U);
    if (base[0] == 0x05U) {
        base[0] = 0xE5U;
    }
    bool lower_base = (e[12] & 0x08U) != 0U;
    bool lower_ext = (e[12] & 0x10U) != 0U;

    int bl = 8;
    while (bl > 0 && base[bl - 1] == (uint8_t)' ') {
        bl--;
    }
    int el = 3;
    while (el > 0 && ext[el - 1] == (uint8_t)' ') {
        el--;
    }
    if (bl <= 0) {
        return false;
    }
    for (int i = 0; i < bl; i++) {
        uint8_t b = base[i];
        if (b < 0x20U || b == (uint8_t)'/' || b == (uint8_t)'\\' ||
            b == 0x7FU || b == (uint8_t)' ') {
            return false;
        }
    }
    for (int i = 0; i < el; i++) {
        uint8_t b = ext[i];
        if (b < 0x20U || b == (uint8_t)'/' || b == (uint8_t)'\\' ||
            b == 0x7FU || b == (uint8_t)' ') {
            return false;
        }
    }

    size_t o = 0U;
    for (int i = 0; i < bl; i++) {
        char c = (char)base[i];
        if (lower_base) {
            c = ascii_lower(c);
        }
        if (o + 1U >= out_cap) {
            return false;
        }
        out[o++] = c;
    }
    if (el > 0) {
        if (o + 1U >= out_cap) {
            return false;
        }
        out[o++] = '.';
        for (int i = 0; i < el; i++) {
            char c = (char)ext[i];
            if (lower_ext) {
                c = ascii_lower(c);
            }
            if (o + 1U >= out_cap) {
                return false;
            }
            out[o++] = c;
        }
    }
    out[o] = '\0';
    if (strcmp(out, ".") == 0 || strcmp(out, "..") == 0) {
        return false;
    }
    return true;
}

static uint8_t short_name_checksum(const uint8_t *name11) {
    uint8_t sum = 0U;
    for (int i = 0; i < 11; i++) {
        sum = (uint8_t)(((sum & 1U) != 0U) ? (0x80U + (sum >> 1)) : (sum >> 1));
        sum = (uint8_t)(sum + name11[i]);
    }
    return sum;
}

/* ---------------- directory iteration ---------------- */

static void lfn_reset(bh_fat32_dir_t *dir) {
    dir->lfn_state = 0U;
    dir->lfn_expected = 0U;
    dir->lfn_total = 0U;
    dir->lfn_checksum = 0U;
}

static bh_fat32_status_t dir_begin(bh_fat32_t *fs,
                                   bh_fat32_dir_t *dir,
                                   uint32_t first_cluster) {
    if (first_cluster < 2U || first_cluster > fs->cluster_count + 1U) {
        return BH_FAT32_ERR_BAD_CLUSTER;
    }
    memset(dir, 0, sizeof(*dir));
    dir->first_cluster = first_cluster;
    dir->started = false;
    dir->done = false;
    dir->cycle_tortoise = first_cluster;
    dir->cycle_power = 1ULL;
    dir->cycle_lambda = 0ULL;
    lfn_reset(dir);
    return BH_FAT32_OK;
}

static bh_fat32_status_t dir_advance(bh_fat32_t *fs, bh_fat32_dir_t *dir) {
    dir->entry_in_sector++;
    if (dir->entry_in_sector < fs->entries_per_sector) {
        return BH_FAT32_OK;
    }
    dir->entry_in_sector = 0U;
    dir->sector_in_cluster++;
    if (dir->sector_in_cluster < fs->sectors_per_cluster) {
        return BH_FAT32_OK;
    }
    dir->sector_in_cluster = 0U;

    uint32_t next = 0U;
    bool eoc = false;
    bh_fat32_status_t st = fat_next_cluster(fs, dir->cluster, &next, &eoc);
    if (st != BH_FAT32_OK) {
        return st;
    }
    if (eoc) {
        dir->done = true;
        return BH_FAT32_OK;
    }
    uint64_t next_index = dir->cluster_index + 1ULL;
    if (next_index >= (uint64_t)fs->chain_limit) {
        return BH_FAT32_ERR_CYCLE;
    }
    if (next == dir->cycle_tortoise) {
        return BH_FAT32_ERR_CYCLE;
    }
    dir->cycle_lambda++;
    if (dir->cycle_lambda == dir->cycle_power) {
        dir->cycle_tortoise = next;
        dir->cycle_power <<= 1;
        dir->cycle_lambda = 0ULL;
    }
    dir->cluster_index = next_index;
    dir->cluster = next;
    return BH_FAT32_OK;
}

static void lfn_accept_entry(bh_fat32_dir_t *dir, const uint8_t *e) {
    uint8_t seq_byte = e[0];
    bool is_last = (seq_byte & 0x40U) != 0U;
    uint8_t seq = (uint8_t)(seq_byte & 0x1FU);
    if (seq == 0U || seq > BH_FAT32_LFN_MAX_SEQ) {
        dir->lfn_state = 2U;
        return;
    }
    if (is_last) {
        dir->lfn_total = seq;
        dir->lfn_checksum = e[13];
        memset(dir->lfn_buf, 0, sizeof(dir->lfn_buf));
        dir->lfn_state = 1U;
        dir->lfn_expected = seq;
    }
    if (dir->lfn_state != 1U) {
        return;
    }
    if (seq != dir->lfn_expected || e[13] != dir->lfn_checksum) {
        dir->lfn_state = 2U;
        return;
    }
    if (seq > dir->lfn_total) {
        dir->lfn_state = 2U;
        return;
    }
    size_t base = (size_t)(seq - 1U) * 13U;
    if (base + 13U > BH_FAT32_MAX_LFN_UNITS) {
        dir->lfn_state = 2U;
        return;
    }
    static const uint8_t offsets[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 26, 28};
    for (size_t i = 0U; i < 13U; i++) {
        dir->lfn_buf[base + i] = rd16(e + offsets[i]);
    }
    dir->lfn_expected = (uint8_t)(seq - 1U);
}

static bh_fat32_status_t dir_next_entry(bh_fat32_t *fs,
                                        bh_fat32_dir_t *dir,
                                        bh_fat32_entry_t *out) {
    if (!dir->started) {
        if (dir->first_cluster < 2U ||
            dir->first_cluster > fs->cluster_count + 1U) {
            return BH_FAT32_ERR_BAD_CLUSTER;
        }
        dir->started = true;
        dir->cluster = dir->first_cluster;
        dir->cluster_index = 0ULL;
        dir->sector_in_cluster = 0U;
        dir->entry_in_sector = 0U;
    }

    while (!dir->done) {
        uint64_t base_lba = 0U;
        bh_fat32_status_t st = cluster_to_lba(fs, dir->cluster, &base_lba);
        if (st != BH_FAT32_OK) {
            return st;
        }
        if (dir->sector_in_cluster >= fs->sectors_per_cluster) {
            return BH_FAT32_ERR_CORRUPT;
        }
        const uint8_t *sec = NULL;
        st = read_sector_cached(fs, base_lba + dir->sector_in_cluster, &sec);
        if (st != BH_FAT32_OK) {
            return st;
        }
        if (dir->entry_in_sector >= fs->entries_per_sector) {
            return BH_FAT32_ERR_CORRUPT;
        }
        const uint8_t *e = sec + ((size_t)dir->entry_in_sector * 32U);

        dir->last_sector_in_cluster = dir->sector_in_cluster;
        dir->last_entry_in_sector = dir->entry_in_sector;
        dir->last_cluster = dir->cluster;

        if (e[0] == 0x00U) {
            dir->done = true;
            return BH_FAT32_END_OF_DIR;
        }
        if (e[0] == 0xE5U) {
            lfn_reset(dir);
            st = dir_advance(fs, dir);
            if (st != BH_FAT32_OK) {
                return st;
            }
            continue;
        }
        uint8_t attr = e[11];
        if ((attr & 0x3FU) == 0x0FU) {
            lfn_accept_entry(dir, e);
            st = dir_advance(fs, dir);
            if (st != BH_FAT32_OK) {
                return st;
            }
            continue;
        }
        if ((attr & 0x08U) != 0U || (attr & 0x40U) != 0U) {
            /* Volume label or reserved attribute: skip. */
            lfn_reset(dir);
            st = dir_advance(fs, dir);
            if (st != BH_FAT32_OK) {
                return st;
            }
            continue;
        }

        uint8_t lfn_state = dir->lfn_state;
        uint8_t lfn_expected = dir->lfn_expected;
        uint8_t lfn_checksum = dir->lfn_checksum;
        uint8_t checksum = short_name_checksum(e);
        bool use_lfn = (lfn_state == 1U && lfn_expected == 0U &&
                        lfn_checksum == checksum);

        memset(out, 0, sizeof(*out));
        bool name_ok = false;
        if (use_lfn) {
            name_ok = decode_lfn_name(dir, out->name, sizeof(out->name));
        }
        if (!name_ok) {
            name_ok = build_short_name(e, out->name, sizeof(out->name));
        }
        lfn_reset(dir);
        if (!name_ok) {
            st = dir_advance(fs, dir);
            if (st != BH_FAT32_OK) {
                return st;
            }
            continue;
        }

        uint32_t cluster = ((uint32_t)rd16(e + 20U) << 16) |
                           (uint32_t)rd16(e + 26U);
        uint32_t size = rd32(e + 28U);
        bool is_dir = (attr & 0x10U) != 0U;

        st = dir_advance(fs, dir);
        if (st != BH_FAT32_OK) {
            return st;
        }

        if (is_dir) {
            if (cluster < 2U || cluster > fs->cluster_count + 1U) {
                return BH_FAT32_ERR_CORRUPT;
            }
        } else {
            if (cluster == 0U) {
                if (size != 0U) {
                    return BH_FAT32_ERR_CORRUPT;
                }
            } else if (cluster < 2U || cluster > fs->cluster_count + 1U) {
                return BH_FAT32_ERR_CORRUPT;
            }
        }

        out->attributes = (uint8_t)(attr & 0x3FU);
        out->is_dir = is_dir;
        out->first_cluster = cluster;
        out->size = size;
        return BH_FAT32_OK;
    }
    return BH_FAT32_END_OF_DIR;
}

/* ---------------- path validation and lookup ---------------- */

static bh_fat32_status_t validate_path(const char *path,
                                       uint32_t *out_components) {
    if (!path || !out_components) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    size_t len = 0U;
    while (path[len] != '\0') {
        if (len >= (size_t)BH_FAT32_MAX_PATH_BYTES) {
            return BH_FAT32_ERR_LIMIT_EXCEEDED;
        }
        len++;
    }
    if (len == 0U) {
        return BH_FAT32_ERR_BAD_NAME;
    }
    size_t i = 0U;
    uint32_t count = 0U;
    if (path[0] == '/') {
        i = 1U;
        if (path[i] == '\0') {
            *out_components = 0U;
            return BH_FAT32_OK;
        }
    }
    while (i < len) {
        size_t start = i;
        while (i < len && path[i] != '/') {
            uint8_t c = (uint8_t)path[i];
            if (c < 0x20U || c == 0x7FU || path[i] == '\\') {
                return BH_FAT32_ERR_BAD_NAME;
            }
            i++;
        }
        size_t clen = i - start;
        if (clen == 0U) {
            return BH_FAT32_ERR_BAD_NAME;
        }
        if (clen > (size_t)BH_FAT32_MAX_NAME_BYTES - 1U) {
            return BH_FAT32_ERR_LIMIT_EXCEEDED;
        }
        if (clen == 1U && path[start] == '.') {
            return BH_FAT32_ERR_BAD_NAME;
        }
        if (clen == 2U && path[start] == '.' && path[start + 1U] == '.') {
            return BH_FAT32_ERR_BAD_NAME;
        }
        count++;
        if (count > BH_FAT32_MAX_PATH_DEPTH) {
            return BH_FAT32_ERR_LIMIT_EXCEEDED;
        }
        if (i < len) {
            i++;
            if (i == len) {
                return BH_FAT32_ERR_BAD_NAME;
            }
        }
    }
    *out_components = count;
    return BH_FAT32_OK;
}

static bh_fat32_status_t lookup_in_dir(bh_fat32_t *fs,
                                       uint32_t dir_cluster,
                                       const char *name,
                                       size_t name_len,
                                       bh_fat32_entry_t *out) {
    bh_fat32_status_t st = dir_begin(fs, &fs->scan_tmp, dir_cluster);
    if (st != BH_FAT32_OK) {
        return st;
    }
    for (;;) {
        bh_fat32_entry_t e;
        st = dir_next_entry(fs, &fs->scan_tmp, &e);
        if (st == BH_FAT32_END_OF_DIR) {
            return BH_FAT32_ERR_NOT_FOUND;
        }
        if (st != BH_FAT32_OK) {
            return st;
        }
        if (name_match_ci(e.name, name, name_len)) {
            *out = e;
            return BH_FAT32_OK;
        }
    }
}

static bh_fat32_status_t resolve_path(bh_fat32_t *fs,
                                      const char *path,
                                      bh_fat32_entry_t *out) {
    uint32_t components = 0U;
    bh_fat32_status_t st = validate_path(path, &components);
    if (st != BH_FAT32_OK) {
        return st;
    }
    memset(out, 0, sizeof(*out));
    if (components == 0U) {
        out->name[0] = '/';
        out->name[1] = '\0';
        out->attributes = 0x10U;
        out->is_dir = true;
        out->first_cluster = fs->root_cluster;
        out->size = 0U;
        return BH_FAT32_OK;
    }

    uint32_t dir_cluster = fs->root_cluster;
    size_t i = (path[0] == '/') ? 1U : 0U;
    uint32_t index = 0U;
    while (index < components) {
        size_t start = i;
        while (path[i] != '\0' && path[i] != '/') {
            i++;
        }
        size_t clen = i - start;
        bh_fat32_entry_t entry;
        st = lookup_in_dir(fs, dir_cluster, path + start, clen, &entry);
        if (st != BH_FAT32_OK) {
            return st;
        }
        bool last = (index + 1U == components);
        if (!last) {
            if (!entry.is_dir) {
                return BH_FAT32_ERR_NOT_DIR;
            }
            if (entry.first_cluster < 2U ||
                entry.first_cluster > fs->cluster_count + 1U) {
                return BH_FAT32_ERR_CORRUPT;
            }
            dir_cluster = entry.first_cluster;
        } else {
            *out = entry;
        }
        index++;
        if (i < (size_t)BH_FAT32_MAX_PATH_BYTES && path[i] == '/') {
            i++;
        }
    }
    return BH_FAT32_OK;
}

/* Simple version: find entry using existing lookup_in_dir, then scan again
   to find sector/offset by matching first_cluster. */
static bh_fat32_status_t lookup_in_dir_loc(bh_fat32_t *fs,
                                          uint32_t dir_cluster,
                                          const char *name,
                                          size_t name_len,
                                          bh_fat32_entry_t *out,
                                          uint32_t *out_sector,
                                          uint32_t *out_offset) {
    bh_fat32_dir_t scan;
    memset(&scan, 0, sizeof(scan));
    bh_fat32_status_t st = dir_begin(fs, &scan, dir_cluster);
    if (st != BH_FAT32_OK) {
        return st;
    }
    for (;;) {
        bh_fat32_entry_t e;
        st = dir_next_entry(fs, &scan, &e);
        if (st == BH_FAT32_END_OF_DIR) {
            return BH_FAT32_ERR_NOT_FOUND;
        }
        if (st != BH_FAT32_OK) {
            return st;
        }
        if (name_match_ci(e.name, name, name_len)) {
            *out = e;
            if (out_sector) {
                uint64_t base_lba = 0ULL;
                st = cluster_to_lba(fs, scan.last_cluster, &base_lba);
                if (st != BH_FAT32_OK) {
                    return st;
                }
                *out_sector = (uint32_t)base_lba + scan.last_sector_in_cluster;
            }
            if (out_offset) {
                *out_offset = scan.last_entry_in_sector * 32U;
            }
            return BH_FAT32_OK;
        }
    }
}

static bh_fat32_status_t resolve_path_loc(bh_fat32_t *fs,
                                          const char *path,
                                          bh_fat32_entry_t *out,
                                          uint32_t *out_dir_cluster,
                                          uint32_t *out_sector,
                                          uint32_t *out_offset) {
    uint32_t components = 0U;
    bh_fat32_status_t st = validate_path(path, &components);
    if (st != BH_FAT32_OK) {
        return st;
    }
    memset(out, 0, sizeof(*out));
    if (components == 0U) {
        out->name[0] = '/';
        out->name[1] = '\0';
        out->attributes = 0x10U;
        out->is_dir = true;
        out->first_cluster = fs->root_cluster;
        out->size = 0U;
        if (out_dir_cluster) *out_dir_cluster = fs->root_cluster;
        if (out_sector) *out_sector = 0U;
        if (out_offset) *out_offset = 0U;
        return BH_FAT32_OK;
    }

    uint32_t dir_cluster = fs->root_cluster;
    size_t i = (path[0] == '/') ? 1U : 0U;
    uint32_t index = 0U;
    while (index < components) {
        size_t start = i;
        while (path[i] != '\0' && path[i] != '/') {
            i++;
        }
        size_t clen = i - start;
        bh_fat32_entry_t entry;
        uint32_t sector = 0U;
        uint32_t offset = 0U;
        st = lookup_in_dir_loc(fs, dir_cluster, path + start, clen, &entry, &sector, &offset);
        if (st != BH_FAT32_OK) {
            return st;
        }
        bool last = (index + 1U == components);
        if (!last) {
            if (!entry.is_dir) {
                return BH_FAT32_ERR_NOT_DIR;
            }
            if (entry.first_cluster < 2U ||
                entry.first_cluster > fs->cluster_count + 1U) {
                return BH_FAT32_ERR_CORRUPT;
            }
            dir_cluster = entry.first_cluster;
        } else {
            *out = entry;
            if (out_dir_cluster) *out_dir_cluster = dir_cluster;
            if (out_sector) *out_sector = sector;
            if (out_offset) *out_offset = offset;
        }
        index++;
        if (i < (size_t)BH_FAT32_MAX_PATH_BYTES && path[i] == '/') {
            i++;
        }
    }
    return BH_FAT32_OK;
}

/* ---------------- handle registration ---------------- */

static bh_fat32_file_t *find_registered_file(const bh_fat32_t *fs,
                                             const bh_fat32_file_t *file) {
    if (!fs || !file) {
        return NULL;
    }
    for (uint32_t i = 0U; i < BH_FAT32_MAX_OPEN_FILES; i++) {
        if (&fs->files[i] == file && fs->files[i].in_use) {
            return (bh_fat32_file_t *)&fs->files[i];
        }
    }
    return NULL;
}

static bh_fat32_dir_t *find_registered_dir(const bh_fat32_t *fs,
                                           const bh_fat32_dir_t *dir) {
    if (!fs || !dir) {
        return NULL;
    }
    for (uint32_t i = 0U; i < BH_FAT32_MAX_OPEN_DIRS; i++) {
        if (&fs->dirs[i] == dir && fs->dirs[i].in_use) {
            return (bh_fat32_dir_t *)&fs->dirs[i];
        }
    }
    return NULL;
}

/* ---------------- read path ---------------- */

static bh_fat32_status_t file_cluster_at(bh_fat32_t *fs,
                                         const bh_fat32_file_t *file,
                                         uint64_t target_index,
                                         uint32_t *out_cluster) {
    if (target_index >= (uint64_t)fs->chain_limit) {
        return BH_FAT32_ERR_BAD_CHAIN;
    }
    uint32_t cluster;
    uint64_t index;
    if (file->cached_valid && file->cached_cluster_index <= target_index) {
        cluster = file->cached_cluster;
        index = file->cached_cluster_index;
    } else {
        cluster = file->first_cluster;
        index = 0ULL;
    }
    if (cluster < 2U || cluster > fs->cluster_count + 1U) {
        return BH_FAT32_ERR_BAD_CLUSTER;
    }
    bh_cycle_t cd;
    cycle_init(&cd, cluster);
    while (index < target_index) {
        uint32_t next = 0U;
        bool eoc = false;
        bh_fat32_status_t st = fat_next_cluster(fs, cluster, &next, &eoc);
        if (st != BH_FAT32_OK) {
            return st;
        }
        if (eoc) {
            return BH_FAT32_ERR_BAD_CHAIN;
        }
        index++;
        if (index >= (uint64_t)fs->chain_limit) {
            return BH_FAT32_ERR_CYCLE;
        }
        if (cycle_advance(&cd, next)) {
            return BH_FAT32_ERR_CYCLE;
        }
        cluster = next;
    }
    *out_cluster = cluster;
    return BH_FAT32_OK;
}

/* Validate a file's cluster chain at open time. This rejects truncated,
 * overlong and cyclic chains before any data read. */
static bh_fat32_status_t validate_file_chain(bh_fat32_t *fs,
                                             uint32_t first_cluster,
                                             uint32_t size) {
    if (size == 0U) {
        return BH_FAT32_OK;
    }
    if (first_cluster < 2U || first_cluster > fs->cluster_count + 1U) {
        return BH_FAT32_ERR_BAD_CLUSTER;
    }
    uint64_t expected = ((uint64_t)size + (uint64_t)fs->cluster_bytes - 1ULL) /
                        (uint64_t)fs->cluster_bytes;
    if (expected == 0ULL || expected >= (uint64_t)fs->chain_limit) {
        return BH_FAT32_ERR_BAD_CHAIN;
    }
    uint32_t cluster = first_cluster;
    uint64_t count = 1ULL;
    bh_cycle_t cd;
    cycle_init(&cd, cluster);
    while (count < expected) {
        uint32_t next = 0U;
        bool eoc = false;
        bh_fat32_status_t st = fat_next_cluster(fs, cluster, &next, &eoc);
        if (st != BH_FAT32_OK) {
            return st;
        }
        if (eoc) {
            return BH_FAT32_ERR_BAD_CHAIN;
        }
        if (next == first_cluster) {
            return BH_FAT32_ERR_CYCLE;
        }
        if (cycle_advance(&cd, next)) {
            return BH_FAT32_ERR_CYCLE;
        }
        cluster = next;
        count++;
    }
    uint32_t tail = 0U;
    bool tail_eoc = false;
    bh_fat32_status_t st = fat_next_cluster(fs, cluster, &tail, &tail_eoc);
    if (st != BH_FAT32_OK) {
        return st;
    }
    if (!tail_eoc) {
        /* The chain is longer than the file needs (or loops). */
        return (tail == first_cluster) ? BH_FAT32_ERR_CYCLE : BH_FAT32_ERR_BAD_CHAIN;
    }
    return BH_FAT32_OK;
}

static bh_fat32_status_t file_read_core(bh_fat32_t *fs,
                                        bh_fat32_file_t *file,
                                        uint64_t offset,
                                        void *buf,
                                        size_t len,
                                        size_t *out_read) {
    *out_read = 0U;
    if (!fs || !fs->initialized || !file || !out_read) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    if (!find_registered_file(fs, file)) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    bh_fat32_status_t st = fs_check(fs);
    if (st != BH_FAT32_OK) {
        return st;
    }
    if (len > 0U && !buf) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    if (offset >= (uint64_t)file->size) {
        return BH_FAT32_OK;
    }
    uint64_t avail = (uint64_t)file->size - offset;
    uint64_t to_read = ((uint64_t)len > avail) ? avail : (uint64_t)len;
    if (to_read == 0ULL) {
        return BH_FAT32_OK;
    }
    if (file->first_cluster < 2U ||
        file->first_cluster > fs->cluster_count + 1U) {
        return BH_FAT32_ERR_BAD_CLUSTER;
    }

    uint64_t cluster_index = offset / (uint64_t)fs->cluster_bytes;
    uint64_t off_in_cluster = offset % (uint64_t)fs->cluster_bytes;
    if (cluster_index >= (uint64_t)fs->chain_limit) {
        return BH_FAT32_ERR_BAD_CHAIN;
    }
    uint32_t cluster = 0U;
    st = file_cluster_at(fs, file, cluster_index, &cluster);
    if (st != BH_FAT32_OK) {
        return st;
    }

    bh_cycle_t cd;
    cycle_init(&cd, cluster);
    uint64_t done = 0ULL;
    uint64_t cur_index = cluster_index;
    uint8_t *dst = (uint8_t *)buf;

    while (done < to_read) {
        uint64_t base_lba = 0U;
        st = cluster_to_lba(fs, cluster, &base_lba);
        if (st != BH_FAT32_OK) {
            return st;
        }
        uint32_t sector_in = (uint32_t)(off_in_cluster /
                                        (uint64_t)fs->bytes_per_sector);
        uint32_t sector_off = (uint32_t)(off_in_cluster %
                                         (uint64_t)fs->bytes_per_sector);
        if (sector_in >= fs->sectors_per_cluster) {
            return BH_FAT32_ERR_CORRUPT;
        }
        const uint8_t *sec = NULL;
        st = read_sector_cached(fs, base_lba + (uint64_t)sector_in, &sec);
        if (st != BH_FAT32_OK) {
            return st;
        }
        uint64_t chunk = (uint64_t)fs->bytes_per_sector - (uint64_t)sector_off;
        if (chunk > to_read - done) {
            chunk = to_read - done;
        }
        memcpy(dst + done, sec + sector_off, (size_t)chunk);
        done += chunk;
        off_in_cluster += chunk;

        file->cached_valid = true;
        file->cached_cluster = cluster;
        file->cached_cluster_index = cur_index;

        if (done < to_read) {
            if (off_in_cluster >= (uint64_t)fs->cluster_bytes) {
                off_in_cluster = 0ULL;
                uint32_t next = 0U;
                bool eoc = false;
                st = fat_next_cluster(fs, cluster, &next, &eoc);
                if (st != BH_FAT32_OK) {
                    return st;
                }
                if (eoc) {
                    return BH_FAT32_ERR_BAD_CHAIN;
                }
                if (cur_index + 1ULL >= (uint64_t)fs->chain_limit) {
                    return BH_FAT32_ERR_CYCLE;
                }
                if (cycle_advance(&cd, next)) {
                    return BH_FAT32_ERR_CYCLE;
                }
                cur_index++;
                cluster = next;
            }
        }
    }
    *out_read = (size_t)done;
    return BH_FAT32_OK;
}

/* ---------------- public API ---------------- */

bh_fat32_status_t bh_fat32_mount(bh_fat32_t *fs,
                                 bh_volume_t *volume,
                                 void *sector_buf,
                                 size_t sector_buf_size) {
    if (!fs || !volume || !sector_buf) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    if (!bh_volume_is_valid(volume)) {
        return BH_FAT32_ERR_DEVICE_REMOVED;
    }
    uint32_t vol_block_size = bh_volume_block_size(volume);
    if (vol_block_size != 512U && vol_block_size != 4096U) {
        return BH_FAT32_ERR_UNSUPPORTED;
    }
    if (sector_buf_size < (size_t)vol_block_size) {
        return BH_FAT32_ERR_LIMIT_EXCEEDED;
    }

    memset(fs, 0, sizeof(*fs));
    uint8_t *buf = (uint8_t *)sector_buf;
    bh_partition_status_t pst = bh_volume_read(volume, 0ULL, 1U, buf);
    if (pst != BH_PARTITION_OK) {
        return map_partition_status(pst);
    }
    if (buf[510] != 0x55U || buf[511] != 0xAAU) {
        return BH_FAT32_ERR_BAD_BPB;
    }

    /* Capture the boot-sector label before other sector reads reuse the buffer. */
    char boot_label[12];
    {
        int n = 11;
        while (n > 0 && (buf[71 + n - 1] == ' ' || buf[71 + n - 1] == 0)) {
            n--;
        }
        bool printable = true;
        for (int i = 0; i < n; i++) {
            if (buf[71 + i] < 0x20U || buf[71 + i] > 0x7EU) {
                printable = false;
                break;
            }
        }
        memset(boot_label, 0, sizeof(boot_label));
        if (printable && n > 0) {
            memcpy(boot_label, buf + 71U, (size_t)n);
        }
    }

    uint32_t bpb_bps = rd16(buf + 11U);
    if (bpb_bps != 512U && bpb_bps != 4096U) {
        return BH_FAT32_ERR_UNSUPPORTED;
    }
    if (bpb_bps != vol_block_size) {
        return BH_FAT32_ERR_BAD_BPB;
    }
    uint32_t spc = buf[13];
    if (spc == 0U || spc > 128U || (spc & (spc - 1U)) != 0U) {
        return BH_FAT32_ERR_BAD_BPB;
    }
    uint32_t reserved = rd16(buf + 14U);
    if (reserved == 0U) {
        return BH_FAT32_ERR_BAD_BPB;
    }
    uint32_t num_fats = buf[16];
    if (num_fats == 0U || num_fats > 2U) {
        return BH_FAT32_ERR_BAD_BPB;
    }
    uint16_t root_entries = rd16(buf + 17U);
    if (root_entries != 0U) {
        return BH_FAT32_ERR_UNSUPPORTED;
    }
    uint16_t total16 = rd16(buf + 19U);
    uint8_t media = buf[21];
    uint16_t fat16 = rd16(buf + 22U);
    if (fat16 != 0U) {
        return BH_FAT32_ERR_UNSUPPORTED;
    }
    uint32_t total32 = rd32(buf + 32U);
    uint32_t fat32 = rd32(buf + 36U);
    if (total16 != 0U) {
        return BH_FAT32_ERR_BAD_BPB;
    }
    if (total32 == 0U || fat32 == 0U) {
        return BH_FAT32_ERR_BAD_BPB;
    }
    uint16_t ext_flags = rd16(buf + 40U);
    uint16_t fs_version = rd16(buf + 42U);
    if (fs_version != 0U) {
        return BH_FAT32_ERR_UNSUPPORTED;
    }
    uint32_t root_cluster = rd32(buf + 44U);
    uint16_t fsinfo = rd16(buf + 48U);

    uint32_t active_fat = 0U;
    if ((ext_flags & 0x0080U) != 0U) {
        active_fat = (uint32_t)(ext_flags & 0x000FU);
        if (active_fat >= num_fats) {
            return BH_FAT32_ERR_BAD_BPB;
        }
    }

    uint64_t fats_total = (uint64_t)num_fats * (uint64_t)fat32;
    uint64_t data_start = (uint64_t)reserved + fats_total;
    if (data_start > (uint64_t)total32 || data_start == (uint64_t)total32) {
        return BH_FAT32_ERR_BAD_BPB;
    }
    uint64_t data_sectors = (uint64_t)total32 - data_start;
    uint64_t cluster_count64 = data_sectors / (uint64_t)spc;
    if (cluster_count64 < (uint64_t)BH_FAT32_MIN_CLUSTERS) {
        return BH_FAT32_ERR_UNSUPPORTED;
    }
    if (cluster_count64 > (uint64_t)BH_FAT32_MAX_CLUSTERS) {
        return BH_FAT32_ERR_BAD_BPB;
    }
    if (root_cluster < 2U ||
        (uint64_t)root_cluster > cluster_count64 + 1ULL) {
        return BH_FAT32_ERR_BAD_BPB;
    }
    if (fsinfo != 0U && (uint32_t)fsinfo >= reserved) {
        return BH_FAT32_ERR_BAD_BPB;
    }
    uint64_t vol_blocks = bh_volume_capacity_blocks(volume);
    if ((uint64_t)total32 > vol_blocks) {
        return BH_FAT32_ERR_OUT_OF_RANGE;
    }

    uint64_t fat_bytes = (uint64_t)fat32 * (uint64_t)bpb_bps;
    uint64_t fat_entries = fat_bytes / 4ULL;
    if (fat_entries < cluster_count64 + 2ULL) {
        return BH_FAT32_ERR_BAD_BPB;
    }
    uint64_t fat_start = (uint64_t)reserved +
                         (uint64_t)active_fat * (uint64_t)fat32;
    if (fat_start > data_start ||
        (uint64_t)fat32 > data_start - fat_start) {
        return BH_FAT32_ERR_BAD_BPB;
    }

    fs->volume = volume;
    fs->sector_buf = buf;
    fs->sector_buf_size = (uint32_t)sector_buf_size;
    fs->buf_valid = false;
    fs->buf_lba = 0ULL;
    fs->bytes_per_sector = bpb_bps;
    fs->entries_per_sector = bpb_bps / 32U;
    fs->sectors_per_cluster = spc;
    fs->cluster_bytes = bpb_bps * spc;
    fs->reserved_sectors = reserved;
    fs->fat_count = num_fats;
    fs->fat_size_sectors = fat32;
    fs->active_fat = active_fat;
    fs->cluster_count = (uint32_t)cluster_count64;
    fs->root_cluster = root_cluster;
    fs->total_sectors = (uint64_t)total32;
    fs->fat_start_sector = fat_start;
    fs->data_start_sector = data_start;
    fs->fsinfo_sector = fsinfo;
    fs->fsinfo_present = false;
    fs->fsinfo_free_clusters = 0U;
    fs->fsinfo_next_free = 0U;
    fs->sectors_read = 0ULL;
    fs->chain_limit = (uint32_t)cluster_count64;
#if BH_FAT32_MAX_CHAIN_STEPS > 0U
    if (fs->chain_limit > (uint32_t)BH_FAT32_MAX_CHAIN_STEPS) {
        fs->chain_limit = (uint32_t)BH_FAT32_MAX_CHAIN_STEPS;
    }
#endif
    fs->initialized = true;

    /* Validate the first FAT entry (media descriptor). */
    const uint8_t *fat_sec = NULL;
    bh_fat32_status_t st = read_sector_cached(fs, fat_start, &fat_sec);
    if (st != BH_FAT32_OK) {
        fs->initialized = false;
        return st;
    }
    uint32_t fat0 = rd32(fat_sec) & 0x0FFFFFFFU;
    if ((fat0 & 0x0FFFFF00U) != 0x0FFFFF00U ||
        (fat0 & 0x000000FFU) != (uint32_t)media) {
        fs->initialized = false;
        return BH_FAT32_ERR_BAD_BPB;
    }

    /* Optional FSInfo metadata. Invalid signatures are treated as absent. */
    if (fsinfo != 0U) {
        const uint8_t *info = NULL;
        st = read_sector_cached(fs, (uint64_t)fsinfo, &info);
        if (st != BH_FAT32_OK) {
            fs->initialized = false;
            return st;
        }
        if (rd32(info) == 0x41615252U &&
            rd32(info + 484U) == 0x61417272U &&
            rd32(info + 508U) == 0xAA550000U) {
            fs->fsinfo_present = true;
            fs->fsinfo_free_clusters = rd32(info + 488U);
            fs->fsinfo_next_free = rd32(info + 492U);
        }
    }

    memcpy(fs->volume_label, boot_label, sizeof(fs->volume_label));
    return BH_FAT32_OK;
}

void bh_fat32_unmount(bh_fat32_t *fs) {
    if (fs) {
        memset(fs, 0, sizeof(*fs));
    }
}

bh_fat32_status_t bh_fat32_get_volume_info(const bh_fat32_t *fs,
                                           bh_fat32_volume_info_t *out) {
    if (!fs || !out) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    if (!fs->initialized || !fs->volume) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    if (!bh_volume_is_valid(fs->volume)) {
        return BH_FAT32_ERR_DEVICE_REMOVED;
    }
    memset(out, 0, sizeof(*out));
    out->bytes_per_sector = fs->bytes_per_sector;
    out->sectors_per_cluster = fs->sectors_per_cluster;
    out->cluster_bytes = fs->cluster_bytes;
    out->reserved_sectors = fs->reserved_sectors;
    out->fat_count = fs->fat_count;
    out->fat_size_sectors = fs->fat_size_sectors;
    out->active_fat = fs->active_fat;
    out->cluster_count = fs->cluster_count;
    out->root_cluster = fs->root_cluster;
    out->fsinfo_sector = fs->fsinfo_sector;
    out->total_sectors = fs->total_sectors;
    out->fat_start_sector = fs->fat_start_sector;
    out->data_start_sector = fs->data_start_sector;
    out->fsinfo_present = fs->fsinfo_present;
    out->fsinfo_free_clusters = fs->fsinfo_free_clusters;
    out->fsinfo_next_free = fs->fsinfo_next_free;
    memcpy(out->volume_label, fs->volume_label, sizeof(out->volume_label));
    return BH_FAT32_OK;
}

bh_fat32_status_t bh_fat32_stat(bh_fat32_t *fs,
                                const char *path,
                                bh_fat32_entry_t *out) {
    if (!fs || !path || !out) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    bh_fat32_status_t st = fs_check(fs);
    if (st != BH_FAT32_OK) {
        return st;
    }
    return resolve_path(fs, path, out);
}

bh_fat32_status_t bh_fat32_open(bh_fat32_t *fs,
                                const char *path,
                                bh_fat32_file_t **out_file) {
    if (!fs || !path || !out_file) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    *out_file = NULL;
    bh_fat32_status_t st = fs_check(fs);
    if (st != BH_FAT32_OK) {
        return st;
    }
    bh_fat32_entry_t entry;
    uint32_t ec = 0U, es = 0U, eo = 0U;
    st = resolve_path_loc(fs, path, &entry, &ec, &es, &eo);
    if (st != BH_FAT32_OK) {
        return st;
    }
    if (entry.is_dir) {
        return BH_FAT32_ERR_IS_DIR;
    }
    st = validate_file_chain(fs, entry.first_cluster, entry.size);
    if (st != BH_FAT32_OK) {
        return st;
    }
    bh_fat32_file_t *slot = NULL;
    for (uint32_t i = 0U; i < BH_FAT32_MAX_OPEN_FILES; i++) {
        if (!fs->files[i].in_use) {
            slot = &fs->files[i];
            break;
        }
    }
    if (!slot) {
        return BH_FAT32_ERR_LIMIT_EXCEEDED;
    }
    memset(slot, 0, sizeof(*slot));
    slot->in_use = true;
    slot->attributes = entry.attributes;
    slot->first_cluster = entry.first_cluster;
    slot->size = entry.size;
    slot->position = 0ULL;
    slot->has_entry_loc = true;
    slot->entry_cluster = ec;
    slot->entry_sector = es;
    slot->entry_offset = eo;
    *out_file = slot;
    return BH_FAT32_OK;
}

bh_fat32_status_t bh_fat32_file_query(const bh_fat32_t *fs,
                                      const bh_fat32_file_t *file,
                                      bh_fat32_file_info_t *out) {
    if (!fs || !file || !out) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    const bh_fat32_file_t *slot = find_registered_file(fs, file);
    if (!slot) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    out->size = (uint64_t)slot->size;
    out->first_cluster = slot->first_cluster;
    out->attributes = slot->attributes;
    out->is_dir = false;
    return BH_FAT32_OK;
}

bh_fat32_status_t bh_fat32_seek(bh_fat32_t *fs,
                                bh_fat32_file_t *file,
                                uint64_t offset) {
    if (!fs || !file) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    bh_fat32_file_t *slot = find_registered_file(fs, file);
    if (!slot) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    bh_fat32_status_t st = fs_check(fs);
    if (st != BH_FAT32_OK) {
        return st;
    }
    if (offset > (uint64_t)slot->size) {
        return BH_FAT32_ERR_OUT_OF_RANGE;
    }
    slot->position = offset;
    return BH_FAT32_OK;
}

bh_fat32_status_t bh_fat32_tell(const bh_fat32_t *fs,
                                const bh_fat32_file_t *file,
                                uint64_t *out_offset) {
    if (!fs || !file || !out_offset) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    const bh_fat32_file_t *slot = find_registered_file(fs, file);
    if (!slot) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    *out_offset = slot->position;
    return BH_FAT32_OK;
}

bh_fat32_status_t bh_fat32_read(bh_fat32_t *fs,
                                bh_fat32_file_t *file,
                                void *buf,
                                size_t len,
                                size_t *out_read) {
    if (!fs || !file) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    bh_fat32_file_t *slot = find_registered_file(fs, file);
    if (!slot) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    size_t got = 0U;
    bh_fat32_status_t st = file_read_core(fs, slot, slot->position, buf, len, &got);
    if (st != BH_FAT32_OK) {
        return st;
    }
    slot->position += (uint64_t)got;
    if (out_read) {
        *out_read = got;
    }
    return BH_FAT32_OK;
}

bh_fat32_status_t bh_fat32_read_at(bh_fat32_t *fs,
                                   bh_fat32_file_t *file,
                                   uint64_t offset,
                                   void *buf,
                                   size_t len,
                                   size_t *out_read) {
    if (!fs || !file || !out_read) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    bh_fat32_file_t *slot = find_registered_file(fs, file);
    if (!slot) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    return file_read_core(fs, slot, offset, buf, len, out_read);
}

bh_fat32_status_t bh_fat32_close(bh_fat32_t *fs, bh_fat32_file_t *file) {
    if (!fs || !file) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    bh_fat32_file_t *slot = find_registered_file(fs, file);
    if (!slot) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    if (slot->dirty) {
        bh_fat32_status_t st = bh_fat32_sync(fs, file);
        if (st != BH_FAT32_OK) {
            return st;
        }
    }
    memset(slot, 0, sizeof(*slot));
    return BH_FAT32_OK;
}

bh_fat32_status_t bh_fat32_opendir(bh_fat32_t *fs,
                                   const char *path,
                                   bh_fat32_dir_t **out_dir) {
    if (!fs || !path || !out_dir) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    *out_dir = NULL;
    bh_fat32_status_t st = fs_check(fs);
    if (st != BH_FAT32_OK) {
        return st;
    }
    bh_fat32_entry_t entry;
    st = resolve_path(fs, path, &entry);
    if (st != BH_FAT32_OK) {
        return st;
    }
    if (!entry.is_dir) {
        return BH_FAT32_ERR_NOT_DIR;
    }
    bh_fat32_dir_t *slot = NULL;
    for (uint32_t i = 0U; i < BH_FAT32_MAX_OPEN_DIRS; i++) {
        if (!fs->dirs[i].in_use) {
            slot = &fs->dirs[i];
            break;
        }
    }
    if (!slot) {
        return BH_FAT32_ERR_LIMIT_EXCEEDED;
    }
    memset(slot, 0, sizeof(*slot));
    st = dir_begin(fs, slot, entry.first_cluster);
    if (st != BH_FAT32_OK) {
        memset(slot, 0, sizeof(*slot));
        return st;
    }
    slot->in_use = true;
    *out_dir = slot;
    return BH_FAT32_OK;
}

bh_fat32_status_t bh_fat32_readdir(bh_fat32_t *fs,
                                   bh_fat32_dir_t *dir,
                                   bh_fat32_entry_t *out_entry) {
    if (!fs || !dir || !out_entry) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    bh_fat32_dir_t *slot = find_registered_dir(fs, dir);
    if (!slot) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    bh_fat32_status_t st = fs_check(fs);
    if (st != BH_FAT32_OK) {
        return st;
    }
    return dir_next_entry(fs, slot, out_entry);
}

bh_fat32_status_t bh_fat32_closedir(bh_fat32_t *fs, bh_fat32_dir_t *dir) {
    if (!fs || !dir) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    bh_fat32_dir_t *slot = find_registered_dir(fs, dir);
    if (!slot) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    memset(slot, 0, sizeof(*slot));
    return BH_FAT32_OK;
}

#if BH_FAT32_WRITE_ENABLED

/* ---------------- write helpers ---------------- */

static bh_fat32_status_t write_sector_buf(bh_fat32_t *fs, uint64_t lba, const void *data) {
    if (!fs || !fs->volume || !fs->sector_buf) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    if (!bh_volume_is_valid(fs->volume)) {
        return BH_FAT32_ERR_DEVICE_REMOVED;
    }
    bh_partition_status_t pst = bh_volume_write(fs->volume, lba, 1U, data);
    if (pst != BH_PARTITION_OK) {
        return map_partition_status(pst);
    }
    if (fs->buf_valid && fs->buf_lba == lba) {
        fs->buf_valid = false;
    }
    return BH_FAT32_OK;
}

static bh_fat32_status_t zero_cluster(bh_fat32_t *fs, uint32_t cluster) {
    uint64_t base = 0ULL;
    bh_fat32_status_t st = cluster_to_lba(fs, cluster, &base);
    if (st != BH_FAT32_OK) {
        return st;
    }
    memset(fs->sector_buf, 0, fs->bytes_per_sector);
    for (uint32_t s = 0U; s < fs->sectors_per_cluster; s++) {
        st = write_sector_buf(fs, base + (uint64_t)s, fs->sector_buf);
        if (st != BH_FAT32_OK) {
            return st;
        }
    }
    return BH_FAT32_OK;
}

static bh_fat32_status_t fat_set_entry(bh_fat32_t *fs,
                                       uint32_t cluster,
                                       uint32_t value) {
    if (cluster < 2U || cluster > fs->cluster_count + 1U) {
        return BH_FAT32_ERR_BAD_CLUSTER;
    }
    uint64_t byte_off = (uint64_t)cluster * 4ULL;
    uint64_t sector_index = byte_off / (uint64_t)fs->bytes_per_sector;
    uint32_t in_sector = (uint32_t)(byte_off % (uint64_t)fs->bytes_per_sector);
    if (sector_index >= (uint64_t)fs->fat_size_sectors) {
        return BH_FAT32_ERR_CORRUPT;
    }
    value &= 0x0FFFFFFFU;
    /* Write mirror copies first and the active FAT last. If power is lost
     * between copies the active view still holds the previous value, and the
     * integrity checker reports the mirror disagreement for manual repair. */
    for (uint32_t pass = 0U; pass < 2U; pass++) {
        for (uint32_t copy = 0U; copy < fs->fat_count; copy++) {
            bool is_active = (copy == fs->active_fat);
            if ((pass == 0U && is_active) || (pass == 1U && !is_active)) {
                continue;
            }
            uint64_t fat_start = fs->fat_start_sector +
                                (uint64_t)copy * (uint64_t)fs->fat_size_sectors;
            uint64_t rel_lba = fat_start + sector_index;
            const uint8_t *buf = NULL;
            bh_fat32_status_t st = read_sector_cached(fs, rel_lba, &buf);
            if (st != BH_FAT32_OK) {
                fs->degraded = true;
                return st;
            }
            uint32_t old = rd32(fs->sector_buf + in_sector);
            uint32_t nv = (old & 0xF0000000U) | value;
            fs->sector_buf[in_sector] = (uint8_t)(nv & 0xFFU);
            fs->sector_buf[in_sector + 1U] = (uint8_t)((nv >> 8) & 0xFFU);
            fs->sector_buf[in_sector + 2U] = (uint8_t)((nv >> 16) & 0xFFU);
            fs->sector_buf[in_sector + 3U] = (uint8_t)((nv >> 24) & 0xFFU);
            st = write_sector_buf(fs, rel_lba, fs->sector_buf);
            if (st != BH_FAT32_OK) {
                fs->degraded = true;
                return st;
            }
        }
    }
    return BH_FAT32_OK;
}

static bh_fat32_status_t write_fsinfo(bh_fat32_t *fs);

static bh_fat32_status_t find_free_cluster(bh_fat32_t *fs, uint32_t *out_cluster) {
    if (!fs || !out_cluster) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    if (fs->degraded) {
        return BH_FAT32_ERR_DEGRADED;
    }
    if (fs->volume && fs->volume->read_only) {
        return BH_FAT32_ERR_READ_ONLY;
    }
    bh_fat32_status_t st = fs_check(fs);
    if (st != BH_FAT32_OK) {
        return st;
    }
    uint32_t start = fs->fsinfo_next_free;
    if (start < 2U || start > fs->cluster_count + 1U) {
        start = 2U;
    }
    uint32_t found = 0U;
    /* Two passes to wrap around. */
    for (uint32_t pass = 0U; pass < 2U && found == 0U; pass++) {
        uint32_t begin = (pass == 0U) ? start : 2U;
        uint32_t end = (pass == 0U) ? (fs->cluster_count + 2U) : start;
        for (uint32_t c = begin; c < end && c <= fs->cluster_count + 1U; c++) {
            uint32_t val = 0U;
            st = fat_get_entry(fs, c, &val);
            if (st != BH_FAT32_OK) {
                return st;
            }
            if (val == 0U) {
                found = c;
                break;
            }
        }
    }
    if (found == 0U) {
        return BH_FAT32_ERR_NO_SPACE;
    }
    *out_cluster = found;
    return BH_FAT32_OK;
}

/* Publish an already zeroed cluster as end-of-chain and update FSInfo. */
static bh_fat32_status_t publish_allocated_cluster(bh_fat32_t *fs,
                                                  uint32_t cluster) {
    bh_fat32_status_t st = fat_set_entry(fs, cluster, 0x0FFFFFFFU);
    if (st != BH_FAT32_OK) {
        return st;
    }
    if (fs->fsinfo_free_clusters != 0xFFFFFFFFU &&
        fs->fsinfo_free_clusters > 0U) {
        fs->fsinfo_free_clusters--;
    }
    fs->fsinfo_next_free = cluster + 1U;
    if (fs->fsinfo_next_free < 2U ||
        fs->fsinfo_next_free > fs->cluster_count + 1U) {
        fs->fsinfo_next_free = 2U;
    }
    if (fs->fsinfo_present) {
        st = write_fsinfo(fs);
        if (st != BH_FAT32_OK) {
            fs->degraded = true;
            return st;
        }
    }
    return BH_FAT32_OK;
}

static bh_fat32_status_t write_fsinfo(bh_fat32_t *fs) {
    if (!fs || !fs->fsinfo_present) {
        return BH_FAT32_OK;
    }
    uint64_t lba = fs->fsinfo_sector;
    const uint8_t *buf = NULL;
    bh_fat32_status_t st = read_sector_cached(fs, lba, &buf);
    if (st != BH_FAT32_OK) {
        fs->degraded = true;
        return st;
    }
    uint8_t *p = fs->sector_buf;
    p[0] = 0x52U; p[1] = 0x52U; p[2] = 0x61U; p[3] = 0x41U;
    uint32_t off = 484U;
    if (off + 4U <= fs->bytes_per_sector) {
        p[off] = 0x72U; p[off + 1U] = 0x72U; p[off + 2U] = 0x41U; p[off + 3U] = 0x61U;
    }
    uint32_t fc = fs->fsinfo_free_clusters;
    if (488U + 4U <= fs->bytes_per_sector) {
        p[488] = (uint8_t)(fc & 0xFFU);
        p[489] = (uint8_t)((fc >> 8) & 0xFFU);
        p[490] = (uint8_t)((fc >> 16) & 0xFFU);
        p[491] = (uint8_t)((fc >> 24) & 0xFFU);
    }
    uint32_t nf = fs->fsinfo_next_free;
    if (492U + 4U <= fs->bytes_per_sector) {
        p[492] = (uint8_t)(nf & 0xFFU);
        p[493] = (uint8_t)((nf >> 8) & 0xFFU);
        p[494] = (uint8_t)((nf >> 16) & 0xFFU);
        p[495] = (uint8_t)((nf >> 24) & 0xFFU);
    }
    if (512U <= fs->bytes_per_sector) {
        p[508] = 0xAAU; p[509] = 0x55U; p[510] = 0x00U; p[511] = 0x00U;
    }
    st = write_sector_buf(fs, lba, fs->sector_buf);
    if (st != BH_FAT32_OK) {
        fs->degraded = true;
        return st;
    }
    return BH_FAT32_OK;
}

static bh_fat32_status_t ensure_cluster_at(bh_fat32_t *fs,
                                           bh_fat32_file_t *slot,
                                           uint32_t index,
                                           uint32_t *out_cluster) {
    if (slot->first_cluster == 0U) {
        if (index != 0U) {
            return BH_FAT32_ERR_OUT_OF_RANGE;
        }
        uint32_t c = 0U;
        bh_fat32_status_t st = find_free_cluster(fs, &c);
        if (st != BH_FAT32_OK) {
            return st;
        }
        /* Ordering: zero the data sector before the FAT entry is published
         * as allocated, so a published cluster never exposes stale data. */
        st = zero_cluster(fs, c);
        if (st != BH_FAT32_OK) {
            fs->degraded = true;
            return st;
        }
        st = publish_allocated_cluster(fs, c);
        if (st != BH_FAT32_OK) {
            return st;
        }
        slot->first_cluster = c;
        *out_cluster = c;
        return BH_FAT32_OK;
    }
    uint32_t cluster = slot->first_cluster;
    uint32_t steps = 0U;
    for (uint32_t i = 0U; i < index; i++) {
        if (steps++ >= fs->chain_limit) {
            return BH_FAT32_ERR_CYCLE;
        }
        uint32_t next = 0U;
        bool eoc = false;
        bh_fat32_status_t st = fat_next_cluster(fs, cluster, &next, &eoc);
        if (st != BH_FAT32_OK) {
            return st;
        }
        if (eoc) {
            uint32_t nc = 0U;
            st = find_free_cluster(fs, &nc);
            if (st != BH_FAT32_OK) {
                return st;
            }
            st = zero_cluster(fs, nc);
            if (st != BH_FAT32_OK) {
                fs->degraded = true;
                return st;
            }
            /* Ordering: new cluster zeroed, then its EOC entry published,
             * then the previous chain link points at it. */
            st = publish_allocated_cluster(fs, nc);
            if (st != BH_FAT32_OK) {
                return st;
            }
            st = fat_set_entry(fs, cluster, nc);
            if (st != BH_FAT32_OK) {
                return st;
            }
            cluster = nc;
        } else {
            cluster = next;
        }
    }
    *out_cluster = cluster;
    return BH_FAT32_OK;
}

static bh_fat32_status_t name_to_short(const char *name, uint8_t *out) {
    size_t len = strlen(name);
    if (len == 0U || len > 12U) {
        return BH_FAT32_ERR_BAD_NAME;
    }
    size_t dot = len;
    for (size_t i = 0U; i < len; i++) {
        if (name[i] == '.') {
            dot = i;
        }
    }
    bool has_ext = (dot != len);
    /* only last dot counts; recompute if multiple */
    size_t last_dot = len;
    for (size_t i = 0U; i < len; i++) {
        if (name[i] == '.') {
            last_dot = i;
        }
    }
    has_ext = (last_dot != len);
    size_t base_len = has_ext ? last_dot : len;
    size_t ext_len = has_ext ? (len - last_dot - 1U) : 0U;
    if (base_len == 0U || base_len > 8U) {
        return BH_FAT32_ERR_BAD_NAME;
    }
    if (ext_len > 3U) {
        return BH_FAT32_ERR_BAD_NAME;
    }
    for (size_t i = 0U; i < len; i++) {
        char c = name[i];
        if (c == '/' || c == '\\' || c < 0x20) {
            return BH_FAT32_ERR_BAD_NAME;
        }
    }
    memset(out, ' ', 11);
    for (size_t i = 0U; i < base_len; i++) {
        char c = name[i];
        if (c >= 'a' && c <= 'z') {
            c = (char)(c - 'a' + 'A');
        }
        out[i] = (uint8_t)c;
    }
    if (has_ext) {
        for (size_t i = 0U; i < ext_len; i++) {
            char c = name[last_dot + 1U + i];
            if (c >= 'a' && c <= 'z') {
                c = (char)(c - 'a' + 'A');
            }
            out[8U + i] = (uint8_t)c;
        }
    }
    return BH_FAT32_OK;
}

static bh_fat32_status_t find_dir_slot(bh_fat32_t *fs,
                                       uint32_t dir_cluster,
                                       uint32_t *out_sector,
                                       uint32_t *out_offset) {
    uint32_t cluster = dir_cluster;
    uint32_t steps = 0U;
    for (;;) {
        if (steps++ >= fs->chain_limit) {
            return BH_FAT32_ERR_CYCLE;
        }
        uint64_t base = 0ULL;
        bh_fat32_status_t st = cluster_to_lba(fs, cluster, &base);
        if (st != BH_FAT32_OK) {
            return st;
        }
        for (uint32_t s = 0U; s < fs->sectors_per_cluster; s++) {
            uint64_t lba = base + (uint64_t)s;
            const uint8_t *buf = NULL;
            st = read_sector_cached(fs, lba, &buf);
            if (st != BH_FAT32_OK) {
                return st;
            }
            for (uint32_t off = 0U; off < fs->bytes_per_sector; off += 32U) {
                if (fs->sector_buf[off] == 0x00U ||
                    fs->sector_buf[off] == 0xE5U) {
                    *out_sector = (uint32_t)lba;
                    *out_offset = off;
                    return BH_FAT32_OK;
                }
            }
        }
        uint32_t next = 0U;
        bool eoc = false;
        st = fat_next_cluster(fs, cluster, &next, &eoc);
        if (st != BH_FAT32_OK) {
            return st;
        }
        if (!eoc) {
            cluster = next;
            continue;
        }
        uint32_t nc = 0U;
        st = find_free_cluster(fs, &nc);
        if (st != BH_FAT32_OK) {
            return st;
        }
        st = zero_cluster(fs, nc);
        if (st != BH_FAT32_OK) {
            fs->degraded = true;
            return st;
        }
        /* Ordering: zero new directory cluster, publish EOC, then link. */
        st = publish_allocated_cluster(fs, nc);
        if (st != BH_FAT32_OK) {
            return st;
        }
        st = fat_set_entry(fs, cluster, nc);
        if (st != BH_FAT32_OK) {
            return st;
        }
        st = cluster_to_lba(fs, nc, &base);
        if (st != BH_FAT32_OK) {
            return st;
        }
        *out_sector = (uint32_t)base;
        *out_offset = 0U;
        return BH_FAT32_OK;
    }
}

static bh_fat32_status_t file_write_core(bh_fat32_t *fs,
                                         bh_fat32_file_t *slot,
                                         uint64_t offset,
                                         const void *buf,
                                         size_t len,
                                         size_t *out_written) {
    if (offset > slot->size) {
        return BH_FAT32_ERR_OUT_OF_RANGE;
    }
    if (len > 0U && (uint64_t)offset + (uint64_t)len > 0xFFFFFFFFULL) {
        return BH_FAT32_ERR_OVERFLOW;
    }
    const uint8_t *src = (const uint8_t *)buf;
    size_t remaining = len;
    size_t written = 0U;
    uint64_t pos = offset;
#define BH_FAT32_WRITE_RETURN(status_) do { \
        if (written > 0U) { \
            if (pos > (uint64_t)slot->size) { \
                slot->size = (uint32_t)pos; \
            } \
            slot->dirty = true; \
        } \
        if (out_written) { \
            *out_written = written; \
        } \
        return (status_); \
    } while (0)
    while (remaining > 0U) {
        uint64_t cluster_index = pos / (uint64_t)fs->cluster_bytes;
        if (cluster_index > 0xFFFFFFFFULL) {
            BH_FAT32_WRITE_RETURN(BH_FAT32_ERR_OVERFLOW);
        }
        if (cluster_index >= (uint64_t)fs->chain_limit) {
            BH_FAT32_WRITE_RETURN(BH_FAT32_ERR_BAD_CHAIN);
        }
        uint32_t cluster = 0U;
        bh_fat32_status_t st = ensure_cluster_at(fs, slot, (uint32_t)cluster_index, &cluster);
        if (st != BH_FAT32_OK) {
            BH_FAT32_WRITE_RETURN(st);
        }
        size_t in_cluster = (size_t)(pos % (uint64_t)fs->cluster_bytes);
        size_t sector_remain = (size_t)fs->bytes_per_sector - (in_cluster % (size_t)fs->bytes_per_sector);
        size_t cluster_remain = (size_t)fs->cluster_bytes - in_cluster;
        size_t chunk = remaining;
        if (chunk > sector_remain) {
            chunk = sector_remain;
        }
        if (chunk > cluster_remain) {
            chunk = cluster_remain;
        }
        if (chunk == 0U) {
            BH_FAT32_WRITE_RETURN(BH_FAT32_ERR_IO);
        }
        uint32_t sector_in_cluster = (uint32_t)(in_cluster / (size_t)fs->bytes_per_sector);
        uint64_t base = 0ULL;
        st = cluster_to_lba(fs, cluster, &base);
        if (st != BH_FAT32_OK) {
            BH_FAT32_WRITE_RETURN(st);
        }
        uint64_t lba = base + (uint64_t)sector_in_cluster;
        uint32_t in_sector_offset = (uint32_t)(in_cluster % (size_t)fs->bytes_per_sector);
        if (in_sector_offset == 0U && chunk == (size_t)fs->bytes_per_sector) {
            st = write_sector_buf(fs, lba, src);
        } else {
            const uint8_t *rbuf = NULL;
            st = read_sector_cached(fs, lba, &rbuf);
            if (st != BH_FAT32_OK) {
                BH_FAT32_WRITE_RETURN(st);
            }
            memcpy(fs->sector_buf + in_sector_offset, src, chunk);
            st = write_sector_buf(fs, lba, fs->sector_buf);
        }
        if (st != BH_FAT32_OK) {
            BH_FAT32_WRITE_RETURN(st);
        }
        src += chunk;
        pos += chunk;
        remaining -= chunk;
        written += chunk;
    }
#undef BH_FAT32_WRITE_RETURN
    if (pos > slot->size) {
        slot->size = (uint32_t)pos;
    }
    slot->dirty = true;
    if (out_written) {
        *out_written = written;
    }
    return BH_FAT32_OK;
}

/* ---------------- public write API ---------------- */

bh_fat32_status_t bh_fat32_create(bh_fat32_t *fs,
                                  const char *path,
                                  bh_fat32_file_t **out_file) {
    return bh_fat32_create_file(fs, path, out_file);
}

bh_fat32_status_t bh_fat32_create_file(bh_fat32_t *fs,
                                       const char *path,
                                       bh_fat32_file_t **out_file) {
    if (!fs || !path || !out_file) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    *out_file = NULL;
    bh_fat32_status_t st = fs_check(fs);
    if (st != BH_FAT32_OK) {
        return st;
    }
    if (fs->degraded) {
        return BH_FAT32_ERR_DEGRADED;
    }
    if (fs->volume->read_only) {
        return BH_FAT32_ERR_READ_ONLY;
    }
    uint32_t components = 0U;
    st = validate_path(path, &components);
    if (st != BH_FAT32_OK) {
        return st;
    }
    if (components == 0U) {
        return BH_FAT32_ERR_BAD_NAME;
    }
    size_t plen = strlen(path);
    size_t last_slash = plen;
    while (last_slash > 0U && path[last_slash - 1U] != '/') {
        last_slash--;
    }
    const char *name = path + last_slash;
    if (*name == '/') {
        name++;
    }
    if (name[0] == '\0') {
        return BH_FAT32_ERR_BAD_NAME;
    }
    char parent_path[BH_FAT32_MAX_PATH_BYTES];
    if (last_slash <= 1U) {
        parent_path[0] = '/';
        parent_path[1] = '\0';
    } else {
        memcpy(parent_path, path, last_slash);
        parent_path[last_slash] = '\0';
    }
    bh_fat32_entry_t parent_entry;
    st = resolve_path(fs, parent_path, &parent_entry);
    if (st != BH_FAT32_OK) {
        return st;
    }
    if (!parent_entry.is_dir) {
        return BH_FAT32_ERR_NOT_DIR;
    }
    uint32_t parent_cluster = parent_entry.first_cluster;
    bh_fat32_entry_t existing;
    st = lookup_in_dir(fs, parent_cluster, name, strlen(name), &existing);
    if (st == BH_FAT32_OK) {
        return BH_FAT32_ERR_EXISTS;
    }
    if (st != BH_FAT32_ERR_NOT_FOUND) {
        return st;
    }
    uint8_t shortname[11];
    st = name_to_short(name, shortname);
    if (st != BH_FAT32_OK) {
        return st;
    }
    bh_fat32_file_t *slot = NULL;
    for (uint32_t i = 0U; i < BH_FAT32_MAX_OPEN_FILES; i++) {
        if (!fs->files[i].in_use) {
            slot = &fs->files[i];
            break;
        }
    }
    if (!slot) {
        return BH_FAT32_ERR_LIMIT_EXCEEDED;
    }
    uint32_t sector = 0U;
    uint32_t offset = 0U;
    st = find_dir_slot(fs, parent_cluster, &sector, &offset);
    if (st != BH_FAT32_OK) {
        return st;
    }
    uint8_t entrybuf[32];
    memset(entrybuf, 0, sizeof(entrybuf));
    memcpy(entrybuf, shortname, 11);
    entrybuf[11] = 0x20U;
    const uint8_t *buf = NULL;
    st = read_sector_cached(fs, sector, &buf);
    if (st != BH_FAT32_OK) {
        fs->degraded = true;
        return st;
    }
    memcpy(fs->sector_buf + offset, entrybuf, 32);
    st = write_sector_buf(fs, sector, fs->sector_buf);
    if (st != BH_FAT32_OK) {
        fs->degraded = true;
        return st;
    }
    memset(slot, 0, sizeof(*slot));
    slot->in_use = true;
    slot->attributes = 0x20U;
    slot->first_cluster = 0U;
    slot->size = 0U;
    slot->position = 0ULL;
    slot->dirty = false;
    slot->has_entry_loc = true;
    slot->entry_cluster = parent_cluster;
    slot->entry_sector = sector;
    slot->entry_offset = offset;
    *out_file = slot;
    return BH_FAT32_OK;
}

bh_fat32_status_t bh_fat32_write(bh_fat32_t *fs,
                                 bh_fat32_file_t *file,
                                 const void *buf,
                                 size_t len,
                                 size_t *out_written) {
    if (!fs || !file || (buf == NULL && len > 0U)) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    if (out_written) {
        *out_written = 0U;
    }
    if (fs->degraded) {
        return BH_FAT32_ERR_DEGRADED;
    }
    bh_fat32_status_t st = fs_check(fs);
    if (st != BH_FAT32_OK) {
        return st;
    }
    if (fs->volume->read_only) {
        return BH_FAT32_ERR_READ_ONLY;
    }
    bh_fat32_file_t *slot = find_registered_file(fs, file);
    if (!slot) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    if (len == 0U) {
        return BH_FAT32_OK;
    }
    size_t written = 0U;
    st = file_write_core(fs, slot, slot->position, buf, len, &written);
    if (st == BH_FAT32_OK) {
        slot->position += (uint64_t)written;
    }
    if (out_written) {
        *out_written = written;
    }
    return st;
}

bh_fat32_status_t bh_fat32_write_at(bh_fat32_t *fs,
                                    bh_fat32_file_t *file,
                                    uint64_t offset,
                                    const void *buf,
                                    size_t len,
                                    size_t *out_written) {
    if (!fs || !file || (buf == NULL && len > 0U) || !out_written) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    *out_written = 0U;
    if (fs->degraded) {
        return BH_FAT32_ERR_DEGRADED;
    }
    bh_fat32_status_t st = fs_check(fs);
    if (st != BH_FAT32_OK) {
        return st;
    }
    if (fs->volume->read_only) {
        return BH_FAT32_ERR_READ_ONLY;
    }
    bh_fat32_file_t *slot = find_registered_file(fs, file);
    if (!slot) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    if (len == 0U) {
        return BH_FAT32_OK;
    }
    size_t written = 0U;
    st = file_write_core(fs, slot, offset, buf, len, &written);
    *out_written = written;
    return st;
}

bh_fat32_status_t bh_fat32_sync(bh_fat32_t *fs, bh_fat32_file_t *file) {
    if (!fs || !file) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    if (fs->degraded) {
        return BH_FAT32_ERR_DEGRADED;
    }
    bh_fat32_status_t st = fs_check(fs);
    if (st != BH_FAT32_OK) {
        return st;
    }
    if (fs->volume->read_only) {
        return BH_FAT32_ERR_READ_ONLY;
    }
    bh_fat32_file_t *slot = find_registered_file(fs, file);
    if (!slot) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    if (!slot->has_entry_loc) {
        slot->dirty = false;
        return BH_FAT32_OK;
    }
    /* Ordering: persist data sectors and FAT chain publications before the
     * directory entry advertises the new cluster chain and file size. */
    st = bh_fat32_flush_volume(fs);
    if (st != BH_FAT32_OK) {
        return st;
    }
    uint64_t lba = slot->entry_sector;
    const uint8_t *buf = NULL;
    st = read_sector_cached(fs, lba, &buf);
    if (st != BH_FAT32_OK) {
        fs->degraded = true;
        return st;
    }
    uint32_t off = slot->entry_offset;
    uint32_t fc = slot->first_cluster;
    fs->sector_buf[off + 20U] = (uint8_t)((fc >> 16) & 0xFFU);
    fs->sector_buf[off + 21U] = (uint8_t)((fc >> 24) & 0xFFU);
    fs->sector_buf[off + 26U] = (uint8_t)(fc & 0xFFU);
    fs->sector_buf[off + 27U] = (uint8_t)((fc >> 8) & 0xFFU);
    uint32_t sz = slot->size;
    fs->sector_buf[off + 28U] = (uint8_t)(sz & 0xFFU);
    fs->sector_buf[off + 29U] = (uint8_t)((sz >> 8) & 0xFFU);
    fs->sector_buf[off + 30U] = (uint8_t)((sz >> 16) & 0xFFU);
    fs->sector_buf[off + 31U] = (uint8_t)((sz >> 24) & 0xFFU);
    st = write_sector_buf(fs, lba, fs->sector_buf);
    if (st != BH_FAT32_OK) {
        fs->degraded = true;
        return st;
    }
    st = bh_fat32_flush_volume(fs);
    if (st != BH_FAT32_OK) {
        return st;
    }
    slot->dirty = false;
    return BH_FAT32_OK;
}

bh_fat32_status_t bh_fat32_flush(bh_fat32_t *fs, bh_fat32_file_t *file) {
    return bh_fat32_sync(fs, file);
}

bh_fat32_status_t bh_fat32_fsync(bh_fat32_t *fs, bh_fat32_file_t *file) {
    return bh_fat32_sync(fs, file);
}

bh_fat32_status_t bh_fat32_flush_volume(bh_fat32_t *fs) {
    if (!fs) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    if (fs->degraded) {
        return BH_FAT32_ERR_DEGRADED;
    }
    bh_fat32_status_t st = fs_check(fs);
    if (st != BH_FAT32_OK) {
        return st;
    }
    if (fs->volume->read_only) {
        return BH_FAT32_ERR_READ_ONLY;
    }
    bh_partition_status_t pst = bh_volume_flush(fs->volume);
    if (pst != BH_PARTITION_OK) {
        fs->degraded = true;
        return map_partition_status(pst);
    }
    return BH_FAT32_OK;
}

bool bh_fat32_is_degraded(const bh_fat32_t *fs) {
    if (!fs) {
        return true;
    }
    return fs->degraded;
}

#else /* BH_FAT32_WRITE_ENABLED */

bh_fat32_status_t bh_fat32_create(bh_fat32_t *fs, const char *path,
                                  bh_fat32_file_t **out_file) {
    (void)fs; (void)path; (void)out_file;
    return BH_FAT32_ERR_DISABLED;
}
bh_fat32_status_t bh_fat32_create_file(bh_fat32_t *fs, const char *path,
                                       bh_fat32_file_t **out_file) {
    (void)fs; (void)path; (void)out_file;
    return BH_FAT32_ERR_DISABLED;
}
bh_fat32_status_t bh_fat32_write(bh_fat32_t *fs, bh_fat32_file_t *file,
                                 const void *buf, size_t len,
                                 size_t *out_written) {
    (void)fs; (void)file; (void)buf; (void)len; (void)out_written;
    return BH_FAT32_ERR_DISABLED;
}
bh_fat32_status_t bh_fat32_write_at(bh_fat32_t *fs, bh_fat32_file_t *file,
                                    uint64_t offset, const void *buf, size_t len,
                                    size_t *out_written) {
    (void)fs; (void)file; (void)offset; (void)buf; (void)len; (void)out_written;
    return BH_FAT32_ERR_DISABLED;
}
bh_fat32_status_t bh_fat32_sync(bh_fat32_t *fs, bh_fat32_file_t *file) {
    (void)fs; (void)file;
    return BH_FAT32_ERR_DISABLED;
}
bh_fat32_status_t bh_fat32_flush(bh_fat32_t *fs, bh_fat32_file_t *file) {
    (void)fs; (void)file;
    return BH_FAT32_ERR_DISABLED;
}
bh_fat32_status_t bh_fat32_fsync(bh_fat32_t *fs, bh_fat32_file_t *file) {
    (void)fs; (void)file;
    return BH_FAT32_ERR_DISABLED;
}
bh_fat32_status_t bh_fat32_flush_volume(bh_fat32_t *fs) {
    (void)fs;
    return BH_FAT32_ERR_DISABLED;
}
bool bh_fat32_is_degraded(const bh_fat32_t *fs) {
    (void)fs;
    return true;
}

#endif /* BH_FAT32_WRITE_ENABLED */

#endif /* BH_STORAGE_ENABLE_FAT32 */
