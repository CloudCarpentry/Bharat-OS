#define _FILE_OFFSET_BITS 64
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bharat/stacks/storage/fs/fat32.h"
#include "bharat/stacks/storage/partition.h"
#include "bharat/stacks/storage/volume.h"

/* ------------------------------------------------------------------ */
/* Simulated sparse block device                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    uint32_t block_size;
    uint64_t capacity;
    uint8_t **blocks;
    bool removed;
    uint64_t generation;
    int fail_read;
    int fail_write;
    uint64_t read_calls;
    uint64_t write_calls;
    uint64_t min_lba_read;
    uint64_t max_lba_read;
    bool any_read;
} sim_disk_t;

static bh_partition_status_t sim_read(void *ctx, uint64_t lba, uint32_t count, void *buf) {
    sim_disk_t *d = (sim_disk_t *)ctx;
    if (d->removed) return BH_PARTITION_ERR_DEVICE_REMOVED;
    if (d->fail_read) return BH_PARTITION_ERR_IO;
    if (lba >= d->capacity || (uint64_t)count > d->capacity - lba) {
        return BH_PARTITION_ERR_OUT_OF_RANGE;
    }
    uint8_t *out = (uint8_t *)buf;
    for (uint32_t i = 0; i < count; i++) {
        uint64_t at = lba + i;
        if (d->blocks[at]) {
            memcpy(out + (size_t)i * d->block_size, d->blocks[at], d->block_size);
        } else {
            memset(out + (size_t)i * d->block_size, 0, d->block_size);
        }
        if (!d->any_read || at < d->min_lba_read) d->min_lba_read = at;
        if (!d->any_read || at > d->max_lba_read) d->max_lba_read = at;
        d->any_read = true;
    }
    d->read_calls++;
    return BH_PARTITION_OK;
}

static bh_partition_status_t sim_write(void *ctx, uint64_t lba, uint32_t count, const void *buf) {
    sim_disk_t *d = (sim_disk_t *)ctx;
    if (d->removed) return BH_PARTITION_ERR_DEVICE_REMOVED;
    if (d->fail_write) return BH_PARTITION_ERR_IO;
    if (lba >= d->capacity || (uint64_t)count > d->capacity - lba) {
        return BH_PARTITION_ERR_OUT_OF_RANGE;
    }
    const uint8_t *in = (const uint8_t *)buf;
    for (uint32_t i = 0; i < count; i++) {
        uint64_t at = lba + i;
        if (!d->blocks[at]) {
            d->blocks[at] = (uint8_t *)calloc(d->block_size, 1U);
            assert(d->blocks[at]);
        }
        memcpy(d->blocks[at], in + (size_t)i * d->block_size, d->block_size);
    }
    d->write_calls++;
    return BH_PARTITION_OK;
}

static bh_partition_status_t sim_flush(void *ctx) {
    sim_disk_t *d = (sim_disk_t *)ctx;
    if (d->removed) return BH_PARTITION_ERR_DEVICE_REMOVED;
    if (d->fail_write) return BH_PARTITION_ERR_IO;
    return BH_PARTITION_OK;
}

static void sim_init(sim_disk_t *d, uint32_t bs, uint64_t cap) {
    memset(d, 0, sizeof(*d));
    d->block_size = bs;
    d->capacity = cap;
    d->blocks = (uint8_t **)calloc((size_t)cap, sizeof(uint8_t *));
    assert(d->blocks);
    d->generation = 1;
}

static void sim_free(sim_disk_t *d) {
    if (!d || !d->blocks) return;
    for (uint64_t i = 0; i < d->capacity; i++) {
        free(d->blocks[i]);
    }
    free(d->blocks);
    d->blocks = NULL;
}

static sim_disk_t sim_clone(const sim_disk_t *src) {
    sim_disk_t d;
    sim_init(&d, src->block_size, src->capacity);
    d.generation = src->generation;
    for (uint64_t i = 0; i < src->capacity; i++) {
        if (src->blocks[i]) {
            d.blocks[i] = (uint8_t *)malloc(src->block_size);
            assert(d.blocks[i]);
            memcpy(d.blocks[i], src->blocks[i], src->block_size);
        }
    }
    return d;
}

static uint8_t *disk_sector(sim_disk_t *d, uint64_t lba) {
    assert(lba < d->capacity);
    if (!d->blocks[lba]) {
        d->blocks[lba] = (uint8_t *)calloc(d->block_size, 1U);
        assert(d->blocks[lba]);
    }
    return d->blocks[lba];
}

static void disk_write_bytes(sim_disk_t *d, uint64_t lba, uint32_t off,
                             const void *data, size_t len) {
    assert(lba < d->capacity);
    assert((uint64_t)off + (uint64_t)len <= d->block_size);
    uint8_t *sec = disk_sector(d, lba);
    memcpy(sec + off, data, len);
}

static bh_block_device_t sim_dev(sim_disk_t *d) {
    bh_block_device_t dev;
    memset(&dev, 0, sizeof(dev));
    dev.block_size = d->block_size;
    dev.capacity_blocks = d->capacity;
    dev.read_only = false;
    dev.generation = d->generation;
    dev.removed = d->removed;
    dev.read_blocks = sim_read;
    dev.write_blocks = sim_write;
    dev.flush = sim_flush;
    dev.ctx = d;
    return dev;
}

/* ------------------------------------------------------------------ */
/* Independent FAT32 fixture builder                                   */
/* ------------------------------------------------------------------ */

static uint8_t pattern_byte(uint32_t seed, uint64_t index) {
    return (uint8_t)(((seed * 31u) ^ (index * 17u) ^ (index >> 8)) & 0xFFu);
}

static void wr16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void wr32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void wr64le(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) {
        p[i] = (uint8_t)((v >> (8 * i)) & 0xFFu);
    }
}

#define MAX_DIR_CLUSTERS 8
#define MAX_CHAIN_TRACK 8

typedef struct {
    sim_disk_t *disk;
    uint32_t bs;
    uint32_t spc;
    uint32_t reserved;
    uint32_t num_fats;
    uint32_t fat_size;
    uint32_t total_sectors;
    uint32_t data_start;
    uint32_t cluster_count;
    uint32_t root_cluster;
    uint32_t active_fat;
    uint32_t fat_write_mask;
    uint64_t base_lba;
    uint32_t next_cluster;
    uint32_t entries_per_cluster;
    uint8_t media;
} mkfs_t;

typedef struct {
    mkfs_t *mk;
    uint32_t chain[MAX_DIR_CLUSTERS];
    uint32_t nclusters;
    uint32_t used_slots;
} mdir_t;

typedef struct {
    sim_disk_t disk;
    mkfs_t mk;
    uint32_t multi_chain[4];
    uint32_t frag_chain[6];
    uint32_t cycle_chain[4];
    uint32_t bench_first;
    uint32_t subdir_cluster;
    uint32_t deepdir_cluster;
} fixture_t;

static uint64_t mk_abs_lba(const mkfs_t *mk, uint64_t rel_lba) {
    return mk->base_lba + rel_lba;
}

static uint64_t mk_cluster_lba(const mkfs_t *mk, uint32_t cluster) {
    assert(cluster >= 2U && cluster <= mk->cluster_count + 1U);
    return mk_abs_lba(mk, (uint64_t)mk->data_start +
                           (uint64_t)(cluster - 2U) * (uint64_t)mk->spc);
}

static void mk_set_fat(mkfs_t *mk, uint32_t cluster, uint32_t value) {
    assert(cluster >= 2U && cluster <= mk->cluster_count + 1U);
    for (uint32_t f = 0; f < mk->num_fats; f++) {
        if ((mk->fat_write_mask & (1u << f)) == 0U) continue;
        uint64_t byte_off = (uint64_t)cluster * 4ULL;
        uint64_t rel = (uint64_t)mk->reserved + (uint64_t)f * (uint64_t)mk->fat_size +
                       byte_off / (uint64_t)mk->bs;
        uint32_t in_sec = (uint32_t)(byte_off % (uint64_t)mk->bs);
        uint8_t *sec = disk_sector(mk->disk, mk_abs_lba(mk, rel));
        wr32le(sec + in_sec, value & 0x0FFFFFFFU);
    }
}

static uint32_t mk_alloc_cluster(mkfs_t *mk) {
    uint32_t c = mk->next_cluster++;
    assert(c <= mk->cluster_count + 1U);
    mk_set_fat(mk, c, 0x0FFFFFFFU);
    return c;
}

static uint32_t mk_get_fat(const mkfs_t *mk, uint32_t cluster) {
    uint64_t byte_off = (uint64_t)cluster * 4ULL;
    uint64_t rel = (uint64_t)mk->reserved +
                   (uint64_t)mk->active_fat * (uint64_t)mk->fat_size +
                   byte_off / (uint64_t)mk->bs;
    uint32_t off = (uint32_t)(byte_off % (uint64_t)mk->bs);
    const uint8_t *sec = mk->disk->blocks[mk_abs_lba(mk, rel)];
    assert(sec != NULL);
    return (uint32_t)sec[off] |
           ((uint32_t)sec[off + 1U] << 8) |
           ((uint32_t)sec[off + 2U] << 16) |
           ((uint32_t)sec[off + 3U] << 24);
}

static void mk_alloc_chain(mkfs_t *mk, uint32_t count, uint32_t *out) {
    assert(count > 0U && count <= MAX_CHAIN_TRACK);
    uint32_t prev = 0U;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t c = mk_alloc_cluster(mk);
        out[i] = c;
        if (prev != 0U) mk_set_fat(mk, prev, c);
        prev = c;
    }
    mk_set_fat(mk, prev, 0x0FFFFFFFU);
}

static void mk_write_cluster_pattern(mkfs_t *mk, uint32_t cluster,
                                     uint64_t global_off, uint32_t seed,
                                     uint64_t file_size) {
    uint8_t tmp[4096];
    uint32_t cluster_bytes = mk->bs * mk->spc;
    assert(mk->bs <= sizeof(tmp));
    for (uint32_t s = 0; s < mk->spc; s++) {
        for (uint32_t j = 0; j < mk->bs; j++) {
            uint64_t idx = global_off + (uint64_t)s * mk->bs + j;
            if (idx < file_size) {
                tmp[j] = pattern_byte(seed, idx);
            } else {
                tmp[j] = 0U;
            }
        }
        disk_write_bytes(mk->disk, mk_cluster_lba(mk, cluster) + s, 0, tmp, mk->bs);
    }
    (void)cluster_bytes;
}

static void mk_write_cluster_data(mkfs_t *mk, uint32_t cluster,
                                  const uint8_t *data, size_t len,
                                  uint64_t global_off) {
    uint8_t tmp[4096];
    assert(mk->bs <= sizeof(tmp));
    for (uint32_t s = 0; s < mk->spc; s++) {
        memset(tmp, 0, mk->bs);
        for (uint32_t j = 0; j < mk->bs; j++) {
            uint64_t idx = global_off + (uint64_t)s * mk->bs + j;
            if (idx < len) tmp[j] = data[idx];
        }
        disk_write_bytes(mk->disk, mk_cluster_lba(mk, cluster) + s, 0, tmp, mk->bs);
        (void)global_off;
    }
}

