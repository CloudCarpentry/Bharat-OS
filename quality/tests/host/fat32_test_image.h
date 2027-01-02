/* SPDX-License-Identifier: MIT
 * Shared independent FAT32 fixture builder for host qualification tests.
 * Builds sparse FAT32 volumes directly in the persisted layer of the
 * deterministic power-loss simulator.
 */
#ifndef FAT32_TEST_IMAGE_H
#define FAT32_TEST_IMAGE_H

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fat32_power_sim.h"

#define FTI_RESERVED 32U
#define FTI_NUM_FATS 2U
#define FTI_ROOT_CLUSTERS 4U

typedef struct {
    sim_power_disk_t disk;
    uint64_t base_lba;
    uint32_t bs;
    uint32_t spc;
    uint32_t reserved;
    uint32_t num_fats;
    uint32_t fat_size;
    uint32_t cluster_count;
    uint32_t total_sectors;
    uint32_t data_start;
    uint32_t root_cluster;
    uint32_t root_chain[FTI_ROOT_CLUSTERS];
    uint32_t root_slots;
    uint32_t next_cluster;
    uint32_t entries_per_cluster;
    uint32_t used_clusters;
    uint32_t active_fat;
    uint32_t fat_write_mask;
    uint8_t media;
} fat_img_t;

static inline void fti_wr16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static inline void fti_wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static inline void fti_put_sector(fat_img_t *fi, uint64_t rel_lba, const uint8_t *data) {
    sim_power_disk_write_persisted(&fi->disk, fi->base_lba + rel_lba, 0U,
                                   data, fi->bs);
}

static inline void fti_put_bytes(fat_img_t *fi, uint64_t rel_lba, uint32_t off,
                                 const void *data, size_t len) {
    sim_power_disk_write_persisted(&fi->disk, fi->base_lba + rel_lba, off,
                                   data, len);
}

static inline uint64_t fti_cluster_lba(const fat_img_t *fi, uint32_t cluster) {
    assert(cluster >= 2U && cluster <= fi->cluster_count + 1U);
    return fi->base_lba + (uint64_t)fi->data_start +
           (uint64_t)(cluster - 2U) * (uint64_t)fi->spc;
}

static inline void fti_set_fat_copy(fat_img_t *fi, uint32_t copy,
                                    uint32_t cluster, uint32_t value) {
    uint64_t byte_off = (uint64_t)cluster * 4ULL;
    uint64_t rel = (uint64_t)fi->reserved +
                   (uint64_t)copy * (uint64_t)fi->fat_size +
                   byte_off / (uint64_t)fi->bs;
    uint32_t off = (uint32_t)(byte_off % (uint64_t)fi->bs);
    uint8_t b[4];
    fti_wr32(b, value & 0x0FFFFFFFU);
    fti_put_bytes(fi, rel, off, b, 4U);
}

static inline void fti_set_fat(fat_img_t *fi, uint32_t cluster, uint32_t value) {
    for (uint32_t c = 0U; c < fi->num_fats; c++) {
        if ((fi->fat_write_mask & (1U << c)) != 0U) {
            fti_set_fat_copy(fi, c, cluster, value);
        }
    }
}

static inline uint32_t fti_get_fat(const fat_img_t *fi, uint32_t cluster) {
    uint64_t byte_off = (uint64_t)cluster * 4ULL;
    uint64_t rel = (uint64_t)fi->reserved +
                   (uint64_t)fi->active_fat * (uint64_t)fi->fat_size +
                   byte_off / (uint64_t)fi->bs;
    uint32_t off = (uint32_t)(byte_off % (uint64_t)fi->bs);
    const uint8_t *sec = sim_power_disk_peek_persisted(&fi->disk, fi->base_lba + rel);
    if (!sec) {
        return 0U;
    }
    return ((uint32_t)sec[off] | ((uint32_t)sec[off + 1U] << 8) |
            ((uint32_t)sec[off + 2U] << 16) | ((uint32_t)sec[off + 3U] << 24)) &
           0x0FFFFFFFU;
}

static inline uint32_t fti_alloc_cluster(fat_img_t *fi) {
    uint32_t c = fi->next_cluster++;
    assert(c <= fi->cluster_count + 1U);
    fti_set_fat(fi, c, 0x0FFFFFFFU);
    fi->used_clusters++;
    return c;
}

static inline void fti_link(fat_img_t *fi, uint32_t from, uint32_t to) {
    fti_set_fat(fi, from, to);
}

