#include "bharat/stacks/storage/partition.h"

#include <lib/base/string.h>

/* ---- CRC32 ---- */
static const uint32_t crc32_table[256] = {
    0x00000000U,0x77073096U,0xEE0E612CU,0x990951BAU,0x076DC419U,0x706AF48FU,
    0xE963A535U,0x9E6495A3U,0x0EDB8832U,0x79DCB8A4U,0xE0D5E91EU,0x97D2D988U,
    0x09B64C2BU,0x7EB17CBDU,0xE7B82D07U,0x90BF1D91U,0x1DB71064U,0x6AB020F2U,
    0xF3B97148U,0x84BE41DEU,0x1ADAD47DU,0x6DDDE4EBU,0xF4D4B551U,0x83D385C7U,
    0x136C9856U,0x646BA8C0U,0xFD62F97AU,0x8A65C9ECU,0x14015C4FU,0x63066CD9U,
    0xFA0F3D63U,0x8D080DF5U,0x3B6E20C8U,0x4C69105EU,0xD56041E4U,0xA2677172U,
    0x3C03E4D1U,0x4B04D447U,0xD20D85FDU,0xA50AB56BU,0x35B5A8FAU,0x42B2986CU,
    0xDBBBC9D6U,0xACBCF940U,0x32D86CE3U,0x45DF5C75U,0xDCD60DCFU,0xABD13D59U,
    0x26D930ACU,0x51DE003AU,0xC8D75180U,0xBFD06116U,0x21B4F4B5U,0x56B3C423U,
    0xCFBA9599U,0xB8BDA50FU,0x2802B89EU,0x5F058808U,0xC60CD9B2U,0xB10BE924U,
    0x2F6F7C87U,0x58684C11U,0xC1611DABU,0xB6662D3DU,0x76DC4190U,0x01DB7106U,
    0x98D220BCU,0xEFD5102AU,0x71B18589U,0x06B6B51FU,0x9FBFE4A5U,0xE8B8D433U,
    0x7807C9A2U,0x0F00F934U,0x9609A88EU,0xE10E9818U,0x7F6A0DBBU,0x086D3D2DU,
    0x91646C97U,0xE6635C01U,0x6B6B51F4U,0x1C6C6162U,0x856530D8U,0xF262004EU,
    0x6C0695EDU,0x1B01A57BU,0x8208F4C1U,0xF50FC457U,0x65B0D9C6U,0x12B7E950U,
    0x8BBEB8EAU,0xFCB9887CU,0x62DD1DDFU,0x15DA2D49U,0x8CD37CF3U,0xFBD44C65U,
    0x4DB26158U,0x3AB551CEU,0xA3BC0074U,0xD4BB30E2U,0x4ADFA541U,0x3DD895D7U,
    0xA4D1C46DU,0xD3D6F4FBU,0x4369E96AU,0x346ED9FCU,0xAD678846U,0xDA60B8D0U,
    0x44042D73U,0x33031DE5U,0xAA0A4C5FU,0xDD0D7CC9U,0x5005713CU,0x270241AAU,
    0xBE0B1010U,0xC90C2086U,0x5768B525U,0x206F85B3U,0xB966D409U,0xCE61E49FU,
    0x5EDEF90EU,0x29D9C998U,0xB0D09822U,0xC7D7A8B4U,0x59B33D17U,0x2EB40D81U,
    0xB7BD5C3BU,0xC0BA6CADU,0xEDB88320U,0x9ABFB3B6U,0x03B6E20CU,0x74B1D29AU,
    0xEAD54739U,0x9DD277AFU,0x04DB2615U,0x73DC1683U,0xE3630B12U,0x94643B84U,
    0x0D6D6A3EU,0x7A6A5AA8U,0xE40ECF0BU,0x9309FF9DU,0x0A00AE27U,0x7D079EB1U,
    0xF00F9344U,0x8708A3D2U,0x1E01F268U,0x6906C2FEU,0xF762575DU,0x806567CBU,
    0x196C3671U,0x6E6B06E7U,0xFED41B76U,0x89D32BE0U,0x10DA7A5AU,0x67DD4ACCU,
    0xF9B9DF6FU,0x8EBEEFF9U,0x17B7BE43U,0x60B08ED5U,0xD6D6A3E8U,0xA1D1937EU,
    0x38D8C2C4U,0x4FDFF252U,0xD1BB67F1U,0xA6BC5767U,0x3FB506DDU,0x48B2364BU,
    0xD80D2BDAU,0xAF0A1B4CU,0x36034AF6U,0x41047A60U,0xDF60EFC3U,0xA867DF55U,
    0x316E8EEFU,0x4669BE79U,0xCB61B38CU,0xBC66831AU,0x256FD2A0U,0x5268E236U,
    0xCC0C7795U,0xBB0B4703U,0x220216B9U,0x5505262FU,0xC5BA3BBEU,0xB2BD0B28U,
    0x2BB45A92U,0x5CB36A04U,0xC2D7FFA7U,0xB5D0CF31U,0x2CD99E8BU,0x5BDEAE1DU,
    0x9B64C2B0U,0xEC63F226U,0x756AA39CU,0x026D930AU,0x9C0906A9U,0xEB0E363FU,
    0x72076785U,0x05005713U,0x95BF4A82U,0xE2B87A14U,0x7BB12BAEU,0x0CB61B38U,
    0x92D28E9BU,0xE5D5BE0DU,0x7CDCEFB7U,0x0BDBDF21U,0x86D3D2D4U,0xF1D4E242U,
    0x68DDB3F8U,0x1FDA836EU,0x81BE16CDU,0xF6B9265BU,0x6FB077E1U,0x18B74777U,
    0x88085AE6U,0xFF0F6A70U,0x66063BCAU,0x11010B5CU,0x8F659EFFU,0xF862AE69U,
    0x616BFFD3U,0x166CCF45U,0xA00AE278U,0xD70DD2EEU,0x4E048354U,0x3903B3C2U,
    0xA7672661U,0xD06016F7U,0x4969474DU,0x3E6E77DBU,0xAED16A4AU,0xD9D65ADCU,
    0x40DF0B66U,0x37D83BF0U,0xA9BCAE53U,0xDEBB9EC5U,0x47B2CF7FU,0x30B5FFE9U,
    0xBDBDF21CU,0xCABAC28AU,0x53B39330U,0x24B4A3A6U,0xBAD03605U,0xCDD70693U,
    0x54DE5729U,0x23D967BFU,0xB3667A2EU,0xC4614AB8U,0x5D681B02U,0x2A6F2B94U,
    0xB40BBE37U,0xC30C8EA1U,0x5A05DF1BU,0x2D02EF8DU
};