static void mk_init(mkfs_t *mk, sim_disk_t *disk, uint64_t base_lba,
                    uint32_t bs, uint32_t spc, uint32_t reserved,
                    uint32_t num_fats, uint32_t fat_size,
                    uint32_t cluster_count, uint16_t ext_flags,
                    uint32_t fat_write_mask, const char *label) {
    memset(mk, 0, sizeof(*mk));
    mk->disk = disk;
    mk->bs = bs;
    mk->spc = spc;
    mk->reserved = reserved;
    mk->num_fats = num_fats;
    mk->fat_size = fat_size;
    mk->cluster_count = cluster_count;
    mk->root_cluster = 2U;
    mk->active_fat = ((ext_flags & 0x0080U) != 0U) ? (uint32_t)(ext_flags & 0x0FU) : 0U;
    mk->fat_write_mask = fat_write_mask;
    mk->base_lba = base_lba;
    mk->next_cluster = 2U;
    mk->entries_per_cluster = (bs / 32U) * spc;
    mk->media = 0xF8U;
    mk->data_start = reserved + num_fats * fat_size;
    mk->total_sectors = mk->data_start + cluster_count * spc;
    assert(base_lba + mk->total_sectors <= disk->capacity);
    assert(mk->active_fat < num_fats);

    uint8_t *boot = disk_sector(disk, base_lba);
    memset(boot, 0, bs);
    boot[0] = 0xEB;
    boot[1] = 0x58;
    boot[2] = 0x90;
    memcpy(boot + 3, "BHARAT  ", 8);
    wr16(boot + 11, (uint16_t)bs);
    boot[13] = (uint8_t)spc;
    wr16(boot + 14, (uint16_t)reserved);
    boot[16] = (uint8_t)num_fats;
    wr16(boot + 17, 0);
    wr16(boot + 19, 0);
    boot[21] = mk->media;
    wr16(boot + 22, 0);
    wr16(boot + 24, 32);
    wr16(boot + 26, 64);
    wr32le(boot + 28, 0);
    wr32le(boot + 32, mk->total_sectors);
    wr32le(boot + 36, fat_size);
    wr16(boot + 40, ext_flags);
    wr16(boot + 42, 0);
    wr32le(boot + 44, mk->root_cluster);
    wr16(boot + 48, 1);
    wr16(boot + 50, 6);
    boot[64] = 0x80;
    boot[66] = 0x29;
    wr32le(boot + 67, 0x12345678U);
    {
        char lbl[11];
        memset(lbl, ' ', 11);
        size_t n = strlen(label);
        if (n > 11) n = 11;
        memcpy(lbl, label, n);
        memcpy(boot + 71, lbl, 11);
    }
    memcpy(boot + 82, "FAT32   ", 8);
    boot[510] = 0x55;
    boot[511] = 0xAA;

    if (reserved > 6U) {
        uint8_t *backup = disk_sector(disk, base_lba + 6U);
        memcpy(backup, boot, bs);
    }

    uint8_t *fsinfo = disk_sector(disk, base_lba + 1U);
    memset(fsinfo, 0, bs);
    wr32le(fsinfo + 0, 0x41615252U);
    wr32le(fsinfo + 484, 0x61417272U);
    wr32le(fsinfo + 488, cluster_count);
    wr32le(fsinfo + 492, 3U);
    wr32le(fsinfo + 508, 0xAA550000U);

    for (uint32_t f = 0; f < num_fats; f++) {
        uint64_t fat_rel = (uint64_t)reserved + (uint64_t)f * fat_size;
        uint8_t *sec = disk_sector(disk, base_lba + fat_rel);
        memset(sec, 0, bs);
        if ((fat_write_mask & (1u << f)) != 0U) {
            wr32le(sec + 0, 0x0FFFFF00U | (uint32_t)mk->media);
            wr32le(sec + 4, 0x0FFFFFFFU);
        }
    }
}

/* UTF-8 to UTF-16LE units (builder side). */
static size_t utf8_to_utf16(const char *s, uint16_t *out, size_t cap) {
    size_t n = 0;
    const uint8_t *p = (const uint8_t *)s;
    while (*p) {
        uint32_t cp;
        if (*p < 0x80U) {
            cp = *p++;
        } else if ((*p & 0xE0U) == 0xC0U) {
            cp = (uint32_t)(p[0] & 0x1FU) << 6;
            cp |= (uint32_t)(p[1] & 0x3FU);
            p += 2;
        } else if ((*p & 0xF0U) == 0xE0U) {
            cp = (uint32_t)(p[0] & 0x0FU) << 12;
            cp |= (uint32_t)(p[1] & 0x3FU) << 6;
            cp |= (uint32_t)(p[2] & 0x3FU);
            p += 3;
        } else {
            cp = (uint32_t)(p[0] & 0x07U) << 18;
            cp |= (uint32_t)(p[1] & 0x3FU) << 12;
            cp |= (uint32_t)(p[2] & 0x3FU) << 6;
            cp |= (uint32_t)(p[3] & 0x3FU);
            p += 4;
        }
        if (cp <= 0xFFFFU) {
            assert(n < cap);
            out[n++] = (uint16_t)cp;
        } else {
            cp -= 0x10000U;
            assert(n + 2 <= cap);
            out[n++] = (uint16_t)(0xD800U + (cp >> 10));
            out[n++] = (uint16_t)(0xDC00U + (cp & 0x3FFU));
        }
    }
    return n;
}

static uint8_t lfn_checksum(const uint8_t *name11) {
    uint8_t sum = 0U;
    for (int i = 0; i < 11; i++) {
        sum = (uint8_t)(((sum & 1U) != 0U) ? (0x80U + (sum >> 1)) : (sum >> 1));
        sum = (uint8_t)(sum + name11[i]);
    }
    return sum;
}

static void mdir_init(mdir_t *dir, mkfs_t *mk, const uint32_t *chain, uint32_t nclusters) {
    assert(nclusters > 0U && nclusters <= MAX_DIR_CLUSTERS);
    memset(dir, 0, sizeof(*dir));
    dir->mk = mk;
    dir->nclusters = nclusters;
    for (uint32_t i = 0; i < nclusters; i++) dir->chain[i] = chain[i];
}

static void mdir_push(mdir_t *dir, const uint8_t *entry32) {
    mkfs_t *mk = dir->mk;
    assert(dir->used_slots < dir->nclusters * mk->entries_per_cluster);
    uint32_t cluster_index = dir->used_slots / mk->entries_per_cluster;
    uint32_t slot = dir->used_slots % mk->entries_per_cluster;
    uint32_t byte_in_cluster = slot * 32U;
    uint32_t sector_in = byte_in_cluster / mk->bs;
    uint32_t off = byte_in_cluster % mk->bs;
    uint64_t lba = mk_cluster_lba(mk, dir->chain[cluster_index]) + sector_in;
    disk_write_bytes(mk->disk, lba, off, entry32, 32U);
    dir->used_slots++;
}

static void mdir_add(mdir_t *dir, const uint8_t short11[11], uint8_t ntres,
                     const char *long_name, uint8_t attr,
                     uint32_t first_cluster, uint32_t size,
                     int lfn_variant) {
    if (long_name) {
        uint16_t units[260];
        memset(units, 0, sizeof(units));
        size_t nu = utf8_to_utf16(long_name, units, 259);
        uint16_t lfn[260];
        for (size_t i = 0; i < 260; i++) lfn[i] = 0xFFFFU;
        for (size_t i = 0; i < nu; i++) lfn[i] = units[i];
        lfn[nu] = 0U;
        size_t n_entries = (nu + 1U + 12U) / 13U;
        assert(n_entries >= 1U && n_entries <= 20U);
        uint8_t cs = lfn_checksum(short11);
        if (lfn_variant == 1) cs = (uint8_t)(cs ^ 0xFFU);
        static const uint8_t offsets[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 26, 28};
        for (size_t seq = n_entries; seq >= 1U; seq--) {
            uint8_t e[32];
            memset(e, 0, sizeof(e));
            uint8_t seq_byte = (uint8_t)(seq & 0x1FU);
            if (seq == n_entries) {
                if (lfn_variant != 2) seq_byte |= 0x40U;
            }
            e[0] = seq_byte;
            e[11] = 0x0FU;
            e[12] = 0U;
            e[13] = cs;
            for (size_t k = 0; k < 13U; k++) {
                uint16_t u = lfn[(seq - 1U) * 13U + k];
                if (lfn_variant == 3 && seq == n_entries && k == 0U) {
                    u = 0xD800U; /* lone high surrogate */
                }
                e[offsets[k]] = (uint8_t)(u & 0xFFU);
                e[offsets[k] + 1U] = (uint8_t)((u >> 8) & 0xFFU);
            }
            mdir_push(dir, e);
            if (seq == 1U) break;
        }
    }
    uint8_t e[32];
    memset(e, 0, sizeof(e));
    memcpy(e, short11, 11);
    e[11] = attr;
    e[12] = ntres;
    wr16(e + 20, (uint16_t)(first_cluster >> 16));
    wr16(e + 26, (uint16_t)(first_cluster & 0xFFFFU));
    wr32le(e + 28, size);
    mdir_push(dir, e);
}

static uint32_t mk_add_dir(mkfs_t *mk, mdir_t *parent, const uint8_t short11[11],
                           const char *long_name, uint32_t nclusters, mdir_t *out_dir) {
    uint32_t chain[MAX_DIR_CLUSTERS];
    assert(nclusters <= MAX_DIR_CLUSTERS);
    mk_alloc_chain(mk, nclusters, chain);
    mdir_add(parent, short11, 0, long_name, 0x10U, chain[0], 0U, 0);
    if (out_dir) mdir_init(out_dir, mk, chain, nclusters);
    return chain[0];
}

static uint32_t mk_add_file_pattern(mkfs_t *mk, mdir_t *dir,
                                    const uint8_t short11[11], const char *long_name,
                                    uint32_t seed, uint32_t size, bool fragmented,
                                    uint32_t *out_chain, uint32_t max_chain,
                                    uint32_t *out_count) {
    if (size == 0U) {
        mdir_add(dir, short11, 0, long_name, 0x20U, 0U, 0U, 0);
        if (out_count) *out_count = 0U;
        return 0U;
    }
    uint32_t cluster_bytes = mk->bs * mk->spc;
    uint32_t nclusters = (size + cluster_bytes - 1U) / cluster_bytes;
    uint32_t prev = 0U;
    for (uint32_t i = 0; i < nclusters; i++) {
        uint32_t c = mk_alloc_cluster(mk);
        if (out_chain && i < max_chain) out_chain[i] = c;
        if (prev != 0U) mk_set_fat(mk, prev, c);
        prev = c;
        if (fragmented && i + 1U < nclusters) {
            (void)mk_alloc_cluster(mk); /* decoy creates non-contiguous clusters */
        }
    }
    mk_set_fat(mk, prev, 0x0FFFFFFFU);
    uint64_t g = 0ULL;
    for (uint32_t i = 0; i < nclusters; i++) {
        uint32_t c = (out_chain && i < max_chain) ? out_chain[i] : 0U;
        if (c == 0U) {
            /* Recover cluster from FAT chain not needed in tests that pass out_chain. */
            assert(false);
        }
        mk_write_cluster_pattern(mk, c, g, seed, size);
        g += cluster_bytes;
    }
    mdir_add(dir, short11, 0, long_name, 0x20U, out_chain ? out_chain[0] : 0U, size, 0);
    if (out_count) *out_count = nclusters;
    return out_chain ? out_chain[0] : 0U;
}

static uint32_t mk_add_file_text(mkfs_t *mk, mdir_t *dir,
                                 const uint8_t short11[11], const char *long_name,
                                 const char *text) {
    size_t len = strlen(text);
    uint32_t cluster = mk_alloc_cluster(mk);
    mk_set_fat(mk, cluster, 0x0FFFFFFFU);
    mk_write_cluster_data(mk, cluster, (const uint8_t *)text, len, 0);
    mdir_add(dir, short11, 0, long_name, 0x20U, cluster, (uint32_t)len, 0);
    return cluster;
}

static const uint8_t SH_README[11] = {'R','E','A','D','M','E',' ',' ','T','X','T'};
static const uint8_t SH_EMPTY[11]  = {'E','M','P','T','Y',' ',' ',' ','T','X','T'};
static const uint8_t SH_MULTI[11]  = {'M','U','L','T','I',' ',' ',' ','B','I','N'};
static const uint8_t SH_FRAG[11]   = {'F','R','A','G',' ',' ',' ',' ','B','I','N'};
static const uint8_t SH_LFN[11]    = {'T','H','I','S','I','S','~','1','T','X','T'};
static const uint8_t SH_UNI[11]    = {'C','A','F','E','_','1','~','1','T','X','T'};
static const uint8_t SH_EMOJI[11]  = {'R','O','C','K','E','T','~','1','B','I','N'};
static const uint8_t SH_SUBDIR[11] = {'S','U','B','D','I','R',' ',' ',' ',' ',' '};
static const uint8_t SH_NESTED[11] = {'N','E','S','T','E','D',' ',' ','T','X','T'};
static const uint8_t SH_DEEPDIR[11]= {'D','E','E','P','D','I','R',' ',' ',' ',' '};
static const uint8_t SH_DEEP[11]   = {'D','E','E','P',' ',' ',' ',' ','T','X','T'};
static const uint8_t SH_CYCLE[11]  = {'C','Y','C','L','E',' ',' ',' ','B','I','N'};
static const uint8_t SH_BENCH[11]  = {'B','E','N','C','H',' ',' ',' ','B','I','N'};
static const uint8_t SH_BADLF[11]  = {'B','A','D','L','F',' ',' ',' ',' ',' ',' '};
static const uint8_t SH_BADCHK[11] = {'B','A','D','C','H','K',' ',' ','T','X','T'};
static const uint8_t SH_BADSEQ[11] = {'B','A','D','S','E','Q',' ',' ','T','X','T'};
static const uint8_t SH_BADUTF[11] = {'B','A','D','U','T','F',' ',' ','T','X','T'};

