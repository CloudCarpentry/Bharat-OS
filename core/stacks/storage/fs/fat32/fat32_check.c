/* SPDX-License-Identifier: MIT */
#include "bharat/stacks/storage/fs/fat32_check.h"

#include <lib/base/string.h>

#if !BH_STORAGE_ENABLE_FAT32_CHECK || !BH_STORAGE_ENABLE_FAT32

bh_fat32_status_t bh_fat32_check(const bh_fat32_check_workspace_t *workspace,
                                 bh_fat32_check_report_t *out_report) {
    (void)workspace;
    if (out_report) {
        memset(out_report, 0, sizeof(*out_report));
        out_report->result = BH_FAT32_CHECK_RESOURCE_LIMIT;
    }
    return BH_FAT32_ERR_DISABLED;
}

void bh_fat32_check_recovery(const bh_fat32_check_report_t *report,
                             bh_fat32_recovery_report_t *out_recovery) {
    (void)report;
    if (out_recovery) {
        memset(out_recovery, 0, sizeof(*out_recovery));
    }
}

const char *bh_fat32_check_result_name(bh_fat32_check_result_t result) {
    (void)result;
    return "DISABLED";
}

#else /* BH_STORAGE_ENABLE_FAT32_CHECK && BH_STORAGE_ENABLE_FAT32 */

#define CHK_EOC_MIN 0x0FFFFFF8U
#define CHK_BAD_CLUSTER 0x0FFFFFF7U
#define CHK_RESERVED_MIN 0x0FFFFFF0U
#define CHK_LFN_MAX_SEQ 20U
#define CHK_MAX_LFN_UNITS 260U
#define CHK_DEFAULT_DIRS 256U
#define CHK_DEFAULT_CHAINS 4096U
#define CHK_DEFAULT_ENTRIES 16384U
#define CHK_DEFAULT_DEPTH 32U

typedef struct {
    const bh_fat32_check_workspace_t *ws;
    bh_fat32_volume_info_t vi;
    bh_fat32_check_report_t *rep;
    uint32_t *owner;
    uint32_t owner_cap;
    uint64_t *hashes;
    uint32_t hash_cap;

    uint64_t cache_lba;
    bool cache_valid;

    uint32_t max_dirs;
    uint32_t max_chains;
    uint32_t max_entries;
    uint32_t max_steps;
    uint32_t max_depth;
    uint32_t next_owner;
    uint32_t directories;
    uint32_t chains;
    uint32_t entries_seen;
    uint32_t max_depth_seen;
    bool limits_hit;
    bool incomplete_coverage;
    bool io_error;
    bool corrupt;
    bool degraded;
    uint32_t dir_hash_used;

    /* LFN decode scratch for the current directory scan. */
    uint16_t lfn_buf[CHK_MAX_LFN_UNITS];
    char label_buf[64];
} chk_ctx_t;

static uint16_t chk_rd16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t chk_rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static char chk_lower(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static uint64_t chk_hash_name(const char *s) {
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; s[i] != '\0'; i++) {
        uint8_t c = (uint8_t)chk_lower(s[i]);
        if (c == (uint8_t)'/') {
            c = (uint8_t)'\\';
        }
        h ^= (uint64_t)c;
        h *= 1099511628211ULL;
    }
    return h;
}

static uint64_t chk_hash_short(const uint8_t *s11) {
    uint64_t h = 1469598103934665603ULL;
    for (int i = 0; i < 11; i++) {
        uint8_t c = (uint8_t)chk_lower((char)s11[i]);
        h ^= (uint64_t)c;
        h *= 1099511628211ULL;
    }
    return h;
}

static void note_issue(chk_ctx_t *ctx, uint32_t issue) {
    ctx->rep->issues |= issue;
    if (issue == BH_FAT32_ISSUE_INVALID_FAT_ENTRY ||
        issue == BH_FAT32_ISSUE_CYCLIC_CHAIN ||
        issue == BH_FAT32_ISSUE_CROSS_LINKED_CHAIN ||
        issue == BH_FAT32_ISSUE_INVALID_DIR_ENTRY ||
        issue == BH_FAT32_ISSUE_SIZE_CHAIN_MISMATCH ||
        issue == BH_FAT32_ISSUE_INVALID_ROOT_REFERENCE ||
        issue == BH_FAT32_ISSUE_DUPLICATE_NAME) {
        ctx->corrupt = true;
    } else {
        ctx->degraded = true;
    }
}

static void note_io_error(chk_ctx_t *ctx, uint32_t issue) {
    ctx->io_error = true;
    if (issue != 0U) {
        ctx->rep->issues |= issue;
    }
}

static void note_limit(chk_ctx_t *ctx) {
    ctx->limits_hit = true;
}

static bh_fat32_status_t chk_read_sector(chk_ctx_t *ctx,
                                         uint64_t lba,
                                         const uint8_t **out) {
    if (lba >= ctx->vi.total_sectors) {
        return BH_FAT32_ERR_OUT_OF_RANGE;
    }
    if (!(ctx->cache_valid && ctx->cache_lba == lba)) {
        bh_partition_status_t pst =
            bh_volume_read(ctx->ws->volume, lba, 1U, ctx->ws->sector_buf);
        if (pst != BH_PARTITION_OK) {
            if (pst == BH_PARTITION_ERR_DEVICE_REMOVED) {
                return BH_FAT32_ERR_DEVICE_REMOVED;
            }
            return BH_FAT32_ERR_IO;
        }
        ctx->cache_lba = lba;
        ctx->cache_valid = true;
        ctx->rep->backend_reads++;
    }
    *out = ctx->ws->sector_buf;
    return BH_FAT32_OK;
}