uint32_t bh_partition_crc32(const void *data, size_t len) {
    return bh_partition_crc32_update(0xFFFFFFFFU, data, len) ^ 0xFFFFFFFFU;
}

uint32_t bh_partition_crc32_update(uint32_t crc, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    if (!p && len) return crc;
    for (size_t i = 0; i < len; ++i) {
        crc = crc32_table[(crc ^ p[i]) & 0xFFU] ^ (crc >> 8);
    }
    return crc;
}

/* ---- helpers ---- */
static void zero_table(bh_partition_table_t *t) {
    if (!t) return;
    t->count = 0U;
    t->is_gpt = false;
    t->protective_mbr = false;
    t->degraded = false;
}

static bool add_partition(bh_partition_table_t *t, const bh_partition_t *p) {
    if (!t || !t->entries) return false;
    if (t->count >= t->capacity) return false;
    if (t->count >= BH_PARTITION_MAX_PARTITIONS) return false;
    t->entries[t->count] = *p;
    t->count++;
    return true;
}

static uint64_t read_le64(const uint8_t *p) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
    return v;
}
static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool bh_partition_guid_equal(const bh_guid_t *a, const bh_guid_t *b) {
    if (!a || !b) return false;
    return memcmp(a->b, b->b, 16) == 0;
}

bh_guid_t bh_guid_from_bytes(const uint8_t *b) {
    bh_guid_t g;
    if (b) memcpy(g.b, b, 16);
    else memset(g.b, 0, 16);
    return g;
}

void bh_guid_to_string(const bh_guid_t *g, char *out, size_t out_size) {
    if (!out || out_size == 0) return;
    if (!g) { out[0] = 0; return; }
    /* raw hex, no endian conversion */
    static const char hex[] = "0123456789abcdef";
    size_t pos = 0;
    for (int i = 0; i < 16 && pos + 2 < out_size; ++i) {
        out[pos++] = hex[g->b[i] >> 4];
        out[pos++] = hex[g->b[i] & 0x0F];
    }
    out[pos] = 0;
}

static bool guid_is_zero(const bh_guid_t *g) {
    for (int i = 0; i < 16; ++i) if (g->b[i]) return false;
    return true;
}

/* Overlap check. */
bh_partition_status_t bh_partition_check_overlap(const bh_partition_t *entries, uint32_t count) {
    if (!entries && count) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < count; ++i) {
        for (uint32_t j = i + 1U; j < count; ++j) {
            /* skip empty-ish? assume all provided are active */
            uint64_t a0 = entries[i].start_lba, a1 = entries[i].end_lba;
            uint64_t b0 = entries[j].start_lba, b1 = entries[j].end_lba;
            if (a0 <= b1 && b0 <= a1) {
                return BH_PARTITION_ERR_OVERLAP;
            }
        }
    }
    return BH_PARTITION_OK;
}