#define README_TEXT "Hello Bharat-OS FAT32!\n"
#define LFN_TEXT "lfn-content\n"
#define UNI_TEXT "unicode-content\n"
#define EMOJI_TEXT "emoji-content\n"
#define NESTED_TEXT "nested-file\n"
#define DEEP_TEXT "deep-file\n"
#define BADCHK_TEXT "badlfn1\n"
#define BADSEQ_TEXT "badlfn2\n"
#define BADUTF_TEXT "badlfn3\n"

#define BASE_BS 512U
#define BASE_SPC 1U
#define BASE_RESERVED 32U
#define BASE_FATS 2U
#define BASE_FAT_SIZE 520U
#define BASE_CLUSTERS 66000U
#define BASE_TOTAL (BASE_RESERVED + BASE_FATS * BASE_FAT_SIZE + BASE_CLUSTERS * BASE_SPC)

#define BENCH_SIZE (2U * 1024U * 1024U)

typedef struct {
    uint32_t bs;
    uint32_t spc;
    uint32_t bytes_per_cluster;
    uint32_t reserved;
    uint32_t num_fats;
    uint32_t fat_size;
    uint32_t data_start;
    uint32_t total_sectors;
    uint32_t cluster_count;
    uint32_t root_cluster;
    uint32_t active_fat;
    uint64_t base_lba;
} layout_t;

static void layout_from_mk(const mkfs_t *mk, layout_t *L) {
    L->bs = mk->bs;
    L->spc = mk->spc;
    L->bytes_per_cluster = mk->bs * mk->spc;
    L->reserved = mk->reserved;
    L->num_fats = mk->num_fats;
    L->fat_size = mk->fat_size;
    L->data_start = mk->data_start;
    L->total_sectors = mk->total_sectors;
    L->cluster_count = mk->cluster_count;
    L->root_cluster = mk->root_cluster;
    L->active_fat = mk->active_fat;
    L->base_lba = mk->base_lba;
}

static void build_main_fixture(fixture_t *fx, uint32_t bs, uint32_t spc,
                               uint32_t fat_size, uint32_t cluster_count,
                               uint64_t base_lba, uint32_t extra_capacity,
                               uint16_t ext_flags, uint32_t fat_mask,
                               bool include_bench, bool include_core_files) {
    memset(fx, 0, sizeof(*fx));
    uint32_t data_start = BASE_RESERVED + BASE_FATS * fat_size;
    uint64_t total = (uint64_t)data_start + (uint64_t)cluster_count * spc;
    sim_init(&fx->disk, bs, base_lba + total + extra_capacity);
    mk_init(&fx->mk, &fx->disk, base_lba, bs, spc, BASE_RESERVED,
            BASE_FATS, fat_size, cluster_count, ext_flags, fat_mask, "BHATEST");
    mkfs_t *mk = &fx->mk;

    uint32_t root_chain[4];
    mk_alloc_chain(mk, 4U, root_chain);
    assert(root_chain[0] == mk->root_cluster);
    mdir_t root;
    mdir_init(&root, mk, root_chain, 4U);

    uint8_t vol_label[32];
    memset(vol_label, 0, sizeof(vol_label));
    memcpy(vol_label, "BHATEST    ", 11);
    vol_label[11] = 0x08U;
    mdir_push(&root, vol_label);

    uint8_t deleted[32];
    memset(deleted, 0, sizeof(deleted));
    memcpy(deleted, "DELETED TXT", 11);
    deleted[0] = 0xE5U;
    deleted[11] = 0x20U;
    mdir_push(&root, deleted);

    if (!include_core_files) {
        /* Minimal volume for the 4096-byte sector test. */
        mk_add_file_text(mk, &root, SH_README, NULL, README_TEXT);
        return;
    }

    mk_add_file_text(mk, &root, SH_README, NULL, README_TEXT);
    mdir_add(&root, SH_EMPTY, 0, NULL, 0x20U, 0U, 0U, 0);

    /* MULTI.BIN: 4 contiguous clusters, size 1659 bytes. */
    {
        uint32_t size = 3U * bs * spc + 123U;
        uint32_t n = 0;
        mk_add_file_pattern(mk, &root, SH_MULTI, NULL, 3U, size, false,
                            fx->multi_chain, 4U, &n);
        assert(n == 4U);
    }

    /* FRAG.BIN: 6 clusters with decoy clusters between them. */
    {
        uint32_t size = 5U * bs * spc + 77U;
        uint32_t n = 0;
        mk_add_file_pattern(mk, &root, SH_FRAG, NULL, 5U, size, true,
                            fx->frag_chain, 6U, &n);
        assert(n == 6U);
        for (uint32_t i = 1; i < n; i++) {
            assert(fx->frag_chain[i] != fx->frag_chain[i - 1U] + 1U);
        }
    }

    mk_add_file_text(mk, &root, SH_LFN,
                     "This is a long filename with spaces and uppercase.TXT",
                     LFN_TEXT);
    mk_add_file_text(mk, &root, SH_UNI, "caf\xc3\xa9-\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e.txt",
                     UNI_TEXT);
    mk_add_file_text(mk, &root, SH_EMOJI, "rocket-\xF0\x9F\x9A\x80.bin", EMOJI_TEXT);

    mdir_t sub;
    fx->subdir_cluster = mk_add_dir(mk, &root, SH_SUBDIR, NULL, 2U, &sub);
    mk_add_file_text(mk, &sub, SH_NESTED, NULL, NESTED_TEXT);

    mdir_t deep;
    fx->deepdir_cluster = mk_add_dir(mk, &sub, SH_DEEPDIR, NULL, 1U, &deep);
    mk_add_file_text(mk, &deep, SH_DEEP, NULL, DEEP_TEXT);

    mdir_t badlf;
    mk_add_dir(mk, &root, SH_BADLF, NULL, 1U, &badlf);
    {
        /* Malformed LFN entries: wrong checksum, wrong sequence, lone surrogate. */
        uint8_t e[32];
        memset(e, 0, sizeof(e));
        /* BADCHK with bad checksum */
        uint16_t units[260];
        memset(units, 0, sizeof(units));
        const char *bn1 = "Bad Checksum Name.txt";
        size_t nu1 = utf8_to_utf16(bn1, units, 259);
        uint16_t lfn[260];
        for (size_t i = 0; i < 260; i++) lfn[i] = 0xFFFFU;
        for (size_t i = 0; i < nu1; i++) lfn[i] = units[i];
        lfn[nu1] = 0U;
        size_t ne = (nu1 + 1U + 12U) / 13U;
        uint8_t cs = (uint8_t)(lfn_checksum(SH_BADCHK) ^ 0xFFU);
        static const uint8_t offs[13] = {1,3,5,7,9,14,16,18,20,22,24,26,28};
        for (size_t seq = ne; seq >= 1U; seq--) {
            memset(e, 0, sizeof(e));
            e[0] = (uint8_t)(seq | ((seq == ne) ? 0x40U : 0U));
            e[11] = 0x0FU;
            e[13] = cs;
            for (size_t k = 0; k < 13U; k++) {
                uint16_t u = lfn[(seq - 1U) * 13U + k];
                e[offs[k]] = (uint8_t)(u & 0xFFU);
                e[offs[k] + 1U] = (uint8_t)(u >> 8);
            }
            mdir_push(&badlf, e);
            if (seq == 1U) break;
        }
        uint32_t c1 = mk_alloc_cluster(mk);
        mk_write_cluster_data(mk, c1, (const uint8_t *)BADCHK_TEXT,
                              strlen(BADCHK_TEXT), 0);
        uint8_t se[32];
        memset(se, 0, sizeof(se));
        memcpy(se, SH_BADCHK, 11);
        se[11] = 0x20U;
        wr16(se + 26, (uint16_t)c1);
        wr32le(se + 28, (uint32_t)strlen(BADCHK_TEXT));
        mdir_push(&badlf, se);

        mdir_add(&badlf, SH_BADSEQ, 0, "Bad Sequence Name.txt", 0x20U, 0U, 0U, 2);
        /* Give BADSEQ a valid first cluster so open by short succeeds. */
        uint32_t c2 = mk_alloc_cluster(mk);
        mk_write_cluster_data(mk, c2, (const uint8_t *)BADSEQ_TEXT,
                              strlen(BADSEQ_TEXT), 0);
        /* Patch the short entry just written at the current tail. */
        {
            uint32_t used = badlf.used_slots - 1U;
            uint32_t ci = used / mk->entries_per_cluster;
            uint32_t slot = used % mk->entries_per_cluster;
            uint32_t byte_in_cluster = slot * 32U;
            uint64_t lba = mk_cluster_lba(mk, badlf.chain[ci]) +
                           byte_in_cluster / mk->bs;
            uint32_t off = byte_in_cluster % mk->bs;
            uint8_t *sec = disk_sector(mk->disk, lba);
            wr16(sec + off + 26, (uint16_t)c2);
            wr32le(sec + off + 28, (uint32_t)strlen(BADSEQ_TEXT));
        }

        mdir_add(&badlf, SH_BADUTF, 0, "BadUtf.txt", 0x20U, 0U, 0U, 3);
        uint32_t c3 = mk_alloc_cluster(mk);
        mk_write_cluster_data(mk, c3, (const uint8_t *)BADUTF_TEXT,
                              strlen(BADUTF_TEXT), 0);
        {
            uint32_t used = badlf.used_slots - 1U;
            uint32_t ci = used / mk->entries_per_cluster;
            uint32_t slot = used % mk->entries_per_cluster;
            uint32_t byte_in_cluster = slot * 32U;
            uint64_t lba = mk_cluster_lba(mk, badlf.chain[ci]) +
                           byte_in_cluster / mk->bs;
            uint32_t off = byte_in_cluster % mk->bs;
            uint8_t *sec = disk_sector(mk->disk, lba);
            wr16(sec + off + 26, (uint16_t)c3);
            wr32le(sec + off + 28, (uint32_t)strlen(BADUTF_TEXT));
        }
    }

    /* CYCLE.BIN: valid 4-cluster chain, size exactly 4 clusters. */
    {
        uint32_t size = 4U * bs * spc;
        uint32_t n = 0;
        mk_add_file_pattern(mk, &root, SH_CYCLE, NULL, 9U, size, false,
                            fx->cycle_chain, 4U, &n);
        assert(n == 4U);
    }

    if (include_bench) {
        uint32_t size = BENCH_SIZE;
        uint32_t nclusters = size / (bs * spc);
        uint32_t first = mk_alloc_cluster(mk);
        fx->bench_first = first;
        uint32_t prev = first;
        for (uint32_t i = 1; i < nclusters; i++) {
            uint32_t c = mk_alloc_cluster(mk);
            mk_set_fat(mk, prev, c);
            prev = c;
        }
        mk_set_fat(mk, prev, 0x0FFFFFFFU);
        uint32_t c = first;
        uint64_t global = 0;
        for (uint32_t i = 0; i < nclusters; i++) {
            mk_write_cluster_pattern(mk, c, global, 7U, size);
            global += (uint64_t)bs * spc;
            if (i + 1U < nclusters) c = mk_get_fat(mk, c);
        }
        mdir_add(&root, SH_BENCH, 0, NULL, 0x20U, first, size, 0);
    }
}

/* Mutate a FAT entry in an already-built layout. */
static void mutate_fat(sim_disk_t *d, const layout_t *L, uint32_t cluster,
                       uint32_t value) {
    uint64_t byte_off = (uint64_t)cluster * 4ULL;
    uint64_t rel = (uint64_t)L->reserved +
                   (uint64_t)L->active_fat * (uint64_t)L->fat_size +
                   byte_off / (uint64_t)L->bs;
    uint32_t off = (uint32_t)(byte_off % (uint64_t)L->bs);
    uint8_t *sec = disk_sector(d, L->base_lba + rel);
    wr32le(sec + off, value & 0x0FFFFFFFu);
}

/* ------------------------------------------------------------------ */
/* Test helpers                                                        */
/* ------------------------------------------------------------------ */

static int g_pass = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static void test_section(const char *name) {
    printf("  %s...\n", name);
    g_pass++;
}

static uint32_t mount_main(fixture_t *fx, bh_volume_t *vol,
                           bh_block_device_t *dev, uint8_t *sbuf,
                           bh_fat32_t *fs) {
    *dev = sim_dev(&fx->disk);
    CHECK(bh_volume_init(vol, dev, 0, BASE_TOTAL, true) == BH_PARTITION_OK);
    CHECK(bh_fat32_mount(fs, vol, sbuf, 512) == BH_FAT32_OK);
    return 0;
}