/* Read FAT entry from the selected active FAT. */
static bh_fat32_status_t chk_fat_entry(chk_ctx_t *ctx,
                                       uint32_t cluster,
                                       uint32_t *out_value) {
    if (cluster < 2U || cluster > ctx->vi.cluster_count + 1U) {
        return BH_FAT32_ERR_BAD_CLUSTER;
    }
    uint64_t byte_off = (uint64_t)cluster * 4ULL;
    uint64_t sec_index = byte_off / (uint64_t)ctx->vi.bytes_per_sector;
    uint32_t in_sec = (uint32_t)(byte_off % (uint64_t)ctx->vi.bytes_per_sector);
    if (sec_index >= (uint64_t)ctx->vi.fat_size_sectors) {
        return BH_FAT32_ERR_CORRUPT;
    }
    uint64_t lba = ctx->vi.fat_start_sector + sec_index;
    if (lba >= ctx->vi.data_start_sector) {
        return BH_FAT32_ERR_OUT_OF_RANGE;
    }
    const uint8_t *sec = NULL;
    /* Invalidate the cache around the FAT read so callers can safely hold a
     * pointer into the shared sector buffer only across a single read. */
    bh_fat32_status_t st = chk_read_sector(ctx, lba, &sec);
    if (st != BH_FAT32_OK) {
        return st;
    }
    *out_value = chk_rd32(sec + in_sec) & 0x0FFFFFFFU;
    return BH_FAT32_OK;
}

/* Returns true when the FAT value is structurally valid for the volume. */
static bool chk_fat_value_valid(const chk_ctx_t *ctx, uint32_t value) {
    if (value == 0U) {
        return false;
    }
    if (value >= CHK_EOC_MIN) {
        return true;
    }
    if (value == CHK_BAD_CLUSTER || value >= CHK_RESERVED_MIN) {
        return false;
    }
    if (value < 2U || value > ctx->vi.cluster_count + 1U) {
        return false;
    }
    return true;
}

/* Mark a cluster in the owner map.
 * Returns 0 new owner set, 1 cycle (same owner), 2 cross-link (other owner),
 * 3 outside tracked capacity, 4 out of volume range. */
static int chk_mark_cluster(chk_ctx_t *ctx, uint32_t cluster, uint32_t owner_id) {
    if (cluster < 2U || cluster > ctx->vi.cluster_count + 1U) {
        return 4;
    }
    uint32_t index = cluster - 2U;
    if (index >= ctx->owner_cap) {
        ctx->incomplete_coverage = true;
        return 3;
    }
    uint32_t prev = ctx->owner[index];
    if (prev == 0U) {
        ctx->owner[index] = owner_id;
        return 0;
    }
    if (prev == owner_id) {
        return 1;
    }
    return 2;
}

static void chk_count_mismatch(chk_ctx_t *ctx, bool is_dir_entry_invalid) {
    ctx->rep->size_chain_mismatches++;
    note_issue(ctx, BH_FAT32_ISSUE_SIZE_CHAIN_MISMATCH);
    if (is_dir_entry_invalid) {
        ctx->rep->invalid_dir_entries++;
        note_issue(ctx, BH_FAT32_ISSUE_INVALID_DIR_ENTRY);
    }
}

/* Validate and mark a run of clusters belonging to one owner.
 * expected == 0 means the whole chain up to EOC (directory).
 * expected > 0 means the chain must contain exactly expected clusters. */