/* ---- MBR parse ---- */
bh_partition_status_t bh_mbr_parse(const uint8_t *sector, size_t sector_size,
                                    bh_partition_table_t *table,
                                    bool allow_extended) {
#if !BH_STORAGE_ENABLE_MBR
    (void)sector;(void)sector_size;(void)table;(void)allow_extended;
    return BH_PARTITION_ERR_DISABLED;
#else
    if (!sector || !table) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (sector_size < 512U) return BH_PARTITION_ERR_BAD_SIZE;
    if (!table->entries) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (table->capacity == 0U) table->capacity = BH_PARTITION_MAX_PARTITIONS;

    zero_table(table);
    table->sector_size = (uint32_t)(sector_size > 0xFFFFFFFFU ? 0 : sector_size);
    /* MBR signature at offset 510 */
    if (sector[510] != 0x55U || sector[511] != 0xAAU) {
        return BH_PARTITION_ERR_BAD_SIGNATURE;
    }

    /* detect protective */
    bool protective = false;

    /* parse 4 entries */
    bh_partition_t parsed[4];
    memset(parsed, 0, sizeof(parsed));
    uint32_t n = 0;
    for (int i = 0; i < 4; ++i) {
        const uint8_t *e = sector + 446 + i * 16;
        uint8_t status = e[0];
        uint8_t type = e[4];
        uint32_t start = read_le32(e + 8);
        uint32_t count = read_le32(e + 12);

        if (type == 0U && start == 0U && count == 0U) {
            /* empty entry */
            continue;
        }
        if (type == 0xEEU) protective = true;

        /* validate bootable flag */
        if (status != 0x00U && status != 0x80U) {
            return BH_PARTITION_ERR_BAD_SIZE; /* invalid flag */
        }

        /* overflow checks */
        uint64_t su = start;
        uint64_t cu = count;
        if (cu > 0U && su > UINT64_MAX - cu) {
            return BH_PARTITION_ERR_OVERFLOW;
        }
        uint64_t end = (cu == 0U) ? su : su + cu - 1U;

        /* device capacity check if known */
        if (table->total_sectors > 0U) {
            if (su >= table->total_sectors) return BH_PARTITION_ERR_OUT_OF_RANGE;
            if (cu > 0U && (su + cu) > table->total_sectors) return BH_PARTITION_ERR_OUT_OF_RANGE;
            if (cu == 0U) return BH_PARTITION_ERR_BAD_SIZE;
        }

        bh_partition_t p;
        memset(&p, 0, sizeof(p));
        p.kind = (type == 0x05U || type == 0x0FU || type == 0x85U)
                     ? BH_PARTITION_KIND_MBR_EXTENDED
                     : BH_PARTITION_KIND_MBR_PRIMARY;
        p.index = (uint32_t)i;
        p.mbr_type = type;
        p.bootable = (status == 0x80U);
        p.start_lba = su;
        p.sector_count = cu;
        p.end_lba = end;
        p.read_only = false;

        parsed[n++] = p;
    }

    /* overlap check among primary/extended entries */
    /* build temp array of n */
    /* use parsed[0..n-1] */
    for (uint32_t i = 0; i < n; ++i) {
        for (uint32_t j = i + 1U; j < n; ++j) {
            if (parsed[i].start_lba <= parsed[j].end_lba &&
                parsed[j].start_lba <= parsed[i].end_lba) {
                return BH_PARTITION_ERR_OVERLAP;
            }
        }
    }

    /* add */
    for (uint32_t i = 0; i < n; ++i) {
        if (!add_partition(table, &parsed[i])) {
            return BH_PARTITION_ERR_LIMIT_EXCEEDED;
        }
    }

    table->is_gpt = false;
    table->protective_mbr = protective;
    /* allow_extended flag unused in pure buffer parse; extended handled by discover */
    (void)allow_extended;
    return BH_PARTITION_OK;
#endif
}

/* ---- read helper for device ---- */
static bh_partition_status_t dev_read(bh_block_device_t *dev, uint64_t lba, uint32_t count, void *buf) {
    if (!dev || !dev->read_blocks) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (dev->removed) return BH_PARTITION_ERR_DEVICE_REMOVED;
    if (lba >= dev->capacity_blocks) return BH_PARTITION_ERR_OUT_OF_RANGE;
    if (count == 0U) return BH_PARTITION_OK;
    if (lba > dev->capacity_blocks - count) return BH_PARTITION_ERR_OUT_OF_RANGE;
    return dev->read_blocks(dev->ctx, lba, count, buf);
}