static void check_file_bytes(bh_fat32_t *fs, const char *path,
                             const uint8_t *expected, size_t size) {
    bh_fat32_file_t *f = NULL;
    CHECK(bh_fat32_open(fs, path, &f) == BH_FAT32_OK);
    CHECK(f != NULL);
    bh_fat32_file_info_t info;
    CHECK(bh_fat32_file_query(fs, f, &info) == BH_FAT32_OK);
    CHECK(info.size == (uint64_t)size);
    CHECK(!info.is_dir);
    uint8_t *buf = (uint8_t *)malloc(size ? size : 1U);
    CHECK(buf);
    size_t got = 0;
    CHECK(bh_fat32_read(fs, f, buf, size + 16U, &got) == BH_FAT32_OK);
    CHECK(got == size);
    if (size) CHECK(memcmp(buf, expected, size) == 0);
    size_t eof = 99;
    CHECK(bh_fat32_read(fs, f, buf, 8, &eof) == BH_FAT32_OK);
    CHECK(eof == 0U);
    CHECK(bh_fat32_close(fs, f) == BH_FAT32_OK);
    free(buf);
}

static void check_pattern_file(bh_fat32_t *fs, const char *path,
                               uint32_t seed, uint32_t size) {
    bh_fat32_file_t *f = NULL;
    CHECK(bh_fat32_open(fs, path, &f) == BH_FAT32_OK);
    uint8_t *buf = (uint8_t *)malloc(size);
    CHECK(buf);
    size_t got = 0;
    CHECK(bh_fat32_read(fs, f, buf, size, &got) == BH_FAT32_OK);
    CHECK(got == size);
    for (uint32_t i = 0; i < size; i++) {
        CHECK(buf[i] == pattern_byte(seed, i));
    }
    CHECK(bh_fat32_close(fs, f) == BH_FAT32_OK);
    free(buf);
}

static bool dir_has_name(bh_fat32_t *fs, const char *path, const char *want,
                         uint32_t *count_out) {
    bh_fat32_dir_t *dir = NULL;
    CHECK(bh_fat32_opendir(fs, path, &dir) == BH_FAT32_OK);
    bool found = false;
    uint32_t count = 0;
    for (;;) {
        bh_fat32_entry_t e;
        bh_fat32_status_t st = bh_fat32_readdir(fs, dir, &e);
        if (st == BH_FAT32_END_OF_DIR) break;
        CHECK(st == BH_FAT32_OK);
        count++;
        if (strcmp(e.name, want) == 0) found = true;
        CHECK(strcmp(e.name, ".") != 0 && strcmp(e.name, "..") != 0);
        CHECK(strcmp(e.name, "DELETED.TXT") != 0);
        CHECK(strcmp(e.name, "BHATEST") != 0);
    }
    CHECK(bh_fat32_closedir(fs, dir) == BH_FAT32_OK);
    if (count_out) *count_out = count;
    return found;
}

/* ------------------------------------------------------------------ */
/* MBR / GPT helpers                                                   */
/* ------------------------------------------------------------------ */

static void put_mbr_entry(uint8_t *sector, int idx, uint8_t type, uint32_t start,
                          uint32_t count) {
    uint8_t *e = sector + 446 + idx * 16;
    memset(e, 0, 16);
    e[4] = type;
    wr32le(e + 8, start);
    wr32le(e + 12, count);
}

static void make_mbr_disk(sim_disk_t *d, uint32_t start, uint32_t count) {
    uint8_t *s = disk_sector(d, 0);
    memset(s, 0, d->block_size);
    put_mbr_entry(s, 0, 0x0C, start, count);
    s[510] = 0x55;
    s[511] = 0xAA;
}

static void write_guid(uint8_t *p, uint8_t seed) {
    for (int i = 0; i < 16; i++) p[i] = (uint8_t)(seed + i * 7);
}

static void make_gpt_disk(sim_disk_t *d, uint32_t start, uint32_t count) {
    uint32_t bs = d->block_size;
    uint64_t cap = d->capacity;
    uint8_t *mbr = disk_sector(d, 0);
    memset(mbr, 0, bs);
    put_mbr_entry(mbr, 0, 0xEE, 1, (uint32_t)(cap - 1));
    mbr[510] = 0x55;
    mbr[511] = 0xAA;

    uint8_t *h = disk_sector(d, 1);
    memset(h, 0, bs);
    wr64le(h, 0x5452415020494645ULL);
    wr32le(h + 8, 0x00010000U);
    wr32le(h + 12, 92);
    wr32le(h + 20, 0);
    wr64le(h + 24, 1);
    wr64le(h + 32, cap - 1);
    wr64le(h + 40, 34);
    wr64le(h + 48, cap - 34);
    write_guid(h + 56, 0x11);
    wr64le(h + 72, 2);
    wr32le(h + 80, 4);
    wr32le(h + 84, 128);

    uint8_t *ent = disk_sector(d, 2);
    memset(ent, 0, bs);
    write_guid(ent, 0x21);
    write_guid(ent + 16, 0x31);
    wr64le(ent + 32, start);
    wr64le(ent + 40, (uint64_t)start + count - 1ULL);
    const char *name = "fatpart";
    for (int i = 0; name[i] && i < 36; i++) {
        ent[56 + i * 2] = (uint8_t)name[i];
    }
    wr32le(h + 88, bh_partition_crc32(ent, 4 * 128));
    wr32le(h + 16, bh_partition_crc32(h, 92));

    uint8_t *bent = disk_sector(d, cap - 2);
    memcpy(bent, ent, 4 * 128);
    uint8_t *bh = disk_sector(d, cap - 1);
    memcpy(bh, h, 92);
    wr64le(bh + 24, cap - 1);
    wr64le(bh + 32, 1);
    wr32le(bh + 16, 0);
    wr32le(bh + 16, bh_partition_crc32(bh, 92));
}

/* ------------------------------------------------------------------ */
/* File-backed device for Python reference images                      */
/* ------------------------------------------------------------------ */

typedef struct {
    FILE *fp;
    uint32_t bs;
    uint64_t capacity;
    bool removed;
    uint64_t generation;
    uint64_t reads;
} file_ctx_t;

static bh_partition_status_t file_read(void *ctx, uint64_t lba, uint32_t count,
                                       void *buf) {
    file_ctx_t *f = (file_ctx_t *)ctx;
    if (f->removed) return BH_PARTITION_ERR_DEVICE_REMOVED;
    if (lba >= f->capacity || (uint64_t)count > f->capacity - lba) {
        return BH_PARTITION_ERR_OUT_OF_RANGE;
    }
    uint64_t off = lba * (uint64_t)f->bs;
    if (fseeko(f->fp, (off_t)off, SEEK_SET) != 0) return BH_PARTITION_ERR_IO;
    size_t bytes = (size_t)count * f->bs;
    if (fread(buf, 1, bytes, f->fp) != bytes) return BH_PARTITION_ERR_IO;
    f->reads++;
    return BH_PARTITION_OK;
}

static bh_partition_status_t file_write(void *ctx, uint64_t lba, uint32_t count,
                                        const void *buf) {
    (void)ctx; (void)lba; (void)count; (void)buf;
    return BH_PARTITION_ERR_READ_ONLY;
}

static bh_partition_status_t file_flush(void *ctx) {
    (void)ctx;
    return BH_PARTITION_OK;
}

static bh_block_device_t file_dev(file_ctx_t *fc) {
    bh_block_device_t dev;
    memset(&dev, 0, sizeof(dev));
    dev.block_size = fc->bs;
    dev.capacity_blocks = fc->capacity;
    dev.read_only = true;
    dev.generation = fc->generation;
    dev.removed = fc->removed;
    dev.read_blocks = file_read;
    dev.write_blocks = file_write;
    dev.flush = file_flush;
    dev.ctx = fc;
    return dev;
}

static uint8_t *read_whole_file(const char *path, size_t *out_len) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    if (fseeko(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
    off_t sz = ftello(fp);
    if (sz < 0) { fclose(fp); return NULL; }
    if (fseeko(fp, 0, SEEK_SET) != 0) { fclose(fp); return NULL; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 1U);
    if (!buf) { fclose(fp); return NULL; }
    if (sz > 0 && fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    *out_len = (size_t)sz;
    return buf;
}

static void verify_ref_file(bh_fat32_t *fs, const char *fat_path,
                            const char *dir, const char *ref_name) {
    char ref_path[1024];
    snprintf(ref_path, sizeof(ref_path), "%s/%s", dir, ref_name);
    size_t ref_len = 0;
    uint8_t *ref = read_whole_file(ref_path, &ref_len);
    CHECK(ref != NULL);
    bh_fat32_file_t *f = NULL;
    CHECK(bh_fat32_open(fs, fat_path, &f) == BH_FAT32_OK);
    bh_fat32_file_info_t info;
    CHECK(bh_fat32_file_query(fs, f, &info) == BH_FAT32_OK);
    CHECK(info.size == (uint64_t)ref_len);
    uint8_t *got = (uint8_t *)malloc(ref_len ? ref_len : 1U);
    CHECK(got);
    size_t n = 0;
    CHECK(bh_fat32_read(fs, f, got, ref_len + 8U, &n) == BH_FAT32_OK);
    CHECK(n == ref_len);
    if (ref_len) CHECK(memcmp(got, ref, ref_len) == 0);
    CHECK(bh_fat32_close(fs, f) == BH_FAT32_OK);
    free(got);
    free(ref);
}

static void test_reference_images(const char *dir) {
    static const char *images[3] = {"fat32.img", "mbr_fat32.img", "gpt_fat32.img"};
    for (int idx = 0; idx < 3; idx++) {
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s", dir, images[idx]);
        FILE *fp = fopen(path, "rb");
        CHECK(fp != NULL);
        CHECK(fseeko(fp, 0, SEEK_END) == 0);
        off_t sz = ftello(fp);
        CHECK(sz > 0 && (sz % 512) == 0);
        file_ctx_t fc;
        memset(&fc, 0, sizeof(fc));
        fc.fp = fp;
        fc.bs = 512;
        fc.capacity = (uint64_t)sz / 512ULL;
        fc.generation = 1;
        bh_block_device_t dev = file_dev(&fc);
        bh_volume_t vol;
        if (idx == 0) {
            CHECK(bh_volume_init(&vol, &dev, 0, fc.capacity, true) == BH_PARTITION_OK);
        } else {
            bh_partition_t entries[8];
            bh_partition_table_t table;
            memset(&table, 0, sizeof(table));
            table.entries = entries;
            table.capacity = 8;
            table.total_sectors = fc.capacity;
            bh_partition_status_t pst = (idx == 1)
                ? bh_partition_discover_mbr(&dev, &table, false)
                : bh_partition_discover_gpt(&dev, &table);
            if (pst != BH_PARTITION_OK) {
                fprintf(stderr, "reference image %s partition discovery failed: %d\n",
                        images[idx], (int)pst);
            }
            CHECK(pst == BH_PARTITION_OK);
            CHECK(table.count >= 1);
            CHECK(bh_volume_from_partition(&vol, &dev, &table.entries[0], true) ==
                  BH_PARTITION_OK);
        }
        uint8_t sbuf[512];
        bh_fat32_t fs;
        CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) == BH_FAT32_OK);
        verify_ref_file(&fs, "/REF.TXT", dir, "ref_readme.txt");
        verify_ref_file(&fs, "/DATA.BIN", dir, "ref_data.bin");
        verify_ref_file(&fs, "/donn\xc3\xa9" "es-\xcf\x80.txt", dir, "ref_unicode.txt");
        verify_ref_file(&fs, "/SUB/INNER.TXT", dir, "ref_inner.txt");
        bh_fat32_unmount(&fs);
        fclose(fp);
    }
}

/* ------------------------------------------------------------------ */
/* Tests                                                               */
/* ------------------------------------------------------------------ */

static void test_mount_and_volume_info(fixture_t *fx) {
    test_section("mount and volume info");
    bh_block_device_t dev;
    bh_volume_t vol;
    uint8_t sbuf[512];
    bh_fat32_t fs;
    mount_main(fx, &vol, &dev, sbuf, &fs);
    bh_fat32_volume_info_t info;
    CHECK(bh_fat32_get_volume_info(&fs, &info) == BH_FAT32_OK);
    CHECK(info.bytes_per_sector == 512U);
    CHECK(info.sectors_per_cluster == 1U);
    CHECK(info.cluster_bytes == 512U);
    CHECK(info.reserved_sectors == BASE_RESERVED);
    CHECK(info.fat_count == BASE_FATS);
    CHECK(info.fat_size_sectors == BASE_FAT_SIZE);
    CHECK(info.active_fat == 0U);
    CHECK(info.cluster_count == BASE_CLUSTERS);
    CHECK(info.root_cluster == 2U);
    CHECK(info.total_sectors == BASE_TOTAL);
    CHECK(info.data_start_sector == BASE_RESERVED + BASE_FATS * BASE_FAT_SIZE);
    CHECK(info.fsinfo_present);
    CHECK(strcmp(info.volume_label, "BHATEST") == 0);
    CHECK(fs.sectors_read > 0U);
    bh_fat32_unmount(&fs);
}