static void chk_walk_chain(chk_ctx_t *ctx,
                           uint32_t first_cluster,
                           uint32_t owner_id,
                           uint32_t expected,
                           bool is_root,
                           bool *out_chain_error) {
    *out_chain_error = false;
    if (first_cluster < 2U || first_cluster > ctx->vi.cluster_count + 1U) {
        if (is_root) {
            ctx->rep->invalid_root_refs++;
            note_issue(ctx, BH_FAT32_ISSUE_INVALID_ROOT_REFERENCE);
        } else {
            ctx->rep->invalid_dir_entries++;
            note_issue(ctx, BH_FAT32_ISSUE_INVALID_DIR_ENTRY);
        }
        *out_chain_error = true;
        return;
    }

    uint32_t cluster = first_cluster;
    uint32_t count = 0U;
    uint32_t epochs_seen = 0U;
    bool have_next = true;

    for (;;) {
        if (ctx->chains >= ctx->max_chains) {
            note_limit(ctx);
            *out_chain_error = true;
            return;
        }
        if (count >= ctx->max_steps || count >= ctx->vi.cluster_count) {
            if (is_root && count == 0U) {
                ctx->rep->invalid_root_refs++;
                note_issue(ctx, BH_FAT32_ISSUE_INVALID_ROOT_REFERENCE);
            }
            ctx->rep->cyclic_chains++;
            note_issue(ctx, BH_FAT32_ISSUE_CYCLIC_CHAIN);
            *out_chain_error = true;
            return;
        }
        (void)epochs_seen;

        int m = chk_mark_cluster(ctx, cluster, owner_id);
        if (m == 1) {
            ctx->rep->cyclic_chains++;
            note_issue(ctx, BH_FAT32_ISSUE_CYCLIC_CHAIN);
            if (is_root) {
                ctx->rep->invalid_root_refs++;
                note_issue(ctx, BH_FAT32_ISSUE_INVALID_ROOT_REFERENCE);
            }
            *out_chain_error = true;
            return;
        }
        if (m == 2) {
            ctx->rep->cross_linked_chains++;
            note_issue(ctx, BH_FAT32_ISSUE_CROSS_LINKED_CHAIN);
            if (is_root) {
                ctx->rep->invalid_root_refs++;
                note_issue(ctx, BH_FAT32_ISSUE_INVALID_ROOT_REFERENCE);
            }
            *out_chain_error = true;
            return;
        }
        if (m == 4) {
            if (is_root) {
                ctx->rep->invalid_root_refs++;
                note_issue(ctx, BH_FAT32_ISSUE_INVALID_ROOT_REFERENCE);
            } else {
                ctx->rep->invalid_dir_entries++;
                note_issue(ctx, BH_FAT32_ISSUE_INVALID_DIR_ENTRY);
            }
            *out_chain_error = true;
            return;
        }
        if (m == 3) {
            /* Outside the tracked range; coverage stays marked incomplete
             * but the chain itself is still walked and validated. */
            ctx->incomplete_coverage = true;
        }
        count++;
        ctx->rep->clusters_checked++;

        uint32_t value = 0U;
        bh_fat32_status_t st = chk_fat_entry(ctx, cluster, &value);
        if (st == BH_FAT32_ERR_OUT_OF_RANGE || st == BH_FAT32_ERR_CORRUPT) {
            ctx->rep->invalid_fat_entries++;
            note_issue(ctx, BH_FAT32_ISSUE_INVALID_FAT_ENTRY);
            *out_chain_error = true;
            return;
        }
        if (st != BH_FAT32_OK) {
            note_io_error(ctx, 0U);
            *out_chain_error = true;
            return;
        }

        if (value >= CHK_EOC_MIN) {
            have_next = false;
            break;
        }
        if (!chk_fat_value_valid(ctx, value)) {
            ctx->rep->invalid_fat_entries++;
            note_issue(ctx, BH_FAT32_ISSUE_INVALID_FAT_ENTRY);
            if (is_root && count == 1U) {
                ctx->rep->invalid_root_refs++;
                note_issue(ctx, BH_FAT32_ISSUE_INVALID_ROOT_REFERENCE);
            }
            *out_chain_error = true;
            return;
        }
        if (expected > 0U && count >= expected) {
            /* Chain continues past the size-derived length. Keep marking so
             * those clusters are not misreported as orphans, then report the
             * size/chain inconsistency. */
            chk_count_mismatch(ctx, true);
            if (is_root) {
                ctx->rep->invalid_root_refs++;
                note_issue(ctx, BH_FAT32_ISSUE_INVALID_ROOT_REFERENCE);
            }
            *out_chain_error = true;
            /* Continue walking to mark remaining clusters. */
            ctx->rep->recovery.potentially_recoverable_files++;
            uint32_t extra = 0U;
            while (have_next && extra < ctx->max_steps) {
                cluster = value;
                extra++;
                if (extra >= ctx->max_steps) {
                    note_limit(ctx);
                    break;
                }
                int m2 = chk_mark_cluster(ctx, cluster, owner_id);
                if (m2 == 1) {
                    ctx->rep->cyclic_chains++;
                    note_issue(ctx, BH_FAT32_ISSUE_CYCLIC_CHAIN);
                    break;
                }
                if (m2 == 2) {
                    ctx->rep->cross_linked_chains++;
                    note_issue(ctx, BH_FAT32_ISSUE_CROSS_LINKED_CHAIN);
                    break;
                }
                if (m2 == 3) {
                    ctx->incomplete_coverage = true;
                }
                ctx->rep->clusters_checked++;
                uint32_t v2 = 0U;
                st = chk_fat_entry(ctx, cluster, &v2);
                if (st != BH_FAT32_OK) {
                    if (st == BH_FAT32_ERR_IO || st == BH_FAT32_ERR_DEVICE_REMOVED) {
                        note_io_error(ctx, 0U);
                    } else {
                        ctx->rep->invalid_fat_entries++;
                        note_issue(ctx, BH_FAT32_ISSUE_INVALID_FAT_ENTRY);
                    }
                    break;
                }
                if (v2 >= CHK_EOC_MIN) {
                    break;
                }
                if (!chk_fat_value_valid(ctx, v2)) {
                    ctx->rep->invalid_fat_entries++;
                    note_issue(ctx, BH_FAT32_ISSUE_INVALID_FAT_ENTRY);
                    break;
                }
                value = v2;
            }
            return;
        }
        cluster = value;
    }

    if (expected > 0U && count != expected) {
        chk_count_mismatch(ctx, false);
        ctx->rep->recovery.potentially_recoverable_files++;
        *out_chain_error = true;
    }
}