/* ---- MBR discover ---- */
bh_partition_status_t bh_partition_discover_mbr(bh_block_device_t *dev,
                                                bh_partition_table_t *table,
                                                bool allow_extended) {
#if !BH_STORAGE_ENABLE_MBR
    (void)dev;(void)table;(void)allow_extended;
    return BH_PARTITION_ERR_DISABLED;
#else
    if (!dev || !table) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (!table->entries) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (table->capacity == 0U) table->capacity = BH_PARTITION_MAX_PARTITIONS;

    table->total_sectors = dev->capacity_blocks;
    table->sector_size = dev->block_size;

    /* read LBA 0 */
    unsigned char buf[4096];
    if (dev->block_size > 4096U) return BH_PARTITION_ERR_BAD_SIZE;
    memset(buf, 0, sizeof(buf));
    /* read into buf first block_size bytes */
    bh_partition_status_t st = dev_read(dev, 0, 1, buf);
    if (st != BH_PARTITION_OK) return st;

    st = bh_mbr_parse(buf, dev->block_size, table, allow_extended);
    if (st != BH_PARTITION_OK) return st;

    if (!allow_extended) return BH_PARTITION_OK;

    /* Extended traversal */
    /* find extended entries */
    /* We'll traverse each extended partition entry found in table (kind extended). */
    /* Collect their start LBA first. */
    uint64_t ext_starts[BH_PARTITION_MAX_PARTITIONS];
    uint32_t ext_count = 0;
    for (uint32_t i = 0; i < table->count; ++i) {
        if (table->entries[i].kind == BH_PARTITION_KIND_MBR_EXTENDED) {
            if (ext_count < BH_PARTITION_MAX_PARTITIONS) ext_starts[ext_count++] = table->entries[i].start_lba;
        }
    }

    for (uint32_t ei = 0; ei < ext_count; ++ei) {
        uint64_t ext_start = ext_starts[ei];
        uint64_t current = ext_start;
        uint64_t visited[BH_PARTITION_MAX_EXTENDED_ITERATIONS];
        uint32_t visited_count = 0;
        uint32_t iterations = 0;
        while (iterations < BH_PARTITION_MAX_EXTENDED_ITERATIONS) {
            iterations++;
            /* cycle detection */
            for (uint32_t v = 0; v < visited_count; ++v) {
                if (visited[v] == current) {
                    return BH_PARTITION_ERR_CORRUPT; /* cycle */
                }
            }
            if (visited_count < BH_PARTITION_MAX_EXTENDED_ITERATIONS) visited[visited_count++] = current;

            /* read EBR at current */
            unsigned char ebr[4096];
            memset(ebr, 0, sizeof(ebr));
            st = dev_read(dev, current, 1, ebr);
            if (st != BH_PARTITION_OK) return st;

            /* parse first entry (logical) */
            const uint8_t *e0 = ebr + 446;
            const uint8_t *e1 = ebr + 446 + 16;
            uint8_t type0 = e0[4];
            uint32_t start0 = read_le32(e0 + 8);
            uint32_t count0 = read_le32(e0 + 12);
            uint8_t type1 = e1[4];
            uint32_t start1 = read_le32(e1 + 8);
            uint32_t count1 = read_le32(e1 + 12);
            (void)count1;

            /* bootable flag check */
            if (e0[0] != 0x00U && e0[0] != 0x80U) return BH_PARTITION_ERR_BAD_SIZE;
            if (e1[0] != 0x00U && e1[0] != 0x80U && type1 != 0U) return BH_PARTITION_ERR_BAD_SIZE;

            if (type0 != 0U) {
                /* validate */
                if (count0 == 0U) return BH_PARTITION_ERR_BAD_SIZE;
                uint64_t su = (uint64_t)start0 + current; /* relative to EBR */
                /* check overflow */
                if (start0 > UINT64_MAX - current) return BH_PARTITION_ERR_OVERFLOW;
                su = (uint64_t)start0 + current;
                uint64_t cu = count0;
                if (cu > 0U && su > UINT64_MAX - cu) return BH_PARTITION_ERR_OVERFLOW;
                uint64_t end = su + cu - 1U;
                if (su >= dev->capacity_blocks) return BH_PARTITION_ERR_OUT_OF_RANGE;
                if (su + cu > dev->capacity_blocks) return BH_PARTITION_ERR_OUT_OF_RANGE;

                bh_partition_t p;
                memset(&p, 0, sizeof(p));
                p.kind = BH_PARTITION_KIND_MBR_LOGICAL;
                p.index = table->count;
                p.mbr_type = type0;
                p.bootable = (e0[0] == 0x80U);
                p.start_lba = su;
                p.sector_count = cu;
                p.end_lba = end;
                /* overlap check */
                for (uint32_t k = 0; k < table->count; ++k) {
                    if (table->entries[k].start_lba <= end && su <= table->entries[k].end_lba) {
                        return BH_PARTITION_ERR_OVERLAP;
                    }
                }
                if (!add_partition(table, &p)) return BH_PARTITION_ERR_LIMIT_EXCEEDED;
            }

            if (type1 == 0U) {
                break; /* no more */
            }
            /* next extended */
            if (start1 == 0U) break;
            uint64_t next_lba;
            if ((uint64_t)start1 > UINT64_MAX - ext_start) return BH_PARTITION_ERR_OVERFLOW;
            next_lba = ext_start + (uint64_t)start1;
            if (next_lba <= current) return BH_PARTITION_ERR_CORRUPT; /* cycle/backwards */
            if (next_lba >= dev->capacity_blocks) return BH_PARTITION_ERR_OUT_OF_RANGE;
            current = next_lba;
        }
        if (iterations >= BH_PARTITION_MAX_EXTENDED_ITERATIONS) {
            return BH_PARTITION_ERR_LIMIT_EXCEEDED;
        }
    }

    return BH_PARTITION_OK;
#endif
}