static void test_paths_and_stat(fixture_t *fx) {
    test_section("paths, lookup and stat");
    bh_block_device_t dev;
    bh_volume_t vol;
    uint8_t sbuf[512];
    bh_fat32_t fs;
    mount_main(fx, &vol, &dev, sbuf, &fs);

    bh_fat32_entry_t e;
    CHECK(bh_fat32_stat(&fs, "/", &e) == BH_FAT32_OK);
    CHECK(e.is_dir && e.first_cluster == 2U);
    CHECK(bh_fat32_stat(&fs, "/README.TXT", &e) == BH_FAT32_OK);
    CHECK(!e.is_dir && e.size == strlen(README_TEXT));
    CHECK(bh_fat32_stat(&fs, "/readme.txt", &e) == BH_FAT32_OK);
    CHECK(!e.is_dir && e.size == strlen(README_TEXT));
    CHECK(bh_fat32_stat(&fs, "/SUBDIR/NESTED.TXT", &e) == BH_FAT32_OK);
    CHECK(bh_fat32_stat(&fs, "/subdir/nested.txt", &e) == BH_FAT32_OK);
    CHECK(bh_fat32_stat(&fs, "/SUBDIR/DEEPDIR/DEEP.TXT", &e) == BH_FAT32_OK);
    CHECK(bh_fat32_stat(&fs, "/does-not-exist", &e) == BH_FAT32_ERR_NOT_FOUND);
    CHECK(bh_fat32_stat(&fs, "/README.TXT/child", &e) == BH_FAT32_ERR_NOT_DIR);
    CHECK(bh_fat32_stat(&fs, "", &e) == BH_FAT32_ERR_BAD_NAME);
    CHECK(bh_fat32_stat(&fs, "//README.TXT", &e) == BH_FAT32_ERR_BAD_NAME);
    CHECK(bh_fat32_stat(&fs, "/README.TXT/", &e) == BH_FAT32_ERR_BAD_NAME);
    CHECK(bh_fat32_stat(&fs, "/../README.TXT", &e) == BH_FAT32_ERR_BAD_NAME);
    CHECK(bh_fat32_stat(&fs, "/./README.TXT", &e) == BH_FAT32_ERR_BAD_NAME);
    CHECK(bh_fat32_stat(&fs, "\\README.TXT", &e) == BH_FAT32_ERR_BAD_NAME);
    CHECK(bh_fat32_stat(&fs, "/a/b/c/d/e/f/g/h/i/j/k/l/m/n/o/p/q", &e) ==
          BH_FAT32_ERR_LIMIT_EXCEEDED);
    /* Long filename and short alias both resolve. */
    CHECK(bh_fat32_stat(&fs,
          "/This is a long filename with spaces and uppercase.TXT", &e) == BH_FAT32_OK);
    CHECK(bh_fat32_stat(&fs, "/caf\xc3\xa9-\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e.txt",
                        &e) == BH_FAT32_OK);
    CHECK(bh_fat32_stat(&fs, "/rocket-\xF0\x9F\x9A\x80.bin", &e) == BH_FAT32_OK);
    /* Entries with a valid LFN are exposed by their long name; the 8.3 alias is
     * not matched in that case. Malformed LFN falls back to the 8.3 name. */
    CHECK(bh_fat32_stat(&fs, "/THISIS~1.TXT", &e) == BH_FAT32_ERR_NOT_FOUND);
    CHECK(bh_fat32_stat(&fs, "/CAFE_1~1.TXT", &e) == BH_FAT32_ERR_NOT_FOUND);
    /* Overlong component. */
    char longname[300];
    memset(longname, 'A', 280);
    longname[279] = '\0';
    CHECK(bh_fat32_stat(&fs, longname, &e) == BH_FAT32_ERR_LIMIT_EXCEEDED);
    bh_fat32_unmount(&fs);
}

static void test_file_reads(fixture_t *fx) {
    test_section("file reads, seek, partial and boundary reads");
    bh_block_device_t dev;
    bh_volume_t vol;
    uint8_t sbuf[512];
    bh_fat32_t fs;
    mount_main(fx, &vol, &dev, sbuf, &fs);

    check_file_bytes(&fs, "/README.TXT", (const uint8_t *)README_TEXT, strlen(README_TEXT));
    check_file_bytes(&fs, "/This is a long filename with spaces and uppercase.TXT",
                     (const uint8_t *)LFN_TEXT, strlen(LFN_TEXT));
    check_file_bytes(&fs, "/caf\xc3\xa9-\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e.txt",
                     (const uint8_t *)UNI_TEXT, strlen(UNI_TEXT));
    check_file_bytes(&fs, "/rocket-\xF0\x9F\x9A\x80.bin",
                     (const uint8_t *)EMOJI_TEXT, strlen(EMOJI_TEXT));
    check_file_bytes(&fs, "/SUBDIR/NESTED.TXT",
                     (const uint8_t *)NESTED_TEXT, strlen(NESTED_TEXT));
    check_file_bytes(&fs, "/SUBDIR/DEEPDIR/DEEP.TXT",
                     (const uint8_t *)DEEP_TEXT, strlen(DEEP_TEXT));

    /* Empty file. */
    {
        bh_fat32_file_t *f = NULL;
        CHECK(bh_fat32_open(&fs, "/EMPTY.TXT", &f) == BH_FAT32_OK);
        bh_fat32_file_info_t info;
        CHECK(bh_fat32_file_query(&fs, f, &info) == BH_FAT32_OK);
        CHECK(info.size == 0U);
        uint8_t b[4];
        size_t got = 99;
        CHECK(bh_fat32_read(&fs, f, b, sizeof(b), &got) == BH_FAT32_OK);
        CHECK(got == 0U);
        CHECK(bh_fat32_seek(&fs, f, 1U) == BH_FAT32_ERR_OUT_OF_RANGE);
        CHECK(bh_fat32_seek(&fs, f, 0U) == BH_FAT32_OK);
        uint64_t pos = 5;
        CHECK(bh_fat32_tell(&fs, f, &pos) == BH_FAT32_OK);
        CHECK(pos == 0U);
        CHECK(bh_fat32_close(&fs, f) == BH_FAT32_OK);
    }

    check_pattern_file(&fs, "/MULTI.BIN", 3U, 3U * 512U + 123U);
    check_pattern_file(&fs, "/FRAG.BIN", 5U, 5U * 512U + 77U);

    /* Boundary and random-access reads on MULTI.BIN. */
    {
        const uint32_t size = 3U * 512U + 123U;
        bh_fat32_file_t *f = NULL;
        CHECK(bh_fat32_open(&fs, "/MULTI.BIN", &f) == BH_FAT32_OK);
        static const uint32_t offsets[] = {0U, 1U, 510U, 511U, 512U, 513U, 1023U,
                                           1024U, 1535U, size - 1U, size};
        static const uint32_t lens[] = {1U, 7U, 2U, 3U, 1U, 512U, 2U, 1000U, 64U, 1U, 5U};
        for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
            uint8_t buf[2048];
            size_t got = 0;
            CHECK(bh_fat32_read_at(&fs, f, offsets[i], buf, lens[i], &got) ==
                  BH_FAT32_OK);
            uint32_t expect_len = 0;
            if (offsets[i] < size) {
                uint32_t avail = size - offsets[i];
                expect_len = (lens[i] < avail) ? lens[i] : avail;
            }
            CHECK(got == expect_len);
            for (uint32_t k = 0; k < expect_len; k++) {
                CHECK(buf[k] == pattern_byte(3U, (uint64_t)offsets[i] + k));
            }
        }
        /* read_at does not move the sequential position. */
        uint64_t pos = 0;
        CHECK(bh_fat32_seek(&fs, f, 777U) == BH_FAT32_OK);
        CHECK(bh_fat32_tell(&fs, f, &pos) == BH_FAT32_OK);
        CHECK(pos == 777U);
        uint8_t tmp[10];
        size_t got = 0;
        CHECK(bh_fat32_read(&fs, f, tmp, 10U, &got) == BH_FAT32_OK);
        CHECK(got == 10U);
        for (uint32_t k = 0; k < 10U; k++) {
            CHECK(tmp[k] == pattern_byte(3U, 777U + k));
        }
        CHECK(bh_fat32_tell(&fs, f, &pos) == BH_FAT32_OK);
        CHECK(pos == 787U);
        /* Sequential read crossing cluster boundary. */
        CHECK(bh_fat32_seek(&fs, f, 500U) == BH_FAT32_OK);
        uint8_t cross[100];
        CHECK(bh_fat32_read(&fs, f, cross, sizeof(cross), &got) == BH_FAT32_OK);
        CHECK(got == 100U);
        for (uint32_t k = 0; k < 100U; k++) {
            CHECK(cross[k] == pattern_byte(3U, 500U + k));
        }
        CHECK(bh_fat32_close(&fs, f) == BH_FAT32_OK);
    }

    /* Open errors. */
    {
        bh_fat32_file_t *f = NULL;
        CHECK(bh_fat32_open(&fs, "/SUBDIR", &f) == BH_FAT32_ERR_IS_DIR);
        CHECK(bh_fat32_open(&fs, "/missing", &f) == BH_FAT32_ERR_NOT_FOUND);
        bh_fat32_dir_t *d = NULL;
        CHECK(bh_fat32_opendir(&fs, "/README.TXT", &d) == BH_FAT32_ERR_NOT_DIR);
    }
    bh_fat32_unmount(&fs);
}

static void test_directory_enumeration(fixture_t *fx) {
    test_section("directory enumeration and handle limits");
    bh_block_device_t dev;
    bh_volume_t vol;
    uint8_t sbuf[512];
    bh_fat32_t fs;
    mount_main(fx, &vol, &dev, sbuf, &fs);

    uint32_t count = 0;
    CHECK(dir_has_name(&fs, "/", "README.TXT", &count));
    CHECK(count == 11U); /* includes BENCH.BIN and BADLF */
    CHECK(dir_has_name(&fs, "/", "SUBDIR", NULL));
    CHECK(dir_has_name(&fs, "/", "BADLF", NULL));
    CHECK(dir_has_name(&fs, "/", "This is a long filename with spaces and uppercase.TXT", NULL));
    CHECK(dir_has_name(&fs, "/", "caf\xc3\xa9-\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e.txt", NULL));
    CHECK(!dir_has_name(&fs, "/", "NOTTHERE.TXT", NULL));
    CHECK(dir_has_name(&fs, "/SUBDIR", "NESTED.TXT", &count));
    CHECK(count == 2U);
    CHECK(dir_has_name(&fs, "/SUBDIR/DEEPDIR", "DEEP.TXT", &count));
    CHECK(count == 1U);

    /* Malformed LFN entries fall back to the short name. */
    CHECK(dir_has_name(&fs, "/BADLF", "BADCHK.TXT", &count));
    CHECK(count == 3U);
    bh_fat32_entry_t e;
    CHECK(bh_fat32_stat(&fs, "/BADLF/Bad Checksum Name.txt", &e) ==
          BH_FAT32_ERR_NOT_FOUND);
    CHECK(bh_fat32_stat(&fs, "/BADLF/BADCHK.TXT", &e) == BH_FAT32_OK);
    CHECK(bh_fat32_stat(&fs, "/BADLF/BADSEQ.TXT", &e) == BH_FAT32_OK);
    CHECK(bh_fat32_stat(&fs, "/BADLF/BADUTF.TXT", &e) == BH_FAT32_OK);
    check_file_bytes(&fs, "/BADLF/BADCHK.TXT",
                     (const uint8_t *)BADCHK_TEXT, strlen(BADCHK_TEXT));
    check_file_bytes(&fs, "/BADLF/BADSEQ.TXT",
                     (const uint8_t *)BADSEQ_TEXT, strlen(BADSEQ_TEXT));
    check_file_bytes(&fs, "/BADLF/BADUTF.TXT",
                     (const uint8_t *)BADUTF_TEXT, strlen(BADUTF_TEXT));

    /* Multiple open files within configurable limit. */
    bh_fat32_file_t *files[BH_FAT32_MAX_OPEN_FILES];
    for (uint32_t i = 0; i < BH_FAT32_MAX_OPEN_FILES; i++) {
        CHECK(bh_fat32_open(&fs, "/README.TXT", &files[i]) == BH_FAT32_OK);
    }
    bh_fat32_file_t *extra = NULL;
    CHECK(bh_fat32_open(&fs, "/README.TXT", &extra) == BH_FAT32_ERR_LIMIT_EXCEEDED);
    for (uint32_t i = 0; i < BH_FAT32_MAX_OPEN_FILES; i++) {
        uint8_t b[8];
        size_t got = 0;
        CHECK(bh_fat32_read(&fs, files[i], b, sizeof(b), &got) == BH_FAT32_OK);
        CHECK(got == sizeof(b));
        CHECK(memcmp(b, README_TEXT, sizeof(b)) == 0);
        CHECK(bh_fat32_close(&fs, files[i]) == BH_FAT32_OK);
    }
    /* Closing twice or using a closed handle fails. */
    CHECK(bh_fat32_close(&fs, files[0]) == BH_FAT32_ERR_INVALID_ARGUMENT);

    bh_fat32_dir_t *dirs[BH_FAT32_MAX_OPEN_DIRS];
    for (uint32_t i = 0; i < BH_FAT32_MAX_OPEN_DIRS; i++) {
        CHECK(bh_fat32_opendir(&fs, "/SUBDIR", &dirs[i]) == BH_FAT32_OK);
    }
    bh_fat32_dir_t *extra_dir = NULL;
    CHECK(bh_fat32_opendir(&fs, "/SUBDIR", &extra_dir) ==
          BH_FAT32_ERR_LIMIT_EXCEEDED);
    for (uint32_t i = 0; i < BH_FAT32_MAX_OPEN_DIRS; i++) {
        bh_fat32_entry_t de;
        CHECK(bh_fat32_readdir(&fs, dirs[i], &de) == BH_FAT32_OK);
        CHECK(bh_fat32_closedir(&fs, dirs[i]) == BH_FAT32_OK);
    }
    bh_fat32_unmount(&fs);
}