static inline void fti_refresh_fsinfo(fat_img_t *fi) {
    const uint8_t *sec = sim_power_disk_peek_persisted(&fi->disk, fi->base_lba + 1ULL);
    uint8_t fsi[4096];
    assert(fi->bs <= sizeof(fsi));
    memset(fsi, 0, sizeof(fsi));
    if (sec) {
        memcpy(fsi, sec, fi->bs);
    } else {
        fti_wr32(fsi + 0, 0x41615252U);
        fti_wr32(fsi + 484, 0x61417272U);
        fti_wr32(fsi + 508, 0xAA550000U);
    }
    uint32_t free_count = fi->cluster_count - fi->used_clusters;
    uint32_t next_free = fi->next_cluster;
    if (next_free < 2U || next_free > fi->cluster_count + 1U) {
        next_free = 2U;
    }
    if (fi->bs >= 512U) {
        fti_wr32(fsi + 488, free_count);
        fti_wr32(fsi + 492, next_free);
        fti_wr32(fsi + 508, 0xAA550000U);
    }
    fti_put_sector(fi, 1ULL, fsi);
}

static inline void fti_make_entry(uint8_t entry[32], const char short11[11],
                                  uint8_t attr, uint32_t first_cluster,
                                  uint32_t size) {
    memset(entry, 0, 32U);
    memcpy(entry, short11, 11U);
    entry[11] = attr;
    fti_wr16(entry + 20U, (uint16_t)(first_cluster >> 16));
    fti_wr16(entry + 26U, (uint16_t)(first_cluster & 0xFFFFU));
    fti_wr32(entry + 28U, size);
}

static inline void fti_push_entry(fat_img_t *fi, uint32_t *chain,
                                  uint32_t nclusters, uint32_t *slots,
                                  const uint8_t entry[32]) {
    uint32_t slot = *slots;
    assert(slot < nclusters * fi->entries_per_cluster);
    uint32_t ci = slot / fi->entries_per_cluster;
    uint32_t s = slot % fi->entries_per_cluster;
    uint32_t byte_in = s * 32U;
    uint32_t sector_in = byte_in / fi->bs;
    uint32_t off = byte_in % fi->bs;
    uint64_t lba = fti_cluster_lba(fi, chain[ci]) + sector_in;
    fti_put_bytes(fi, lba - fi->base_lba, off, entry, 32U);
    *slots = slot + 1U;
}

static inline void fti_push_root(fat_img_t *fi, const uint8_t entry[32]) {
    fti_push_entry(fi, fi->root_chain, FTI_ROOT_CLUSTERS,
                   &fi->root_slots, entry);
}

static inline void fti_write_cluster(fat_img_t *fi, uint32_t cluster,
                                     const void *data, size_t len) {
    const uint8_t *src = (const uint8_t *)data;
    uint32_t cluster_bytes = fi->bs * fi->spc;
    uint8_t sec[4096];
    assert(fi->bs <= sizeof(sec));
    for (uint32_t s = 0U; s < fi->spc; s++) {
        memset(sec, 0, fi->bs);
        for (uint32_t j = 0U; j < fi->bs; j++) {
            size_t idx = (size_t)s * fi->bs + j;
            if (idx < len && idx < cluster_bytes) {
                sec[j] = src[idx];
            }
        }
        fti_put_sector(fi, fti_cluster_lba(fi, cluster) - fi->base_lba + s, sec);
    }
}

static inline void fti_add_file(fat_img_t *fi, const char short11[11],
                                const void *data, uint32_t size,
                                uint32_t *out_first) {
    uint32_t cluster_bytes = fi->bs * fi->spc;
    uint32_t nclusters = (size + cluster_bytes - 1U) / cluster_bytes;
    uint32_t first = 0U;
    uint32_t prev = 0U;
    for (uint32_t i = 0U; i < nclusters; i++) {
        uint32_t c = fti_alloc_cluster(fi);
        if (i == 0U) {
            first = c;
        }
        if (prev != 0U) {
            fti_link(fi, prev, c);
        }
        prev = c;
        size_t off = (size_t)i * cluster_bytes;
        size_t remain = (size > off) ? (size - off) : 0U;
        fti_write_cluster(fi, c, ((const uint8_t *)data) + off, remain);
    }
    uint8_t entry[32];
    fti_make_entry(entry, short11, 0x20U, first, size);
    fti_push_root(fi, entry);
    if (out_first) {
        *out_first = first;
    }
}