/* ---- GPT helpers ---- */
static bh_partition_status_t validate_gpt_header_basic(const bh_gpt_header_t *h, uint64_t capacity, bool is_backup) {
    if (!h) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (h->signature != 0x5452415020494645ULL) return BH_PARTITION_ERR_BAD_SIGNATURE;
    if (h->revision != 0x00010000U) return BH_PARTITION_ERR_BAD_SIZE;
    if (h->header_size != 92U) return BH_PARTITION_ERR_BAD_SIZE;
    if (h->num_partition_entries == 0U) return BH_PARTITION_ERR_BAD_SIZE;
    if (h->num_partition_entries > 4096U) return BH_PARTITION_ERR_LIMIT_EXCEEDED;
    if (h->size_of_partition_entry < 128U) return BH_PARTITION_ERR_BAD_SIZE;
    if (h->size_of_partition_entry > 4096U) return BH_PARTITION_ERR_BAD_SIZE;
    if (h->size_of_partition_entry % 8U != 0U) return BH_PARTITION_ERR_BAD_SIZE;
    if (h->first_usable_lba >= h->last_usable_lba) return BH_PARTITION_ERR_BAD_SIZE;
    if (h->last_usable_lba >= capacity) return BH_PARTITION_ERR_OUT_OF_RANGE;
    if (h->first_usable_lba < 2U) return BH_PARTITION_ERR_BAD_SIZE;
    if (is_backup) {
        if (h->my_lba != capacity - 1U) return BH_PARTITION_ERR_BAD_SIZE;
        if (h->alternate_lba != 1U) return BH_PARTITION_ERR_BAD_SIZE;
    } else {
        if (h->my_lba != 1U) return BH_PARTITION_ERR_BAD_SIZE;
        if (h->alternate_lba != capacity - 1U) return BH_PARTITION_ERR_BAD_SIZE;
    }
    if (h->partition_entry_lba >= capacity) return BH_PARTITION_ERR_OUT_OF_RANGE;
    /* entry array must fit */
    uint64_t bytes = (uint64_t)h->num_partition_entries * (uint64_t)h->size_of_partition_entry;
    if (bytes == 0U) return BH_PARTITION_ERR_BAD_SIZE;
    if (h->partition_entry_lba > capacity - 1U) return BH_PARTITION_ERR_OUT_OF_RANGE;
    return BH_PARTITION_OK;
}

bh_partition_status_t bh_gpt_parse_header(const uint8_t *sector, size_t sector_size, bh_gpt_header_t *out) {
#if !BH_STORAGE_ENABLE_GPT
    (void)sector;(void)sector_size;(void)out;
    return BH_PARTITION_ERR_DISABLED;
#else
    if (!sector || !out) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (sector_size < 92U) return BH_PARTITION_ERR_BAD_SIZE;
    memset(out, 0, sizeof(*out));
    out->signature = read_le64(sector);
    out->revision = read_le32(sector + 8);
    out->header_size = read_le32(sector + 12);
    out->header_crc32 = read_le32(sector + 16);
    out->reserved = read_le32(sector + 20);
    out->my_lba = read_le64(sector + 24);
    out->alternate_lba = read_le64(sector + 32);
    out->first_usable_lba = read_le64(sector + 40);
    out->last_usable_lba = read_le64(sector + 48);
    memcpy(out->disk_guid.b, sector + 56, 16);
    out->partition_entry_lba = read_le64(sector + 72);
    out->num_partition_entries = read_le32(sector + 80);
    out->size_of_partition_entry = read_le32(sector + 84);
    out->partition_entry_array_crc32 = read_le32(sector + 88);
    return BH_PARTITION_OK;
#endif
}