static void test_partition_and_sector_variants(fixture_t *fx) {
    test_section("MBR/GPT partition integration and 4096-byte sectors");

    /* Direct superfloppy on a writable device but read-only engine: no writes. */
    {
        sim_disk_t d = sim_clone(&fx->disk);
        bh_block_device_t dev = sim_dev(&d);
        dev.read_only = false;
        bh_volume_t vol;
        uint8_t sbuf[512];
        bh_fat32_t fs;
        CHECK(bh_volume_init(&vol, &dev, 0, BASE_TOTAL, false) == BH_PARTITION_OK);
        d.write_calls = 0;
        CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) == BH_FAT32_OK);
        check_file_bytes(&fs, "/README.TXT",
                         (const uint8_t *)README_TEXT, strlen(README_TEXT));
        uint32_t count = 0;
        CHECK(dir_has_name(&fs, "/", "SUBDIR", &count));
        CHECK(d.write_calls == 0U);
        bh_fat32_unmount(&fs);
        sim_free(&d);
    }

    /* MBR partition. */
    {
        const uint32_t start = 2048U;
        const uint32_t extra = 128U;
        fixture_t mfx;
        memset(&mfx, 0, sizeof(mfx));
        build_main_fixture(&mfx, 512, 1, BASE_FAT_SIZE, BASE_CLUSTERS,
                           start, extra, 0, 0x3, true, true);
        sim_disk_t d = mfx.disk;
        make_mbr_disk(&d, start, BASE_TOTAL);
        bh_block_device_t dev = sim_dev(&d);
        bh_partition_t entries[8];
        bh_partition_table_t table;
        memset(&table, 0, sizeof(table));
        table.entries = entries;
        table.capacity = 8;
        table.total_sectors = d.capacity;
        CHECK(bh_partition_discover_mbr(&dev, &table, false) == BH_PARTITION_OK);
        CHECK(table.count == 1U);
        bh_volume_t vol;
        CHECK(bh_volume_from_partition(&vol, &dev, &table.entries[0], true) ==
              BH_PARTITION_OK);
        uint8_t sbuf[512];
        bh_fat32_t fs;
        d.any_read = false;
        d.min_lba_read = 0;
        d.max_lba_read = 0;
        CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) == BH_FAT32_OK);
        check_pattern_file(&fs, "/FRAG.BIN", 5U, 5U * 512U + 77U);
        uint32_t count = 0;
        CHECK(dir_has_name(&fs, "/", "README.TXT", &count));
        CHECK(d.any_read);
        CHECK(d.min_lba_read >= start);
        CHECK(d.max_lba_read < (uint64_t)start + BASE_TOTAL);
        CHECK(d.write_calls == 0U);
        bh_fat32_unmount(&fs);
        sim_free(&d);
    }

    /* GPT partition. */
    {
        const uint32_t start = 2048U;
        const uint32_t extra = 128U;
        fixture_t gfx;
        memset(&gfx, 0, sizeof(gfx));
        build_main_fixture(&gfx, 512, 1, BASE_FAT_SIZE, BASE_CLUSTERS,
                           start, extra, 0, 0x3, true, true);
        sim_disk_t d = gfx.disk;
        make_gpt_disk(&d, start, BASE_TOTAL);
        bh_block_device_t dev = sim_dev(&d);
        bh_partition_t entries[8];
        bh_partition_table_t table;
        memset(&table, 0, sizeof(table));
        table.entries = entries;
        table.capacity = 8;
        CHECK(bh_partition_discover_gpt(&dev, &table) == BH_PARTITION_OK);
        CHECK(table.count == 1U);
        bh_volume_t vol;
        CHECK(bh_volume_from_partition(&vol, &dev, &table.entries[0], true) ==
              BH_PARTITION_OK);
        uint8_t sbuf[512];
        bh_fat32_t fs;
        d.any_read = false;
        d.min_lba_read = 0;
        d.max_lba_read = 0;
        CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) == BH_FAT32_OK);
        check_file_bytes(&fs, "/SUBDIR/NESTED.TXT",
                         (const uint8_t *)NESTED_TEXT, strlen(NESTED_TEXT));
        CHECK(d.any_read);
        CHECK(d.min_lba_read >= start);
        CHECK(d.max_lba_read < (uint64_t)start + BASE_TOTAL);
        bh_fat32_unmount(&fs);
        sim_free(&d);
    }

    /* 4096-byte logical sectors. */
    {
        fixture_t fx4k;
        memset(&fx4k, 0, sizeof(fx4k));
        build_main_fixture(&fx4k, 4096, 1, 64, 65525, 0, 0, 0, 0x3,
                           false, false);
        bh_block_device_t dev = sim_dev(&fx4k.disk);
        bh_volume_t vol;
        CHECK(bh_volume_init(&vol, &dev, 0, fx4k.mk.total_sectors, true) ==
              BH_PARTITION_OK);
        uint8_t *sbuf = (uint8_t *)malloc(4096);
        CHECK(sbuf);
        bh_fat32_t fs;
        CHECK(bh_fat32_mount(&fs, &vol, sbuf, 4096) == BH_FAT32_OK);
        bh_fat32_volume_info_t info;
        CHECK(bh_fat32_get_volume_info(&fs, &info) == BH_FAT32_OK);
        CHECK(info.bytes_per_sector == 4096U);
        CHECK(info.cluster_bytes == 4096U);
        CHECK(info.cluster_count == 65525U);
        check_file_bytes(&fs, "/README.TXT",
                         (const uint8_t *)README_TEXT, strlen(README_TEXT));
        /* A 512-byte buffer is rejected. */
        bh_fat32_t small_fs;
        CHECK(bh_fat32_mount(&small_fs, &vol, sbuf, 512) ==
              BH_FAT32_ERR_LIMIT_EXCEEDED);
        bh_fat32_unmount(&fs);
        free(sbuf);
        sim_free(&fx4k.disk);
    }

    /* Active FAT selection with mirroring disabled (active FAT = 1). */
    {
        fixture_t afx;
        memset(&afx, 0, sizeof(afx));
        build_main_fixture(&afx, 512, 1, BASE_FAT_SIZE, BASE_CLUSTERS,
                           0, 0, 0x0081U, 0x2U, false, true);
        bh_block_device_t dev = sim_dev(&afx.disk);
        bh_volume_t vol;
        uint8_t sbuf[512];
        bh_fat32_t fs;
        CHECK(bh_volume_init(&vol, &dev, 0, BASE_TOTAL, true) == BH_PARTITION_OK);
        CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) == BH_FAT32_OK);
        bh_fat32_volume_info_t info;
        CHECK(bh_fat32_get_volume_info(&fs, &info) == BH_FAT32_OK);
        CHECK(info.active_fat == 1U);
        CHECK(info.fsinfo_present);
        check_pattern_file(&fs, "/FRAG.BIN", 5U, 5U * 512U + 77U);
        bh_fat32_unmount(&fs);
        sim_free(&afx.disk);
    }
}

typedef struct {
    uint32_t offset;
    uint32_t width;
    uint32_t value;
    bh_fat32_status_t expect;
} boot_mutation_t;

static void apply_mutation(uint8_t *sec, uint32_t offset, uint32_t width, uint32_t value) {
    if (width == 1U) sec[offset] = (uint8_t)value;
    else if (width == 2U) wr16(sec + offset, (uint16_t)value);
    else wr32le(sec + offset, value);
}

static void test_malformed_boot_sectors(fixture_t *fx) {
    test_section("malformed boot and BPB metadata");
    static const boot_mutation_t muts[] = {
        {510U, 1U, 0x00U, BH_FAT32_ERR_BAD_BPB},             /* bad signature */
        {511U, 1U, 0x00U, BH_FAT32_ERR_BAD_BPB},
        {11U, 2U, 1024U, BH_FAT32_ERR_UNSUPPORTED},          /* bad bps */
        {11U, 2U, 256U, BH_FAT32_ERR_UNSUPPORTED},
        {13U, 1U, 0U, BH_FAT32_ERR_BAD_BPB},                 /* spc */
        {13U, 1U, 3U, BH_FAT32_ERR_BAD_BPB},
        {13U, 1U, 129U, BH_FAT32_ERR_BAD_BPB},
        {14U, 2U, 0U, BH_FAT32_ERR_BAD_BPB},                 /* reserved */
        {16U, 1U, 0U, BH_FAT32_ERR_BAD_BPB},                 /* fat count */
        {16U, 1U, 3U, BH_FAT32_ERR_BAD_BPB},
        {17U, 2U, 512U, BH_FAT32_ERR_UNSUPPORTED},           /* root entries */
        {19U, 2U, 1U, BH_FAT32_ERR_BAD_BPB},                 /* total16 */
        {21U, 1U, 0xF0U, BH_FAT32_ERR_BAD_BPB},              /* media mismatch */
        {22U, 2U, 1U, BH_FAT32_ERR_UNSUPPORTED},             /* fat16 */
        {32U, 4U, 0U, BH_FAT32_ERR_BAD_BPB},                 /* total32 */
        {36U, 4U, 0U, BH_FAT32_ERR_BAD_BPB},                 /* fat32 */
        {36U, 4U, 1U, BH_FAT32_ERR_BAD_BPB},                 /* fat too small */
        {36U, 4U, 0xFFFFFFFFU, BH_FAT32_ERR_BAD_BPB},        /* fat overflow */
        {40U, 2U, 0x0082U, BH_FAT32_ERR_BAD_BPB},            /* active fat >= n */
        {42U, 2U, 1U, BH_FAT32_ERR_UNSUPPORTED},             /* version */
        {44U, 4U, 1U, BH_FAT32_ERR_BAD_BPB},                 /* root cluster */
        {44U, 4U, BASE_CLUSTERS + 2U, BH_FAT32_ERR_BAD_BPB},
        {44U, 4U, 0xFFFFFFFFU, BH_FAT32_ERR_BAD_BPB},
        {48U, 2U, BASE_RESERVED, BH_FAT32_ERR_BAD_BPB},      /* fsinfo >= reserved */
        {48U, 2U, 0xFFFFU, BH_FAT32_ERR_BAD_BPB},
        {32U, 4U, 0U - 1U, BH_FAT32_ERR_BAD_BPB},            /* huge total */
        {32U, 4U, BASE_RESERVED + BASE_FATS * BASE_FAT_SIZE + 100U,
         BH_FAT32_ERR_UNSUPPORTED}, /* too few clusters */
    };
    for (size_t i = 0; i < sizeof(muts) / sizeof(muts[0]); i++) {
        sim_disk_t d = sim_clone(&fx->disk);
        uint8_t *boot = disk_sector(&d, 0);
        apply_mutation(boot, muts[i].offset, muts[i].width, muts[i].value);
        bh_block_device_t dev = sim_dev(&d);
        bh_volume_t vol;
        CHECK(bh_volume_init(&vol, &dev, 0, BASE_TOTAL, true) == BH_PARTITION_OK);
        uint8_t sbuf[512];
        bh_fat32_t fs;
        bh_fat32_status_t st = bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf));
        if (st != muts[i].expect) {
            fprintf(stderr, "mutation %zu off=%u got=%d expect=%d\n",
                    i, muts[i].offset, (int)st, (int)muts[i].expect);
        }
        CHECK(st == muts[i].expect);
        sim_free(&d);
    }

    /* Geometry beyond the bounded volume. */
    {
        sim_disk_t d = sim_clone(&fx->disk);
        bh_block_device_t dev = sim_dev(&d);
        bh_volume_t vol;
        CHECK(bh_volume_init(&vol, &dev, 0, BASE_TOTAL - 1U, true) ==
              BH_PARTITION_OK);
        uint8_t sbuf[512];
        bh_fat32_t fs;
        CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) ==
              BH_FAT32_ERR_OUT_OF_RANGE);
        sim_free(&d);
    }
    /* Volume count exceeding parent capacity is rejected by the volume layer. */
    {
        sim_disk_t d = sim_clone(&fx->disk);
        bh_block_device_t dev = sim_dev(&d);
        bh_volume_t vol;
        CHECK(bh_volume_init(&vol, &dev, 0, BASE_TOTAL + 10U, true) ==
              BH_PARTITION_ERR_OUT_OF_RANGE);
        sim_free(&d);
    }
    /* Invalid FSInfo signatures are treated as absent, not a mount failure. */
    {
        sim_disk_t d = sim_clone(&fx->disk);
        uint8_t *info = disk_sector(&d, 1);
        memset(info, 0, 512);
        bh_block_device_t dev = sim_dev(&d);
        bh_volume_t vol;
        uint8_t sbuf[512];
        bh_fat32_t fs;
        CHECK(bh_volume_init(&vol, &dev, 0, BASE_TOTAL, true) == BH_PARTITION_OK);
        CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) == BH_FAT32_OK);
        bh_fat32_volume_info_t vi;
        CHECK(bh_fat32_get_volume_info(&fs, &vi) == BH_FAT32_OK);
        CHECK(!vi.fsinfo_present);
        check_file_bytes(&fs, "/README.TXT",
                         (const uint8_t *)README_TEXT, strlen(README_TEXT));
        bh_fat32_unmount(&fs);
        sim_free(&d);
    }
}