static bool chk_utf16_to_utf8(const uint16_t *units, size_t count,
                              char *out, size_t out_cap) {
    size_t o = 0U;
    size_t i = 0U;
    while (i < count) {
        uint16_t u = units[i];
        uint32_t cp;
        if (u == 0U) {
            break;
        }
        if (u == 0xFFFFU) {
            return false;
        }
        if (u >= 0xD800U && u <= 0xDBFFU) {
            if (i + 1U >= count) {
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
        if (cp < 0x20U || cp == 0x7FU || cp == (uint32_t)'/' ||
            cp == (uint32_t)'\\' || cp > 0x10FFFFU) {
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
    return true;
}

static uint8_t chk_short_checksum(const uint8_t *e) {
    uint8_t sum = 0U;
    for (int i = 0; i < 11; i++) {
        sum = (uint8_t)(((sum & 1U) != 0U) ? (0x80U + (sum >> 1)) : (sum >> 1));
        sum = (uint8_t)(sum + e[i]);
    }
    return sum;
}

static bool chk_is_dot_entry(const uint8_t *e) {
    bool dot1 = (e[0] == (uint8_t)'.');
    if (!dot1) {
        return false;
    }
    for (int i = 1; i < 11; i++) {
        if (i == 1 && e[1] == (uint8_t)'.') {
            continue;
        }
        if (e[i] != (uint8_t)' ') {
            return false;
        }
    }
    return true;
}

static bool chk_build_short_name(const uint8_t *e, char *out, size_t cap) {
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
            c = chk_lower(c);
        }
        if (o + 1U >= cap) {
            return false;
        }
        out[o++] = c;
    }
    if (el > 0) {
        if (o + 1U >= cap) {
            return false;
        }
        out[o++] = '.';
        for (int i = 0; i < el; i++) {
            char c = (char)ext[i];
            if (lower_ext) {
                c = chk_lower(c);
            }
            if (o + 1U >= cap) {
                return false;
            }
            out[o++] = c;
        }
    }
    out[o] = '\0';
    return true;
}

typedef struct {
    uint8_t state;     /* 0 none, 1 collecting, 2 invalid */
    uint8_t expected;
    uint8_t total;
    uint8_t checksum;
    bool saw_any;
    bool saw_invalid;
} chk_lfn_t;

static void chk_lfn_reset(chk_lfn_t *l) {
    l->state = 0U;
    l->expected = 0U;
    l->total = 0U;
    l->checksum = 0U;
    l->saw_any = false;
    l->saw_invalid = false;
}

static void chk_lfn_entry(chk_ctx_t *ctx, chk_lfn_t *l, const uint8_t *e) {
    l->saw_any = true;
    uint8_t seq_byte = e[0];
    bool is_last = (seq_byte & 0x40U) != 0U;
    uint8_t seq = (uint8_t)(seq_byte & 0x1FU);
    if (seq == 0U || seq > CHK_LFN_MAX_SEQ || e[12] != 0U || e[26] != 0U || e[27] != 0U) {
        l->state = 2U;
        l->saw_invalid = true;
        return;
    }
    if (is_last) {
        l->total = seq;
        l->checksum = e[13];
        l->state = 1U;
        l->expected = seq;
        memset(ctx->lfn_buf, 0, sizeof(ctx->lfn_buf));
    }
    if (l->state != 1U) {
        l->saw_invalid = true;
        return;
    }
    if (seq != l->expected || e[13] != l->checksum || seq > l->total) {
        l->state = 2U;
        l->saw_invalid = true;
        return;
    }
    size_t base = (size_t)(seq - 1U) * 13U;
    if (base + 13U > CHK_MAX_LFN_UNITS) {
        l->state = 2U;
        l->saw_invalid = true;
        return;
    }
    static const uint8_t offsets[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 26, 28};
    for (size_t i = 0U; i < 13U; i++) {
        ctx->lfn_buf[base + i] = chk_rd16(e + offsets[i]);
    }
    l->expected = (uint8_t)(seq - 1U);
}

typedef struct {
    uint32_t cluster;
    uint64_t cluster_index;
    uint32_t sector_in_cluster;
    uint32_t entry_in_sector;
    bool done;
    uint64_t base_lba;
    bool base_valid;
} chk_dir_iter_t;

static bool chk_dir_iter_next(chk_ctx_t *ctx, chk_dir_iter_t *it,
                              const uint8_t **out_entry) {
    if (it->done) {
        return false;
    }
    if (!it->base_valid) {
        uint64_t rel = (uint64_t)(it->cluster - 2U) *
                       (uint64_t)ctx->vi.sectors_per_cluster;
        uint64_t base = ctx->vi.data_start_sector + rel;
        if (base < ctx->vi.data_start_sector || base >= ctx->vi.total_sectors ||
            (uint64_t)ctx->vi.sectors_per_cluster > ctx->vi.total_sectors - base) {
            note_issue(ctx, BH_FAT32_ISSUE_INVALID_FAT_ENTRY);
            it->done = true;
            return false;
        }
        it->base_lba = base;
        it->base_valid = true;
    }
    if (it->entry_in_sector >= ctx->vi.bytes_per_sector / 32U) {
        it->entry_in_sector = 0U;
        it->sector_in_cluster++;
        if (it->sector_in_cluster >= ctx->vi.sectors_per_cluster) {
            it->sector_in_cluster = 0U;
            uint32_t value = 0U;
            bh_fat32_status_t st = chk_fat_entry(ctx, it->cluster, &value);
            if (st != BH_FAT32_OK) {
                if (st == BH_FAT32_ERR_IO || st == BH_FAT32_ERR_DEVICE_REMOVED) {
                    note_io_error(ctx, 0U);
                } else {
                    ctx->rep->invalid_fat_entries++;
                    note_issue(ctx, BH_FAT32_ISSUE_INVALID_FAT_ENTRY);
                }
                it->done = true;
                return false;
            }
            if (value >= CHK_EOC_MIN || !chk_fat_value_valid(ctx, value)) {
                it->done = true;
                return false;
            }
            if (it->cluster_index + 1ULL >= (uint64_t)ctx->max_steps) {
                note_limit(ctx);
                it->done = true;
                return false;
            }
            it->cluster = value;
            it->cluster_index++;
            it->base_valid = false;
        }
    }
    uint64_t lba = it->base_lba + (uint64_t)it->sector_in_cluster;
    const uint8_t *sec = NULL;
    bh_fat32_status_t st = chk_read_sector(ctx, lba, &sec);
    if (st != BH_FAT32_OK) {
        note_io_error(ctx, 0U);
        it->done = true;
        return false;
    }
    const uint8_t *e = sec + ((size_t)it->entry_in_sector * 32U);
    /* Copy out because the next read invalidates the shared sector buffer. */
    static uint8_t entry_copy[32];
    memcpy(entry_copy, e, 32U);
    *out_entry = entry_copy;
    it->entry_in_sector++;
    return true;
}

static void chk_scan_directory(chk_ctx_t *ctx,
                               uint32_t first_cluster,
                               uint32_t depth,
                               bool is_root,
                               uint32_t parent_owner);

static bool chk_register_name(chk_ctx_t *ctx, uint64_t hash, uint64_t hash2) {
    if (ctx->ws->name_hashes == NULL || ctx->hash_cap == 0U) {
        note_limit(ctx);
        return true;
    }
    for (uint32_t i = 0U; i < ctx->dir_hash_used; i++) {
        if (ctx->hashes[i] == hash || ctx->hashes[i] == hash2) {
            return false;
        }
    }
    if (ctx->dir_hash_used + 2U > ctx->hash_cap) {
        note_limit(ctx);
        return true;
    }
    ctx->hashes[ctx->dir_hash_used++] = hash;
    ctx->hashes[ctx->dir_hash_used++] = hash2;
    return true;
}

static void chk_scan_directory(chk_ctx_t *ctx,
                               uint32_t first_cluster,
                               uint32_t depth,
                               bool is_root,
                               uint32_t parent_owner) {
    (void)parent_owner;
    if (ctx->limits_hit) {
        return;
    }
    if (ctx->directories >= ctx->max_dirs) {
        note_limit(ctx);
        return;
    }
    if (depth > ctx->max_depth) {
        note_limit(ctx);
        return;
    }
    ctx->directories++;
    ctx->rep->directories_checked++;
    if (depth > ctx->max_depth_seen) {
        ctx->max_depth_seen = depth;
        if (depth > ctx->rep->max_depth_seen) {
            ctx->rep->max_depth_seen = depth;
        }
    }
    if (is_root && (first_cluster < 2U ||
                    first_cluster > ctx->vi.cluster_count + 1U)) {
        ctx->rep->invalid_root_refs++;
        note_issue(ctx, BH_FAT32_ISSUE_INVALID_ROOT_REFERENCE);
        return;
    }

    uint32_t dir_owner = ++ctx->next_owner;
    if (ctx->next_owner == 0U) {
        ctx->next_owner = 1U;
        dir_owner = 1U;
    }
    bool chain_error = false;
    ctx->chains++;
    ctx->rep->chains_checked++;
    chk_walk_chain(ctx, first_cluster, dir_owner, 0U, is_root, &chain_error);
    if (chain_error || ctx->limits_hit) {
        return;
    }

    chk_dir_iter_t it;
    memset(&it, 0, sizeof(it));
    it.cluster = first_cluster;
    it.cluster_index = 0ULL;

    chk_lfn_t lfn;
    chk_lfn_reset(&lfn);
    ctx->dir_hash_used = 0U;

    for (;;) {
        const uint8_t *e = NULL;
        if (!chk_dir_iter_next(ctx, &it, &e)) {
            break;
        }
        if (ctx->entries_seen >= ctx->max_entries) {
            note_limit(ctx);
            return;
        }
        ctx->entries_seen++;
        if (lfn.saw_any && ctx->entries_seen == 0U) {
            /* unreachable, keeps static analyzers calm */
        }

        if (e[0] == 0x00U) {
            if (lfn.saw_any) {
                ctx->rep->invalid_lfn_entries++;
                note_issue(ctx, BH_FAT32_ISSUE_INVALID_LFN);
            }
            break;
        }
        if (e[0] == 0xE5U) {
            if (lfn.saw_any) {
                ctx->rep->invalid_lfn_entries++;
                note_issue(ctx, BH_FAT32_ISSUE_INVALID_LFN);
            }
            chk_lfn_reset(&lfn);
            continue;
        }
        uint8_t attr = e[11];
        if ((attr & 0x3FU) == 0x0FU) {
            chk_lfn_entry(ctx, &lfn, e);
            continue;
        }
        if ((attr & 0x08U) != 0U || (attr & 0x40U) != 0U) {
            if (lfn.saw_any) {
                ctx->rep->invalid_lfn_entries++;
                note_issue(ctx, BH_FAT32_ISSUE_INVALID_LFN);
            }
            chk_lfn_reset(&lfn);
            continue;
        }

        bool have_lfn = lfn.saw_any;
        bool lfn_ok = have_lfn && lfn.state == 1U && lfn.expected == 0U &&
                      lfn.checksum == chk_short_checksum(e);
        char display[BH_FAT32_MAX_NAME_BYTES];
        display[0] = '\0';
        bool display_ok = false;
        if (lfn_ok) {
            display_ok = chk_utf16_to_utf8(ctx->lfn_buf,
                                           (size_t)lfn.total * 13U,
                                           display, sizeof(display));
        }
        if (have_lfn && !lfn_ok) {
            ctx->rep->invalid_lfn_entries++;
            note_issue(ctx, BH_FAT32_ISSUE_INVALID_LFN);
        } else if (have_lfn && lfn_ok && !display_ok) {
            ctx->rep->invalid_lfn_entries++;
            note_issue(ctx, BH_FAT32_ISSUE_INVALID_LFN);
        }
        chk_lfn_reset(&lfn);

        if (chk_is_dot_entry(e)) {
            continue;
        }

        char short_name[16];
        bool short_ok = chk_build_short_name(e, short_name, sizeof(short_name));
        if (!short_ok) {
            ctx->rep->invalid_dir_entries++;
            note_issue(ctx, BH_FAT32_ISSUE_INVALID_DIR_ENTRY);
        }
        if (!display_ok) {
            if (!short_ok) {
                continue;
            }
            memcpy(display, short_name, strlen(short_name) + 1U);
        }

        uint64_t h1 = chk_hash_name(display);
        uint64_t h2 = short_ok ? chk_hash_short(e) : h1;
        if (!chk_register_name(ctx, h1, h2)) {
            ctx->rep->duplicate_names++;
            note_issue(ctx, BH_FAT32_ISSUE_DUPLICATE_NAME);
        }

        uint32_t cluster = ((uint32_t)chk_rd16(e + 20U) << 16) |
                           (uint32_t)chk_rd16(e + 26U);
        uint32_t size = chk_rd32(e + 28U);
        bool is_dir = (attr & 0x10U) != 0U;

        if (is_dir) {
            if (cluster < 2U || cluster > ctx->vi.cluster_count + 1U) {
                ctx->rep->invalid_dir_entries++;
                note_issue(ctx, BH_FAT32_ISSUE_INVALID_DIR_ENTRY);
                continue;
            }
            chk_scan_directory(ctx, cluster, depth + 1U, false, dir_owner);
            if (ctx->limits_hit) {
                return;
            }
        } else {
            ctx->rep->files_checked++;
            if (cluster == 0U) {
                if (size != 0U) {
                    chk_count_mismatch(ctx, true);
                    ctx->rep->recovery.potentially_recoverable_files++;
                }
                continue;
            }
            if (cluster < 2U || cluster > ctx->vi.cluster_count + 1U) {
                ctx->rep->invalid_dir_entries++;
                note_issue(ctx, BH_FAT32_ISSUE_INVALID_DIR_ENTRY);
                continue;
            }
            if (size == 0U) {
                /* Nonzero first cluster with zero size: chain is allocated
                 * but not referenced by the size. Validate and flag it. */
                bool ce = false;
                uint32_t file_owner = ++ctx->next_owner;
                if (ctx->next_owner == 0U) {
                    ctx->next_owner = 1U;
                    file_owner = 1U;
                }
                ctx->chains++;
                ctx->rep->chains_checked++;
                chk_walk_chain(ctx, cluster, file_owner, 0U, false, &ce);
                if (!ce) {
                    chk_count_mismatch(ctx, false);
                    ctx->rep->recovery.potentially_recoverable_files++;
                }
                continue;
            }
            uint64_t expected64 = ((uint64_t)size +
                                   (uint64_t)ctx->vi.cluster_bytes - 1ULL) /
                                  (uint64_t)ctx->vi.cluster_bytes;
            if (expected64 == 0ULL ||
                expected64 > (uint64_t)ctx->max_steps) {
                if (expected64 > (uint64_t)ctx->max_steps) {
                    note_limit(ctx);
                } else {
                    chk_count_mismatch(ctx, true);
                }
                continue;
            }
            uint32_t file_owner = ++ctx->next_owner;
            if (ctx->next_owner == 0U) {
                ctx->next_owner = 1U;
                file_owner = 1U;
            }
            ctx->chains++;
            ctx->rep->chains_checked++;
            bool ce = false;
            chk_walk_chain(ctx, cluster, file_owner, (uint32_t)expected64,
                           false, &ce);
            if (ctx->limits_hit) {
                return;
            }
        }
    }
}

/* Compare backup boot sector with primary boot sector. */
static void chk_check_backup_boot(chk_ctx_t *ctx) {
    /* Primary boot sector is cached from mount; re-read it. */
    const uint8_t *primary = NULL;
    if (chk_read_sector(ctx, 0ULL, &primary) != BH_FAT32_OK) {
        note_io_error(ctx, 0U);
        return;
    }
    uint8_t primary_copy[512];
    uint32_t copy_len = ctx->vi.bytes_per_sector < 512U ?
                        ctx->vi.bytes_per_sector : 512U;
    memcpy(primary_copy, primary, copy_len);

    uint16_t backup = chk_rd16(primary_copy + 50U);
    if (backup == 0U || backup == 0xFFFFU) {
        backup = 6U;
    }
    if ((uint32_t)backup >= ctx->vi.reserved_sectors || backup == 0U) {
        return;
    }
    const uint8_t *bak = NULL;
    if (chk_read_sector(ctx, backup, &bak) != BH_FAT32_OK) {
        note_io_error(ctx, 0U);
        return;
    }
    if (memcmp(primary_copy, bak, copy_len) != 0) {
        ctx->rep->backup_boot_mismatch = true;
        note_issue(ctx, BH_FAT32_ISSUE_BACKUP_BOOT_MISMATCH);
        if (ctx->ws->recommend_repairs &&
            ctx->rep->recovery.proposed_repair_count <
                BH_FAT32_CHECK_MAX_PROPOSALS) {
            bh_fat32_repair_proposal_t *p =
                &ctx->rep->recovery.proposals[
                    ctx->rep->recovery.proposed_repair_count++];
            p->kind = BH_FAT32_REPAIR_SYNC_BACKUP_BOOT;
            p->cluster = 0U;
            p->secondary = backup;
            p->value = 0U;
        }
    }
}

static void chk_check_fat_mirrors(chk_ctx_t *ctx) {
    if (ctx->vi.fat_count < 2U) {
        return;
    }
    uint32_t bps = ctx->vi.bytes_per_sector;
    for (uint32_t s = 0U; s < ctx->vi.fat_size_sectors; s++) {
        uint64_t lba0 = (uint64_t)ctx->vi.reserved_sectors + (uint64_t)s;
        const uint8_t *sec0 = NULL;
        if (chk_read_sector(ctx, lba0, &sec0) != BH_FAT32_OK) {
            note_io_error(ctx, 0U);
            return;
        }
        /* Keep copy because next read reuses the shared sector buffer. */
        static uint8_t fat0_copy[4096];
        if (bps > sizeof(fat0_copy)) {
            note_limit(ctx);
            return;
        }
        memcpy(fat0_copy, sec0, bps);
        for (uint32_t copy = 1U; copy < ctx->vi.fat_count; copy++) {
            uint64_t lba = (uint64_t)ctx->vi.reserved_sectors +
                           (uint64_t)copy * (uint64_t)ctx->vi.fat_size_sectors +
                           (uint64_t)s;
            const uint8_t *sec = NULL;
            if (chk_read_sector(ctx, lba, &sec) != BH_FAT32_OK) {
                note_io_error(ctx, 0U);
                return;
            }
            if (memcmp(fat0_copy, sec, bps) != 0) {
                ctx->rep->mirror_mismatch_sectors++;
                note_issue(ctx, BH_FAT32_ISSUE_FAT_MIRROR_MISMATCH);
                if (ctx->ws->recommend_repairs &&
                    ctx->rep->recovery.proposed_repair_count <
                        BH_FAT32_CHECK_MAX_PROPOSALS) {
                    bh_fat32_repair_proposal_t *p =
                        &ctx->rep->recovery.proposals[
                            ctx->rep->recovery.proposed_repair_count++];
                    p->kind = BH_FAT32_REPAIR_SYNC_FAT_MIRROR_SECTOR;
                    p->cluster = 0U;
                    p->secondary = (uint32_t)lba;
                    p->value = 0U;
                }
            }
            if (ctx->rep->mirror_mismatch_sectors >= 64U) {
                /* Cap diagnostics but keep scanning other FAT sectors is not
                 * needed for correctness; report mismatch and stop. */
                return;
            }
        }
    }
}

static void chk_scan_fat(chk_ctx_t *ctx) {
    uint32_t used = 0U;
    uint32_t free_count = 0U;
    uint32_t orphans = 0U;
    bool can_track = (ctx->owner_cap >= ctx->vi.cluster_count);
    for (uint32_t c = 2U; c <= ctx->vi.cluster_count + 1U; c++) {
        uint32_t value = 0U;
        ctx->rep->clusters_checked++;
        bh_fat32_status_t st = chk_fat_entry(ctx, c, &value);
        if (st == BH_FAT32_ERR_IO || st == BH_FAT32_ERR_DEVICE_REMOVED) {
            note_io_error(ctx, 0U);
            return;
        }
        if (st != BH_FAT32_OK) {
            ctx->rep->invalid_fat_entries++;
            note_issue(ctx, BH_FAT32_ISSUE_INVALID_FAT_ENTRY);
            continue;
        }
        if (value == 0U) {
            free_count++;
            continue;
        }
        if (value == CHK_BAD_CLUSTER) {
            /* Bad cluster marker is valid but not free. */
            used++;
            continue;
        }
        if (!chk_fat_value_valid(ctx, value)) {
            ctx->rep->invalid_fat_entries++;
            note_issue(ctx, BH_FAT32_ISSUE_INVALID_FAT_ENTRY);
            used++;
            continue;
        }
        used++;
        if (can_track && !ctx->limits_hit &&
            ctx->owner[c - 2U] == 0U) {
            orphans++;
            if (ctx->ws->recommend_repairs &&
                ctx->rep->recovery.proposed_repair_count <
                    BH_FAT32_CHECK_MAX_PROPOSALS) {
                bh_fat32_repair_proposal_t *p =
                    &ctx->rep->recovery.proposals[
                        ctx->rep->recovery.proposed_repair_count++];
                p->kind = BH_FAT32_REPAIR_CLEAR_ORPHAN_CLUSTER;
                p->cluster = c;
                p->secondary = 0U;
                p->value = 0U;
            }
        }
    }
    ctx->rep->clusters_used = used;
    ctx->rep->clusters_free = free_count;
    ctx->rep->orphan_clusters = orphans;
    if (orphans > 0U) {
        note_issue(ctx, BH_FAT32_ISSUE_ORPHAN_CLUSTER);
        ctx->rep->recovery.orphaned_clusters = orphans;
    }
    if (ctx->vi.fsinfo_present && !ctx->limits_hit) {
        uint32_t declared = ctx->vi.fsinfo_free_clusters;
        if (declared != 0xFFFFFFFFU && declared != free_count) {
            ctx->rep->fsinfo_counter_mismatch = true;
            note_issue(ctx, BH_FAT32_ISSUE_FSINFO_COUNTER_MISMATCH);
            if (ctx->ws->recommend_repairs &&
                ctx->rep->recovery.proposed_repair_count <
                    BH_FAT32_CHECK_MAX_PROPOSALS) {
                bh_fat32_repair_proposal_t *p =
                    &ctx->rep->recovery.proposals[
                        ctx->rep->recovery.proposed_repair_count++];
                p->kind = BH_FAT32_REPAIR_UPDATE_FSINFO;
                p->cluster = 0U;
                p->secondary = 0U;
                p->value = free_count;
            }
        }
        uint32_t next = ctx->vi.fsinfo_next_free;
        if (next != 0xFFFFFFFFU &&
            (next < 2U || next > ctx->vi.cluster_count + 1U)) {
            ctx->rep->fsinfo_counter_mismatch = true;
            note_issue(ctx, BH_FAT32_ISSUE_FSINFO_COUNTER_MISMATCH);
        }
    }
}

static void chk_build_recovery_from_report(bh_fat32_check_report_t *rep) {
    bh_fat32_recovery_report_t *r = &rep->recovery;
    r->fat_mirror_disagreement =
        (rep->issues & BH_FAT32_ISSUE_FAT_MIRROR_MISMATCH) != 0U;
    r->incomplete_file_updates = rep->size_chain_mismatches;
    r->invalid_directory_references =
        rep->invalid_dir_entries + rep->invalid_root_refs;
    r->allocation_counter_incorrect = rep->fsinfo_counter_mismatch;
    r->orphaned_clusters = rep->orphan_clusters;
    r->manual_repair_required =
        r->orphaned_clusters != 0U || r->fat_mirror_disagreement ||
        r->incomplete_file_updates != 0U ||
        r->invalid_directory_references != 0U ||
        r->allocation_counter_incorrect ||
        rep->backup_boot_mismatch ||
        rep->cyclic_chains != 0U || rep->cross_linked_chains != 0U ||
        rep->duplicate_names != 0U ||
        rep->invalid_fat_entries != 0U;
}

bh_fat32_status_t bh_fat32_check(const bh_fat32_check_workspace_t *workspace,
                                 bh_fat32_check_report_t *out_report) {
    if (out_report) {
        memset(out_report, 0, sizeof(*out_report));
    }
    if (!workspace || !out_report || !workspace->volume ||
        !workspace->sector_buf || workspace->sector_buf_size < 512U) {
        return BH_FAT32_ERR_INVALID_ARGUMENT;
    }
    uint32_t vol_bs = bh_volume_block_size(workspace->volume);
    if (vol_bs == 0U || workspace->sector_buf_size < vol_bs) {
        return BH_FAT32_ERR_LIMIT_EXCEEDED;
    }

    /* Mount validates the primary BPB geometry and root cluster reference. */
    bh_fat32_t mount_fs;
    bh_fat32_status_t mst = bh_fat32_mount(&mount_fs, workspace->volume,
                                           workspace->sector_buf,
                                           workspace->sector_buf_size);
    if (mst != BH_FAT32_OK) {
        if (mst == BH_FAT32_ERR_IO || mst == BH_FAT32_ERR_DEVICE_REMOVED) {
            out_report->result = BH_FAT32_CHECK_IO_ERROR;
            out_report->issues |= BH_FAT32_ISSUE_INVALID_BOOT_GEOMETRY;
            out_report->complete = false;
        } else {
            out_report->result = BH_FAT32_CHECK_CORRUPT;
            out_report->issues |= BH_FAT32_ISSUE_INVALID_BOOT_GEOMETRY;
            out_report->complete = true;
        }
        return BH_FAT32_OK;
    }
    bh_fat32_volume_info_t vi;
    bh_fat32_status_t ist = bh_fat32_get_volume_info(&mount_fs, &vi);
    bh_fat32_unmount(&mount_fs);
    if (ist != BH_FAT32_OK) {
        out_report->result = BH_FAT32_CHECK_IO_ERROR;
        out_report->complete = false;
        return BH_FAT32_OK;
    }

    chk_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.ws = workspace;
    ctx.vi = vi;
    ctx.rep = out_report;
    ctx.owner = workspace->cluster_owner;
    ctx.owner_cap = workspace->cluster_owner ? workspace->cluster_capacity : 0U;
    ctx.hashes = workspace->name_hashes;
    ctx.hash_cap = workspace->name_hashes ? workspace->name_hash_capacity : 0U;
    ctx.max_dirs = workspace->max_directories ? workspace->max_directories :
                   CHK_DEFAULT_DIRS;
    ctx.max_chains = workspace->max_chains ? workspace->max_chains :
                     CHK_DEFAULT_CHAINS;
    ctx.max_entries = workspace->max_dir_entries ? workspace->max_dir_entries :
                      CHK_DEFAULT_ENTRIES;
    ctx.max_depth = workspace->max_depth ? workspace->max_depth :
                    CHK_DEFAULT_DEPTH;
    ctx.max_steps = workspace->max_chain_steps ?
                    workspace->max_chain_steps : vi.cluster_count;
    if (ctx.max_steps == 0U || ctx.max_steps > vi.cluster_count) {
        ctx.max_steps = vi.cluster_count;
    }
    if (ctx.owner_cap > 0U) {
        memset(ctx.owner, 0, (size_t)(ctx.owner_cap > vi.cluster_count ?
                                           vi.cluster_count : ctx.owner_cap) *
                                      sizeof(uint32_t));
    }
    if (ctx.owner_cap < vi.cluster_count) {
        ctx.incomplete_coverage = true;
    }

    chk_check_backup_boot(&ctx);
    if (ctx.io_error) {
        goto finish;
    }
    chk_check_fat_mirrors(&ctx);
    if (ctx.io_error) {
        goto finish;
    }

    chk_scan_directory(&ctx, vi.root_cluster, 0U, true, 0U);
    if (ctx.io_error) {
        goto finish;
    }

    /* Orphan and allocation-counter scan requires complete traversal and full
     * cluster tracking. When a limit stopped us, do not infer orphans. */
    if (!ctx.limits_hit && !ctx.incomplete_coverage) {
        chk_scan_fat(&ctx);
    } else if (!ctx.limits_hit && ctx.incomplete_coverage) {
        /* Still check allocation counter and invalid entries across the FAT;
         * orphan inference is skipped because coverage is partial. */
        uint32_t saved = ctx.owner_cap;
        ctx.owner_cap = 0U;
        /* Scan counts but no orphan marking (owner_cap=0 causes no marking but
         * can_track is false because owner_cap < cluster_count). */
        chk_scan_fat(&ctx);
        ctx.owner_cap = saved;
    }

finish:
    out_report->complete = !ctx.limits_hit && !ctx.incomplete_coverage &&
                           !ctx.io_error;
    if (ctx.io_error) {
        out_report->result = BH_FAT32_CHECK_IO_ERROR;
    } else if (ctx.corrupt) {
        out_report->result = BH_FAT32_CHECK_CORRUPT;
    } else if (ctx.limits_hit) {
        out_report->result = BH_FAT32_CHECK_RESOURCE_LIMIT;
    } else if (ctx.incomplete_coverage) {
        out_report->result = BH_FAT32_CHECK_INCOMPLETE_SCAN;
    } else if (ctx.degraded) {
        out_report->result = BH_FAT32_CHECK_DEGRADED;
    } else {
        out_report->result = BH_FAT32_CHECK_CLEAN;
    }
    chk_build_recovery_from_report(out_report);
    return BH_FAT32_OK;
}

void bh_fat32_check_recovery(const bh_fat32_check_report_t *report,
                             bh_fat32_recovery_report_t *out_recovery) {
    if (!out_recovery) {
        return;
    }
    if (!report) {
        memset(out_recovery, 0, sizeof(*out_recovery));
        return;
    }
    *out_recovery = report->recovery;
}

const char *bh_fat32_check_result_name(bh_fat32_check_result_t result) {
    switch (result) {
    case BH_FAT32_CHECK_CLEAN:
        return "CLEAN";
    case BH_FAT32_CHECK_CORRUPT:
        return "CORRUPT";
    case BH_FAT32_CHECK_DEGRADED:
        return "DEGRADED";
    case BH_FAT32_CHECK_INCOMPLETE_SCAN:
        return "INCOMPLETE_SCAN";
    case BH_FAT32_CHECK_IO_ERROR:
        return "IO_ERROR";
    case BH_FAT32_CHECK_RESOURCE_LIMIT:
        return "RESOURCE_LIMIT";
    default:
        return "UNKNOWN";
    }
}

#endif /* BH_STORAGE_ENABLE_FAT32_CHECK && BH_STORAGE_ENABLE_FAT32 */