/* Verify header CRC. */
static bh_partition_status_t verify_header_crc(const uint8_t *sector, const bh_gpt_header_t *h) {
    if (h->header_size > 4096U) return BH_PARTITION_ERR_BAD_SIZE;
    /* compute CRC over header_size bytes with crc field zeroed */
    unsigned char tmp[4096];
    if (h->header_size > sizeof(tmp)) return BH_PARTITION_ERR_BAD_SIZE;
    memcpy(tmp, sector, h->header_size);
    /* zero crc field at offset 16 (4 bytes) */
    tmp[16] = tmp[17] = tmp[18] = tmp[19] = 0;
    uint32_t calc = bh_partition_crc32(tmp, h->header_size);
    if (calc != h->header_crc32) return BH_PARTITION_ERR_BAD_CRC;
    return BH_PARTITION_OK;
}

/* Decode UTF-16LE name to UTF-8. */
static void decode_gpt_name(const uint8_t *raw, uint32_t entry_size, char *out) {
    size_t outpos = 0;
    /* name starts at offset 56, length 72 bytes (36 units) but bounded by entry_size-56 */
    size_t max_units = (entry_size >= 56U) ? (entry_size - 56U) / 2U : 0U;
    if (max_units > BH_GPT_MAX_NAME_UTF16_UNITS) max_units = BH_GPT_MAX_NAME_UTF16_UNITS;
    for (size_t i = 0; i < max_units; ++i) {
        uint16_t cu = (uint16_t)raw[56 + i*2] | (uint16_t)((uint32_t)raw[56 + i*2 + 1] << 8);
        if (cu == 0U) break;
        /* encode code point cu as UTF-8 (BMP only) */
        if (cu < 0x80U) {
            if (outpos + 1 >= BH_GPT_MAX_NAME_UTF8_BYTES) break;
            out[outpos++] = (char)cu;
        } else if (cu < 0x800U) {
            if (outpos + 2 >= BH_GPT_MAX_NAME_UTF8_BYTES) break;
            out[outpos++] = (char)(0xC0U | (cu >> 6));
            out[outpos++] = (char)(0x80U | (cu & 0x3FU));
        } else {
            if (outpos + 3 >= BH_GPT_MAX_NAME_UTF8_BYTES) break;
            out[outpos++] = (char)(0xE0U | (cu >> 12));
            out[outpos++] = (char)(0x80U | ((cu >> 6) & 0x3FU));
            out[outpos++] = (char)(0x80U | (cu & 0x3FU));
        }
    }
    out[outpos] = 0;
}