static void test_fat_corruption(fixture_t *fx, const layout_t *L) {
    test_section("invalid FAT entries, truncated and cyclic chains");
    static const uint32_t frag_values[] = {
        0U, 1U, 0x0FFFFFF0U, 0x0FFFFFF6U, 0x0FFFFFF7U, BASE_CLUSTERS + 100U
    };
    static const bh_fat32_status_t frag_expect[] = {
        BH_FAT32_ERR_BAD_CHAIN,
        BH_FAT32_ERR_BAD_CLUSTER,
        BH_FAT32_ERR_BAD_CLUSTER,
        BH_FAT32_ERR_BAD_CLUSTER,
        BH_FAT32_ERR_BAD_CLUSTER,
        BH_FAT32_ERR_BAD_CLUSTER
    };
    for (size_t i = 0; i < sizeof(frag_values) / sizeof(frag_values[0]); i++) {
        sim_disk_t d = sim_clone(&fx->disk);
        mutate_fat(&d, L, fx->frag_chain[0], frag_values[i]);
        bh_block_device_t dev = sim_dev(&d);
        bh_volume_t vol;
        uint8_t sbuf[512];
        bh_fat32_t fs;
        CHECK(bh_volume_init(&vol, &dev, 0, BASE_TOTAL, true) == BH_PARTITION_OK);
        CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) == BH_FAT32_OK);
        bh_fat32_file_t *f = NULL;
        bh_fat32_status_t st = bh_fat32_open(&fs, "/FRAG.BIN", &f);
        if (st != frag_expect[i]) {
            fprintf(stderr, "frag mutation %zu got=%d expect=%d\n",
                    i, (int)st, (int)frag_expect[i]);
        }
        CHECK(st == frag_expect[i]);
        bh_fat32_unmount(&fs);
        sim_free(&d);
    }

    /* Truncated chain: next entry is EOC too early. */
    {
        sim_disk_t d = sim_clone(&fx->disk);
        mutate_fat(&d, L, fx->multi_chain[1], 0x0FFFFFFFU);
        bh_block_device_t dev = sim_dev(&d);
        bh_volume_t vol;
        uint8_t sbuf[512];
        bh_fat32_t fs;
        CHECK(bh_volume_init(&vol, &dev, 0, BASE_TOTAL, true) == BH_PARTITION_OK);
        CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) == BH_FAT32_OK);
        bh_fat32_file_t *f = NULL;
        CHECK(bh_fat32_open(&fs, "/MULTI.BIN", &f) == BH_FAT32_ERR_BAD_CHAIN);
        bh_fat32_unmount(&fs);
        sim_free(&d);
    }
    /* Excessively long chain (extra cluster after expected end). */
    {
        sim_disk_t d = sim_clone(&fx->disk);
        mutate_fat(&d, L, fx->multi_chain[3], 2U);
        bh_block_device_t dev = sim_dev(&d);
        bh_volume_t vol;
        uint8_t sbuf[512];
        bh_fat32_t fs;
        CHECK(bh_volume_init(&vol, &dev, 0, BASE_TOTAL, true) == BH_PARTITION_OK);
        CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) == BH_FAT32_OK);
        bh_fat32_file_t *f = NULL;
        CHECK(bh_fat32_open(&fs, "/MULTI.BIN", &f) == BH_FAT32_ERR_BAD_CHAIN);
        bh_fat32_unmount(&fs);
        sim_free(&d);
    }
    /* Cyclic chain: last cluster points back to first. */
    {
        sim_disk_t d = sim_clone(&fx->disk);
        mutate_fat(&d, L, fx->cycle_chain[3], fx->cycle_chain[0]);
        bh_block_device_t dev = sim_dev(&d);
        bh_volume_t vol;
        uint8_t sbuf[512];
        bh_fat32_t fs;
        CHECK(bh_volume_init(&vol, &dev, 0, BASE_TOTAL, true) == BH_PARTITION_OK);
        CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) == BH_FAT32_OK);
        bh_fat32_file_t *f = NULL;
        CHECK(bh_fat32_open(&fs, "/CYCLE.BIN", &f) == BH_FAT32_ERR_CYCLE);
        bh_fat32_unmount(&fs);
        sim_free(&d);
    }
    /* Bad cluster in root directory chain. */
    {
        sim_disk_t d = sim_clone(&fx->disk);
        /* Root chain is 2->3->4->5; mark first link as bad cluster. */
        mutate_fat(&d, L, 2U, 0x0FFFFFF7U);
        bh_block_device_t dev = sim_dev(&d);
        bh_volume_t vol;
        uint8_t sbuf[512];
        bh_fat32_t fs;
        CHECK(bh_volume_init(&vol, &dev, 0, BASE_TOTAL, true) == BH_PARTITION_OK);
        CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) == BH_FAT32_OK);
        /* Root entries fit mostly in cluster 2; scan until the bad link or end.
         * Either way no out-of-bounds access and no crash occurs. */
        bh_fat32_dir_t *dir = NULL;
        bh_fat32_status_t st = bh_fat32_opendir(&fs, "/", &dir);
        CHECK(st == BH_FAT32_OK);
        for (;;) {
            bh_fat32_entry_t e;
            st = bh_fat32_readdir(&fs, dir, &e);
            if (st == BH_FAT32_END_OF_DIR || st != BH_FAT32_OK) break;
        }
        CHECK(st == BH_FAT32_END_OF_DIR || st == BH_FAT32_ERR_BAD_CLUSTER);
        if (st == BH_FAT32_OK) CHECK(bh_fat32_closedir(&fs, dir) == BH_FAT32_OK);
        bh_fat32_unmount(&fs);
        sim_free(&d);
    }
}

static void test_io_failures_and_removal(fixture_t *fx) {
    test_section("backend failures, device removal and stale handles");
    /* Backend read failure. */
    {
        sim_disk_t d = sim_clone(&fx->disk);
        bh_block_device_t dev = sim_dev(&d);
        bh_volume_t vol;
        uint8_t sbuf[512];
        bh_fat32_t fs;
        CHECK(bh_volume_init(&vol, &dev, 0, BASE_TOTAL, true) == BH_PARTITION_OK);
        CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) == BH_FAT32_OK);
        bh_fat32_file_t *f = NULL;
        CHECK(bh_fat32_open(&fs, "/MULTI.BIN", &f) == BH_FAT32_OK);
        d.fail_read = 1;
        uint8_t b[64];
        size_t got = 0;
        CHECK(bh_fat32_read(&fs, f, b, sizeof(b), &got) == BH_FAT32_ERR_IO);
        /* Directory enumeration also reports the backend failure. */
        bh_fat32_dir_t *dir = NULL;
        bh_fat32_entry_t e;
        bh_fat32_status_t st = bh_fat32_opendir(&fs, "/SUBDIR", &dir);
        if (st == BH_FAT32_OK) {
            st = bh_fat32_readdir(&fs, dir, &e);
        }
        CHECK(st == BH_FAT32_ERR_IO);
        d.fail_read = 0;
        CHECK(bh_fat32_close(&fs, f) == BH_FAT32_OK);
        bh_fat32_unmount(&fs);
        /* Mount fails cleanly on I/O error. */
        d.fail_read = 1;
        CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) == BH_FAT32_ERR_IO);
        d.fail_read = 0;
        sim_free(&d);
    }
    /* Device removal and generation change. */
    {
        sim_disk_t d = sim_clone(&fx->disk);
        bh_block_device_t dev = sim_dev(&d);
        bh_volume_t vol;
        uint8_t sbuf[512];
        bh_fat32_t fs;
        CHECK(bh_volume_init(&vol, &dev, 0, BASE_TOTAL, true) == BH_PARTITION_OK);
        CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) == BH_FAT32_OK);
        bh_fat32_file_t *f = NULL;
        CHECK(bh_fat32_open(&fs, "/MULTI.BIN", &f) == BH_FAT32_OK);
        d.removed = true;
        dev.removed = true;
        uint8_t b[32];
        size_t got = 0;
        CHECK(bh_fat32_read(&fs, f, b, sizeof(b), &got) ==
              BH_FAT32_ERR_DEVICE_REMOVED);
        bh_fat32_entry_t e;
        CHECK(bh_fat32_stat(&fs, "/README.TXT", &e) == BH_FAT32_ERR_DEVICE_REMOVED);
        bh_fat32_dir_t *dir = NULL;
        CHECK(bh_fat32_opendir(&fs, "/", &dir) == BH_FAT32_ERR_DEVICE_REMOVED);
        bh_fat32_volume_info_t vi;
        CHECK(bh_fat32_get_volume_info(&fs, &vi) == BH_FAT32_ERR_DEVICE_REMOVED);
        CHECK(bh_fat32_close(&fs, f) == BH_FAT32_OK);
        /* Re-inserted device with a new generation invalidates the old volume. */
        d.removed = false;
        dev.removed = false;
        d.generation = 2;
        dev.generation = 2;
        /* volume stores generation 1; parent now reports 2 -> stale */
        CHECK(!bh_volume_is_valid(&vol));
        bh_fat32_unmount(&fs);
        sim_free(&d);
    }
}

static void test_read_only_and_limits(fixture_t *fx) {
    test_section("read-only enforcement and buffer limits");
    sim_disk_t d = sim_clone(&fx->disk);
    bh_block_device_t dev = sim_dev(&d);
    bh_volume_t vol;
    CHECK(bh_volume_init(&vol, &dev, 0, BASE_TOTAL, false) == BH_PARTITION_OK);
    CHECK(!vol.read_only);
    uint8_t sbuf[512];
    bh_fat32_t fs;
    CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) == BH_FAT32_OK);
    d.write_calls = 0;
    check_file_bytes(&fs, "/README.TXT",
                     (const uint8_t *)README_TEXT, strlen(README_TEXT));
    bh_fat32_file_t *f = NULL;
    CHECK(bh_fat32_open(&fs, "/MULTI.BIN", &f) == BH_FAT32_OK);
    uint8_t buf[1024];
    size_t got = 0;
    CHECK(bh_fat32_read(&fs, f, buf, sizeof(buf), &got) == BH_FAT32_OK);
    CHECK(bh_fat32_close(&fs, f) == BH_FAT32_OK);
    CHECK(d.write_calls == 0U);
    /* Too-small sector buffer is rejected. */
    bh_fat32_t fs2;
    CHECK(bh_fat32_mount(&fs2, &vol, sbuf, 256) == BH_FAT32_ERR_LIMIT_EXCEEDED);
    bh_fat32_unmount(&fs);
    sim_free(&d);
}