static inline void fti_init(fat_img_t *fi, uint64_t base_lba,
                            uint32_t bs, uint32_t spc, uint32_t fat_size,
                            uint32_t cluster_count, uint16_t ext_flags,
                            uint64_t extra_capacity, const char *label) {
    memset(fi, 0, sizeof(*fi));
    fi->base_lba = base_lba;
    fi->bs = bs;
    fi->spc = spc;
    fi->reserved = FTI_RESERVED;
    fi->num_fats = FTI_NUM_FATS;
    fi->fat_size = fat_size;
    fi->cluster_count = cluster_count;
    fi->data_start = fi->reserved + fi->num_fats * fi->fat_size;
    fi->total_sectors = fi->data_start + cluster_count * spc;
    fi->root_cluster = 2U;
    fi->active_fat = (ext_flags & 0x0080U) ? (uint32_t)(ext_flags & 0x0FU) : 0U;
    fi->fat_write_mask = 0x3U;
    fi->media = 0xF8U;
    fi->next_cluster = 2U;
    fi->entries_per_cluster = (bs / 32U) * spc;
    sim_power_disk_init(&fi->disk, bs,
                        base_lba + (uint64_t)fi->total_sectors + extra_capacity);
    assert(fi->active_fat < fi->num_fats);

    uint8_t boot[4096];
    assert(bs <= sizeof(boot));
    memset(boot, 0, sizeof(boot));
    boot[0] = 0xEBU;
    boot[1] = 0x58U;
    boot[2] = 0x90U;
    memcpy(boot + 3, "BHARAT  ", 8);
    fti_wr16(boot + 11, (uint16_t)bs);
    boot[13] = (uint8_t)spc;
    fti_wr16(boot + 14, (uint16_t)fi->reserved);
    boot[16] = (uint8_t)fi->num_fats;
    boot[21] = fi->media;
    fti_wr16(boot + 24, 32);
    fti_wr16(boot + 26, 64);
    fti_wr32(boot + 32, fi->total_sectors);
    fti_wr32(boot + 36, fat_size);
    fti_wr16(boot + 40, ext_flags);
    fti_wr32(boot + 44, fi->root_cluster);
    fti_wr16(boot + 48, 1);
    fti_wr16(boot + 50, 6);
    boot[64] = 0x80U;
    boot[66] = 0x29U;
    fti_wr32(boot + 67, 0x12345678U);
    {
        char lbl[11];
        memset(lbl, ' ', 11);
        size_t n = label ? strlen(label) : 0U;
        if (n > 11U) n = 11U;
        if (n > 0U) memcpy(lbl, label, n);
        memcpy(boot + 71, lbl, 11);
    }
    memcpy(boot + 82, "FAT32   ", 8);
    boot[510] = 0x55U;
    boot[511] = 0xAAU;
    fti_put_sector(fi, 0ULL, boot);
    if (fi->reserved > 6U) {
        fti_put_sector(fi, 6ULL, boot);
    }

    uint8_t fsi[4096];
    assert(bs <= sizeof(fsi));
    memset(fsi, 0, sizeof(fsi));
    fti_wr32(fsi + 0, 0x41615252U);
    fti_wr32(fsi + 484, 0x61417272U);
    fti_wr32(fsi + 488, cluster_count);
    fti_wr32(fsi + 492, 3U);
    fti_wr32(fsi + 508, 0xAA550000U);
    if (bs >= 512U) {
        fti_put_sector(fi, 1ULL, fsi);
    }

    for (uint32_t copy = 0U; copy < fi->num_fats; copy++) {
        uint64_t lba = (uint64_t)fi->reserved +
                       (uint64_t)copy * (uint64_t)fi->fat_size;
        uint8_t fat0[4096];
        memset(fat0, 0, sizeof(fat0));
        assert(bs <= sizeof(fat0));
        fti_wr32(fat0 + 0, 0x0FFFFF00U | (uint32_t)fi->media);
        fti_wr32(fat0 + 4, 0x0FFFFFFFU);
        fti_put_sector(fi, lba, fat0);
    }

    /* Root directory chain. */
    uint32_t prev = 0U;
    for (uint32_t i = 0U; i < FTI_ROOT_CLUSTERS; i++) {
        uint32_t c = fti_alloc_cluster(fi);
        fi->root_chain[i] = c;
        if (prev != 0U) {
            fti_link(fi, prev, c);
        }
        prev = c;
    }
    assert(fi->root_chain[0] == fi->root_cluster);

    uint8_t label_entry[32];
    char vl[11] = {'F', 'T', 'I', 'V', 'O', 'L', ' ', ' ', ' ', ' ', ' '};
    fti_make_entry(label_entry, vl, 0x08U, 0U, 0U);
    fti_push_root(fi, label_entry);
    fti_refresh_fsinfo(fi);
}

#endif /* FAT32_TEST_IMAGE_H */