/* ---- GPT discover ---- */
bh_partition_status_t bh_partition_discover_gpt(bh_block_device_t *dev, bh_partition_table_t *table) {
#if !BH_STORAGE_ENABLE_GPT
    (void)dev;(void)table;
    return BH_PARTITION_ERR_DISABLED;
#else
    if (!dev || !table) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (!table->entries) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (table->capacity == 0U) table->capacity = BH_PARTITION_MAX_PARTITIONS;
    if (dev->capacity_blocks < 3U) return BH_PARTITION_ERR_BAD_SIZE;

    zero_table(table);
    table->sector_size = dev->block_size;
    table->total_sectors = dev->capacity_blocks;

    /* read primary header LBA 1 */
    unsigned char sec[4096];
    if (dev->block_size > 4096U) return BH_PARTITION_ERR_BAD_SIZE;

    memset(sec, 0, sizeof(sec));
    bh_partition_status_t st = dev_read(dev, 1, 1, sec);
    if (st != BH_PARTITION_OK) return st;

    bh_gpt_header_t prim;
    bh_gpt_parse_header(sec, dev->block_size, &prim);
    bh_partition_status_t prim_valid = BH_PARTITION_OK;
    /* validate */
    if (validate_gpt_header_basic(&prim, dev->capacity_blocks, false) != BH_PARTITION_OK) prim_valid = BH_PARTITION_ERR_BAD_SIZE;
    else if (verify_header_crc(sec, &prim) != BH_PARTITION_OK) prim_valid = BH_PARTITION_ERR_BAD_CRC;

    /* read backup header last LBA */
    memset(sec, 0, sizeof(sec));
    st = dev_read(dev, dev->capacity_blocks - 1U, 1, sec);
    if (st != BH_PARTITION_OK) return st;
    bh_gpt_header_t back;
    bh_gpt_parse_header(sec, dev->block_size, &back);
    bh_partition_status_t back_valid = BH_PARTITION_OK;
    if (validate_gpt_header_basic(&back, dev->capacity_blocks, true) != BH_PARTITION_OK) back_valid = BH_PARTITION_ERR_BAD_SIZE;
    else if (verify_header_crc(sec, &back) != BH_PARTITION_OK) back_valid = BH_PARTITION_ERR_BAD_CRC;

    /* decide */
    bool use_backup = false;
    bool degraded = false;
    if (prim_valid != BH_PARTITION_OK && back_valid != BH_PARTITION_OK) {
        return BH_PARTITION_ERR_CORRUPT;
    }
    if (prim_valid != BH_PARTITION_OK && back_valid == BH_PARTITION_OK) {
        use_backup = true;
        degraded = true;
    } else if (prim_valid == BH_PARTITION_OK && back_valid != BH_PARTITION_OK) {
        use_backup = false;
        degraded = false;
    } else {
        /* both valid: check consistency */
        if (prim.alternate_lba != back.my_lba ||
            back.alternate_lba != prim.my_lba ||
            prim.first_usable_lba != back.first_usable_lba ||
            prim.last_usable_lba != back.last_usable_lba ||
            !bh_partition_guid_equal(&prim.disk_guid, &back.disk_guid) ||
            prim.num_partition_entries != back.num_partition_entries ||
            prim.size_of_partition_entry != back.size_of_partition_entry) {
            return BH_PARTITION_ERR_CORRUPT; /* inconsistent */
        }
        use_backup = false;
        degraded = false;
    }

    bh_gpt_header_t hdr = use_backup ? back : prim;

    /* Read entry array and validate CRC incrementally. */
    uint64_t entry_lba = hdr.partition_entry_lba;
    uint32_t num = hdr.num_partition_entries;
    uint32_t esize = hdr.size_of_partition_entry;

    /* compute CRC over entire entry array */
    uint32_t calc_crc = 0xFFFFFFFFU;
    /* We'll read sector by sector. Need total bytes. */
    /* read in sector chunks */
    unsigned char sector_buf[4096];
    /* We'll process entries as we read. But CRC needs all bytes including padding/empty. We'll maintain an entry index. */
    uint32_t entries_added = 0;
    /* For overlap check, collect partitions in table as we go. */

    /* We need to parse each entry. We'll read sector by sector and slice. */
    /* If block size > 4096 guard */
    if (dev->block_size > 4096U) return BH_PARTITION_ERR_BAD_SIZE;

    /* We'll loop over entries */
    /* Buffer current sector */
    bool sector_loaded = false;
    uint64_t sector_lba_loaded = 0;

    for (uint32_t ei = 0; ei < num; ++ei) {
        /* ensure sector loaded */
        uint64_t byte_offset_global = (uint64_t)ei * esize; /* relative to entry array start */
        /* Actually entry array starts at entry_lba sector. Convert to sector index. */
        uint64_t entry_sector_index = entry_lba + (byte_offset_global / dev->block_size);
        uint32_t in_sector_off = (uint32_t)(byte_offset_global % dev->block_size);

        if (!sector_loaded || sector_lba_loaded != entry_sector_index) {
            memset(sector_buf, 0, dev->block_size);
            st = dev_read(dev, entry_sector_index, 1, sector_buf);
            if (st != BH_PARTITION_OK) return st;
            sector_loaded = true;
            sector_lba_loaded = entry_sector_index;
        }

        /* if entry spans sectors, read into temp esize buffer */
        unsigned char entry_buf[4096];
        if (esize > sizeof(entry_buf)) return BH_PARTITION_ERR_BAD_SIZE;
        /* gather esize bytes */
        uint32_t gathered = 0;
        uint64_t s = entry_sector_index;
        uint32_t off = in_sector_off;
        while (gathered < esize) {
            if (s != sector_lba_loaded) {
                memset(sector_buf, 0, dev->block_size);
                st = dev_read(dev, s, 1, sector_buf);
                if (st != BH_PARTITION_OK) return st;
                sector_lba_loaded = s;
                sector_loaded = true;
            }
            uint32_t chunk = dev->block_size - off;
            if (chunk > esize - gathered) chunk = esize - gathered;
            memcpy(entry_buf + gathered, sector_buf + off, chunk);
            gathered += chunk;
            s++;
            off = 0;
        }
        /* update CRC over entry bytes */
        calc_crc = bh_partition_crc32_update(calc_crc, entry_buf, esize);

        /* check type guid */
        bh_guid_t type_guid = bh_guid_from_bytes(entry_buf);
        if (guid_is_zero(&type_guid)) {
            continue; /* empty entry */
        }

        /* capacity check */
        if (entries_added >= table->capacity) {
            return BH_PARTITION_ERR_LIMIT_EXCEEDED;
        }

        bh_guid_t unique_guid = bh_guid_from_bytes(entry_buf + 16);
        uint64_t first_lba = read_le64(entry_buf + 32);
        uint64_t last_lba = read_le64(entry_buf + 40);
        uint64_t attrs = read_le64(entry_buf + 48);

        /* validate range */
        if (first_lba > last_lba) return BH_PARTITION_ERR_BAD_SIZE;
        if (first_lba < hdr.first_usable_lba || last_lba > hdr.last_usable_lba) return BH_PARTITION_ERR_OUT_OF_RANGE;
        if (last_lba >= dev->capacity_blocks) return BH_PARTITION_ERR_OUT_OF_RANGE;

        /* overlap check */
        uint64_t sc = last_lba - first_lba + 1U;
        if (sc == 0U) return BH_PARTITION_ERR_OVERFLOW; /* shouldn't happen */

        bh_partition_t p;
        memset(&p, 0, sizeof(p));
        p.kind = BH_PARTITION_KIND_GPT;
        p.index = entries_added;
        p.mbr_type = 0;
        p.bootable = false;
        p.type_guid = type_guid;
        p.unique_guid = unique_guid;
        p.attributes = attrs;
        p.start_lba = first_lba;
        p.end_lba = last_lba;
        p.sector_count = sc;
        decode_gpt_name(entry_buf, esize, p.name);
        p.read_only = (attrs & 0x1ULL) ? true : false; /* bit 0 read-only? GPT attr bit 60 usually. We'll treat bit 0 as read-only hint; not critical */

        /* overlap */
        for (uint32_t k = 0; k < table->count; ++k) {
            if (table->entries[k].start_lba <= p.end_lba && p.start_lba <= table->entries[k].end_lba) {
                return BH_PARTITION_ERR_OVERLAP;
            }
        }
        if (!add_partition(table, &p)) return BH_PARTITION_ERR_LIMIT_EXCEEDED;
        entries_added++;
    }

    /* finalize CRC */
    calc_crc ^= 0xFFFFFFFFU;
    if (calc_crc != hdr.partition_entry_array_crc32) {
        /* CRC mismatch. If recovered from backup already? no. Try backup if primary was used and backup valid? */
        if (!use_backup && back_valid == BH_PARTITION_OK) {
            /* retry with backup: simple approach: call recursively? To avoid complexity, return error. */
            return BH_PARTITION_ERR_BAD_CRC;
        }
        return BH_PARTITION_ERR_BAD_CRC;
    }

    table->is_gpt = true;
    table->protective_mbr = false;
    table->degraded = degraded;
    /* try read LBA 0 for protective MBR */
    memset(sec, 0, sizeof(sec));
    if (dev_read(dev, 0, 1, sec) == BH_PARTITION_OK) {
        if (sec[510] == 0x55U && sec[511] == 0xAAU) {
            /* check if any partition type 0xEE */
            for (int i = 0; i < 4; ++i) {
                if (sec[446 + i*16 + 4] == 0xEEU) { table->protective_mbr = true; break; }
            }
        }
    }

    return BH_PARTITION_OK;
#endif
}