static void test_random_operations(fixture_t *fx) {
    test_section("10,000 randomized file-read and lifecycle operations");
    bh_block_device_t dev;
    bh_volume_t vol;
    uint8_t sbuf[512];
    bh_fat32_t fs;
    mount_main(fx, &vol, &dev, sbuf, &fs);

    struct {
        const char *path;
        uint32_t size;
        const char *text;
        uint32_t seed;
    } files[] = {
        {"/README.TXT", (uint32_t)strlen(README_TEXT), README_TEXT, 0U},
        {"/EMPTY.TXT", 0U, "", 0U},
        {"/MULTI.BIN", 3U * 512U + 123U, NULL, 3U},
        {"/FRAG.BIN", 5U * 512U + 77U, NULL, 5U},
        {"/SUBDIR/NESTED.TXT", (uint32_t)strlen(NESTED_TEXT), NESTED_TEXT, 0U},
        {"/SUBDIR/DEEPDIR/DEEP.TXT", (uint32_t)strlen(DEEP_TEXT), DEEP_TEXT, 0U},
    };
    const size_t nfiles = sizeof(files) / sizeof(files[0]);
    uint64_t rng = 0x123456789ABCDEF0ULL;
    for (uint32_t iter = 0; iter < 10000U; iter++) {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        size_t fi = (size_t)(rng % (uint64_t)nfiles);
        uint64_t off = 0;
        if (files[fi].size > 0U) {
            off = rng % (uint64_t)(files[fi].size + 1U);
        }
        size_t len = (size_t)(rng % 700U);
        bh_fat32_file_t *f = NULL;
        CHECK(bh_fat32_open(&fs, files[fi].path, &f) == BH_FAT32_OK);
        if ((iter % 3U) == 0U) {
            CHECK(bh_fat32_seek(&fs, f, off) == BH_FAT32_OK);
        }
        uint8_t buf[700];
        size_t got = 0;
        bh_fat32_status_t st;
        if ((iter & 1U) != 0U) {
            st = bh_fat32_read_at(&fs, f, off, buf, len, &got);
        } else {
            if (files[fi].size > 0U) {
                CHECK(bh_fat32_seek(&fs, f, off) == BH_FAT32_OK);
            }
            st = bh_fat32_read(&fs, f, buf, len, &got);
        }
        CHECK(st == BH_FAT32_OK);
        uint32_t expect = 0U;
        if (off < files[fi].size) {
            uint32_t avail = files[fi].size - (uint32_t)off;
            expect = ((uint32_t)len < avail) ? (uint32_t)len : avail;
        }
        CHECK(got == expect);
        for (uint32_t k = 0; k < expect; k++) {
            uint8_t exp;
            if (files[fi].text) {
                exp = (uint8_t)files[fi].text[off + k];
            } else {
                exp = pattern_byte(files[fi].seed, off + k);
            }
            CHECK(buf[k] == exp);
        }
        CHECK(bh_fat32_close(&fs, f) == BH_FAT32_OK);
        if ((iter % 17U) == 0U) {
            bh_fat32_entry_t e;
            CHECK(bh_fat32_stat(&fs, "/no/such/file", &e) == BH_FAT32_ERR_NOT_FOUND);
        }
    }
    bh_fat32_unmount(&fs);
}

static void test_malformed_boot_fuzz(fixture_t *fx) {
    test_section("100,000 deterministic malformed boot metadata iterations");
    sim_disk_t d;
    sim_init(&d, 512, BASE_TOTAL);
    uint8_t template_sector[512];
    if (fx->disk.blocks[0]) {
        memcpy(template_sector, fx->disk.blocks[0], 512);
    } else {
        memset(template_sector, 0, 512);
    }
    bh_block_device_t dev = sim_dev(&d);
    bh_volume_t vol;
    CHECK(bh_volume_init(&vol, &dev, 0, BASE_TOTAL, true) == BH_PARTITION_OK);
    uint8_t sbuf[512];
    bh_fat32_t fs;
    uint32_t accepted = 0;
    uint64_t rng = 0xDEADBEEFCAFEBABEULL;
    for (uint32_t it = 0; it < 100000U; it++) {
        uint8_t sec[512];
        memcpy(sec, template_sector, 512);
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        uint32_t mutations = 1U + (uint32_t)(rng % 8U);
        for (uint32_t m = 0; m < mutations; m++) {
            rng ^= rng << 13;
            rng ^= rng >> 7;
            rng ^= rng << 17;
            uint32_t off = (uint32_t)(rng % 512U);
            /* Bias towards BPB fields while still covering the whole sector. */
            if ((m & 1U) == 0U) {
                off = (uint32_t)((rng % 96U));
            }
            sec[off] = (uint8_t)(rng >> 24);
        }
        disk_write_bytes(&d, 0, 0, sec, 512);
        bh_fat32_status_t st = bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf));
        if (st == BH_FAT32_OK) {
            accepted++;
            bh_fat32_unmount(&fs);
        } else {
            CHECK(st < 0);
        }
    }
    printf("    fuzz accepted=%u / 100000 (expected 0 for this geometry)\n", accepted);
    sim_free(&d);
}

static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void test_performance_report(fixture_t *fx) {
    test_section("performance and memory report");
    printf("    sizeof(bh_fat32_t) = %zu bytes\n", sizeof(bh_fat32_t));
    printf("    sizeof(bh_fat32_file_t) = %zu bytes\n", sizeof(bh_fat32_file_t));
    printf("    sizeof(bh_fat32_dir_t) = %zu bytes\n", sizeof(bh_fat32_dir_t));
    printf("    per-open-file metadata = %zu bytes x %u = %zu bytes\n",
           sizeof(bh_fat32_file_t), BH_FAT32_MAX_OPEN_FILES,
           sizeof(bh_fat32_file_t) * BH_FAT32_MAX_OPEN_FILES);
    printf("    per-open-dir metadata = %zu bytes x %u = %zu bytes\n",
           sizeof(bh_fat32_dir_t), BH_FAT32_MAX_OPEN_DIRS,
           sizeof(bh_fat32_dir_t) * BH_FAT32_MAX_OPEN_DIRS);

    sim_disk_t d = sim_clone(&fx->disk);
    bh_block_device_t dev = sim_dev(&d);
    bh_volume_t vol;
    uint8_t sbuf[512];
    bh_fat32_t fs;
    CHECK(bh_volume_init(&vol, &dev, 0, BASE_TOTAL, true) == BH_PARTITION_OK);

    const uint32_t init_iters = 200U;
    double t0 = now_seconds();
    for (uint32_t i = 0; i < init_iters; i++) {
        CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) == BH_FAT32_OK);
        bh_fat32_unmount(&fs);
    }
    double init_us = (now_seconds() - t0) * 1e6 / (double)init_iters;
    printf("    init time: %.1f us/mount (avg of %u)\n", init_us, init_iters);

    CHECK(bh_fat32_mount(&fs, &vol, sbuf, sizeof(sbuf)) == BH_FAT32_OK);

    /* Sequential 2 MiB read. */
    uint8_t *buf = (uint8_t *)malloc(65536);
    CHECK(buf);
    bh_fat32_file_t *f = NULL;
    CHECK(bh_fat32_open(&fs, "/BENCH.BIN", &f) == BH_FAT32_OK);
    uint64_t reads_before = d.read_calls;
    uint64_t sectors_before = fs.sectors_read;
    t0 = now_seconds();
    uint64_t total = 0;
    for (;;) {
        size_t got = 0;
        bh_fat32_status_t st = bh_fat32_read(&fs, f, buf, 65536U, &got);
        CHECK(st == BH_FAT32_OK);
        if (got == 0U) break;
        CHECK(buf[0] == pattern_byte(7U, total));
        total += got;
    }
    double seq_s = now_seconds() - t0;
    CHECK(total == BENCH_SIZE);
    printf("    sequential read: %llu bytes in %.3f ms = %.2f MB/s, backend_reads=%llu, sectors=%llu\n",
           (unsigned long long)total, seq_s * 1e3,
           ((double)total / (1024.0 * 1024.0)) / (seq_s > 0 ? seq_s : 1e-9),
           (unsigned long long)(d.read_calls - reads_before),
           (unsigned long long)(fs.sectors_read - sectors_before));
    CHECK(bh_fat32_close(&fs, f) == BH_FAT32_OK);

    /* Random reads. */
    CHECK(bh_fat32_open(&fs, "/BENCH.BIN", &f) == BH_FAT32_OK);
    reads_before = d.read_calls;
    uint64_t rng = 0x1122334455667788ULL;
    const uint32_t random_iters = 10000U;
    t0 = now_seconds();
    for (uint32_t i = 0; i < random_iters; i++) {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        uint64_t off = rng % (uint64_t)(BENCH_SIZE - 4096U);
        size_t got = 0;
        CHECK(bh_fat32_read_at(&fs, f, off, buf, 4096U, &got) == BH_FAT32_OK);
        CHECK(got == 4096U);
        CHECK(buf[0] == pattern_byte(7U, off));
        CHECK(buf[4095] == pattern_byte(7U, off + 4095U));
    }
    double rand_s = now_seconds() - t0;
    printf("    random 4KiB reads: %u in %.3f ms = %.1f us/read, backend_reads=%llu\n",
           random_iters, rand_s * 1e3,
           rand_s * 1e6 / (double)random_iters,
           (unsigned long long)(d.read_calls - reads_before));
    CHECK(bh_fat32_close(&fs, f) == BH_FAT32_OK);

    /* Fragmented file read repeated. */
    const uint32_t frag_size = 5U * 512U + 77U;
    reads_before = d.read_calls;
    t0 = now_seconds();
    for (uint32_t i = 0; i < 1000U; i++) {
        CHECK(bh_fat32_open(&fs, "/FRAG.BIN", &f) == BH_FAT32_OK);
        uint8_t fbuf[3000];
        size_t got = 0;
        CHECK(bh_fat32_read(&fs, f, fbuf, sizeof(fbuf), &got) == BH_FAT32_OK);
        CHECK(got == frag_size);
        CHECK(bh_fat32_close(&fs, f) == BH_FAT32_OK);
    }
    double frag_s = now_seconds() - t0;
    printf("    fragmented file reads: 1000 x %u bytes in %.3f ms = %.1f us/open+read, backend_reads=%llu\n",
           frag_size, frag_s * 1e3, frag_s * 1e6 / 1000.0,
           (unsigned long long)(d.read_calls - reads_before));

    /* Directory enumeration repeated. */
    reads_before = d.read_calls;
    t0 = now_seconds();
    for (uint32_t i = 0; i < 1000U; i++) {
        bh_fat32_dir_t *dir = NULL;
        CHECK(bh_fat32_opendir(&fs, "/", &dir) == BH_FAT32_OK);
        for (;;) {
            bh_fat32_entry_t e;
            bh_fat32_status_t st = bh_fat32_readdir(&fs, dir, &e);
            if (st == BH_FAT32_END_OF_DIR) break;
            CHECK(st == BH_FAT32_OK);
        }
        CHECK(bh_fat32_closedir(&fs, dir) == BH_FAT32_OK);
    }
    double dir_s = now_seconds() - t0;
    printf("    directory enumeration: 1000 x root in %.3f ms = %.1f us/enum, backend_reads=%llu\n",
           dir_s * 1e3, dir_s * 1e6 / 1000.0,
           (unsigned long long)(d.read_calls - reads_before));

    free(buf);
    bh_fat32_unmount(&fs);
    sim_free(&d);
}

int main(int argc, char **argv) {
    printf("=== FAT32 host test suite ===\n");
    fixture_t fx;
    memset(&fx, 0, sizeof(fx));
    build_main_fixture(&fx, 512, 1, BASE_FAT_SIZE, BASE_CLUSTERS,
                       0, 0, 0, 0x3, true, true);
    layout_t L;
    layout_from_mk(&fx.mk, &L);

    test_mount_and_volume_info(&fx);
    test_paths_and_stat(&fx);
    test_file_reads(&fx);
    test_directory_enumeration(&fx);
    test_partition_and_sector_variants(&fx);
    test_malformed_boot_sectors(&fx);
    test_fat_corruption(&fx, &L);
    test_io_failures_and_removal(&fx);
    test_read_only_and_limits(&fx);
    test_random_operations(&fx);
    test_malformed_boot_fuzz(&fx);
    test_performance_report(&fx);

    if (argc >= 2) {
        test_section("independent Python reference images and files");
        test_reference_images(argv[1]);
    } else {
        printf("  independent Python reference images... SKIPPED (no fixture dir arg)\n");
    }

    printf("ALL FAT32 host tests PASSED (%d sections)\n", g_pass);
    sim_free(&fx.disk);
    return 0;
}