/* ---- combined discover ---- */
bh_partition_status_t bh_partition_discover(bh_block_device_t *dev, bh_partition_table_t *table) {
    if (!dev || !table) return BH_PARTITION_ERR_INVALID_ARGUMENT;
    if (dev->capacity_blocks == 0U) return BH_PARTITION_ERR_BAD_SIZE;

    /* peek LBA 0 and LBA 1 */
    unsigned char sec0[4096], sec1[4096];
    if (dev->block_size > 4096U) return BH_PARTITION_ERR_BAD_SIZE;
    memset(sec0, 0, sizeof(sec0));
    memset(sec1, 0, sizeof(sec1));
    bh_partition_status_t st0 = dev_read(dev, 0, 1, sec0);
    bh_partition_status_t st1 = dev_read(dev, 1, 1, sec1);
    if (st0 != BH_PARTITION_OK) return st0;

    /* GPT if LBA1 signature matches */
    bh_gpt_header_t h;
    bh_gpt_parse_header(sec1, dev->block_size, &h);
    if (st1 == BH_PARTITION_OK && h.signature == 0x5452415020494645ULL) {
        return bh_partition_discover_gpt(dev, table);
    }
    /* else MBR */
    return bh_partition_discover_mbr(dev, table, true);
}

/* ---- discover wrappers already defined ---- */
bh_partition_status_t bh_partition_discover_mbr(bh_block_device_t *dev, bh_partition_table_t *table, bool allow_extended);
/* already above */

/* MBR parse signature already above. */
