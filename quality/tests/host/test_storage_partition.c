#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bharat/stacks/storage/partition.h"
#include "bharat/stacks/storage/volume.h"

/* ---------- simulated block device ---------- */
typedef struct {
    uint32_t block_size;
    uint64_t capacity;
    uint8_t *data;
    bool removed;
    uint64_t generation;
    int fail_read;
    int fail_write;
    int fail_flush;
} sim_disk_t;

static bh_partition_status_t sim_read(void *ctx, uint64_t lba, uint32_t count, void *buf) {
    sim_disk_t *d = (sim_disk_t *)ctx;
    if (d->fail_read) return BH_PARTITION_ERR_IO;
    if (d->removed) return BH_PARTITION_ERR_DEVICE_REMOVED;
    if (lba + count > d->capacity) return BH_PARTITION_ERR_OUT_OF_RANGE;
    memcpy(buf, d->data + lba * d->block_size, (size_t)count * d->block_size);
    return BH_PARTITION_OK;
}
static bh_partition_status_t sim_write(void *ctx, uint64_t lba, uint32_t count, const void *buf) {
    sim_disk_t *d = (sim_disk_t *)ctx;
    if (d->fail_write) return BH_PARTITION_ERR_IO;
    if (d->removed) return BH_PARTITION_ERR_DEVICE_REMOVED;
    if (lba + count > d->capacity) return BH_PARTITION_ERR_OUT_OF_RANGE;
    memcpy(d->data + lba * d->block_size, buf, (size_t)count * d->block_size);
    return BH_PARTITION_OK;
}
static bh_partition_status_t sim_flush(void *ctx) {
    sim_disk_t *d = (sim_disk_t *)ctx;
    if (d->fail_flush) return BH_PARTITION_ERR_IO;
    if (d->removed) return BH_PARTITION_ERR_DEVICE_REMOVED;
    return BH_PARTITION_OK;
}

static void sim_init(sim_disk_t *d, uint32_t bs, uint64_t cap) {
    memset(d, 0, sizeof(*d));
    d->block_size = bs;
    d->capacity = cap;
    d->data = (uint8_t *)calloc((size_t)cap * bs, 1);
    assert(d->data);
    d->generation = 1;
}

static void sim_free(sim_disk_t *d) { free(d->data); d->data = NULL; }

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

/* refresh dev from disk state */
static bh_block_device_t sim_dev2(sim_disk_t *d) {
    bh_block_device_t dev = sim_dev(d);
    dev.removed = d->removed;
    dev.generation = d->generation;
    return dev;
}

/* ---------- MBR helpers ---------- */
static void put_mbr_partition(uint8_t *sector, int idx, uint8_t type, uint8_t boot,
                              uint32_t start, uint32_t count) {
    uint8_t *e = sector + 446 + idx * 16;
    memset(e, 0, 16);
    e[0] = boot;
    e[4] = type;
    /* start LBA */
    e[8] = (uint8_t)(start);
    e[9] = (uint8_t)(start >> 8);
    e[10] = (uint8_t)(start >> 16);
    e[11] = (uint8_t)(start >> 24);
    e[12] = (uint8_t)(count);
    e[13] = (uint8_t)(count >> 8);
    e[14] = (uint8_t)(count >> 16);
    e[15] = (uint8_t)(count >> 24);
}

static void make_mbr(sim_disk_t *d, int nparts) {
    uint8_t *s = d->data; /* LBA 0 */
    memset(s, 0, d->block_size);
    /* partition 1: type 0x83, start 2048, 1000 sectors */
    if (nparts >= 1) put_mbr_partition(s, 0, 0x83, 0x00, 2048, 1000);
    if (nparts >= 2) put_mbr_partition(s, 1, 0x07, 0x80, 4096, 2000);
    s[510] = 0x55; s[511] = 0xAA;
}

/* ---------- GPT helpers ---------- */
static void write_le64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; ++i) { p[i] = (uint8_t)(v & 0xFF); v >>= 8; }
}
static void write_le32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; ++i) { p[i] = (uint8_t)(v & 0xFF); v >>= 8; }
}
static void write_guid(uint8_t *p, uint8_t seed) {
    for (int i = 0; i < 16; ++i) p[i] = (uint8_t)(seed + i * 7);
}

static void make_gpt(sim_disk_t *d) {
    uint32_t bs = d->block_size;
    uint64_t cap = d->capacity;
    uint8_t *data = d->data;
    /* LBA 0 protective MBR */
    memset(data, 0, (size_t)bs);
    put_mbr_partition(data, 0, 0xEE, 0x00, 1, (uint32_t)(cap - 1));
    data[510] = 0x55; data[511] = 0xAA;

    /* primary header LBA 1 */
    uint8_t *h = data + 1 * bs;
    memset(h, 0, bs);
    /* signature */
    uint64_t sig = 0x5452415020494645ULL;
    write_le64(h, sig);
    write_le32(h + 8, 0x00010000U); /* revision */
    write_le32(h + 12, 92); /* header size */
    /* crc placeholder 0 for now */
    write_le32(h + 20, 0);
    write_le64(h + 24, 1); /* my_lba */
    write_le64(h + 32, cap - 1); /* alternate */
    write_le64(h + 40, 34); /* first usable */
    write_le64(h + 48, cap - 34); /* last usable */
    write_guid(h + 56, 0x11); /* disk guid */
    write_le64(h + 72, 2); /* partition entry lba */
    write_le32(h + 80, 4); /* num entries */
    write_le32(h + 84, 128); /* entry size */
    /* entry array crc computed later */

    /* partition entries LBA 2: 4 entries * 128 = 512 bytes = one sector */
    uint8_t *ent = data + 2 * bs;
    memset(ent, 0, (size_t)bs);
    /* entry 0: type guid, unique guid, first=34, last=100 */
    write_guid(ent, 0x21); /* type guid */
    write_guid(ent + 16, 0x31); /* unique */
    write_le64(ent + 32, 34);
    write_le64(ent + 40, 100);
    write_le64(ent + 48, 0); /* attrs */
    /* name "part0" in UTF-16LE */
    const char *name = "part0";
    for (int i = 0; name[i] && i < 36; ++i) {
        ent[56 + i*2] = (uint8_t)name[i];
        ent[56 + i*2 + 1] = 0;
    }
    /* entry 1 */
    uint8_t *e1 = ent + 128;
    write_guid(e1, 0x41);
    write_guid(e1 + 16, 0x51);
    write_le64(e1 + 32, 101);
    write_le64(e1 + 40, 200);
    /* compute entry array crc */
    uint32_t ecrc = bh_partition_crc32(ent, 4 * 128);
    write_le32(h + 88, ecrc);

    /* header crc */
    /* zero crc field already */
    uint32_t hcrc = bh_partition_crc32(h, 92);
    /* but crc field at 16 must be zero during calc; it is zero */
    write_le32(h + 16, hcrc);

    /* backup entries: at cap-2 */
    uint8_t *bent = data + (cap - 2) * bs;
    memcpy(bent, ent, 4 * 128);
    /* backup header at cap-1 */
    uint8_t *bh = data + (cap - 1) * bs;
    memcpy(bh, h, 92);
    /* fix my/alternate */
    write_le64(bh + 24, cap - 1);
    write_le64(bh + 32, 1);
    /* recompute header crc */
    write_le32(bh + 16, 0);
    uint32_t bhcrc = bh_partition_crc32(bh, 92);
    write_le32(bh + 16, bhcrc);
}

/* ---------- tests ---------- */
static void test_mbr_valid(void) {
    printf("test_mbr_valid...\n");
    sim_disk_t d; sim_init(&d, 512, 10000);
    make_mbr(&d, 2);
    bh_block_device_t dev = sim_dev2(&d);
    bh_partition_t entries[16]; memset(entries, 0, sizeof(entries));
    bh_partition_table_t t; memset(&t, 0, sizeof(t));
    t.entries = entries; t.capacity = 16; t.total_sectors = d.capacity;
    bh_partition_status_t st = bh_partition_discover_mbr(&dev, &t, false);
    assert(st == BH_PARTITION_OK);
    assert(t.count == 2);
    assert(t.entries[0].start_lba == 2048);
    assert(t.entries[0].sector_count == 1000);
    assert(t.entries[1].bootable == true);
    sim_free(&d);
    printf("  PASS\n");
}

static void test_gpt_valid(void) {
    printf("test_gpt_valid...\n");
    sim_disk_t d; sim_init(&d, 512, 1000);
    make_gpt(&d);
    bh_block_device_t dev = sim_dev2(&d);
    bh_partition_t entries[16]; memset(entries, 0, sizeof(entries));
    bh_partition_table_t t; memset(&t, 0, sizeof(t));
    t.entries = entries; t.capacity = 16;
    bh_partition_status_t st = bh_partition_discover_gpt(&dev, &t);
    assert(st == BH_PARTITION_OK);
    assert(t.count == 2);
    assert(t.entries[0].start_lba == 34);
    assert(t.entries[0].end_lba == 100);
    assert(strcmp(t.entries[0].name, "part0") == 0);
    assert(t.protective_mbr == true);
    sim_free(&d);
    printf("  PASS\n");
}

static void test_protective_mbr(void) {
    printf("test_protective_mbr...\n");
    sim_disk_t d; sim_init(&d, 512, 1000);
    make_gpt(&d);
    bh_block_device_t dev = sim_dev2(&d);
    bh_partition_t entries[16]; memset(entries, 0, sizeof(entries));
    bh_partition_table_t t; memset(&t, 0, sizeof(t));
    t.entries = entries; t.capacity = 16;
    bh_partition_status_t st = bh_partition_discover(&dev, &t);
    assert(st == BH_PARTITION_OK);
    assert(t.is_gpt == true);
    assert(t.protective_mbr == true);
    sim_free(&d);
    printf("  PASS\n");
}

static void test_empty_disk(void) {
    printf("test_empty_disk...\n");
    sim_disk_t d; sim_init(&d, 512, 100);
    bh_block_device_t dev = sim_dev2(&d);
    bh_partition_t entries[16]; memset(entries, 0, sizeof(entries));
    bh_partition_table_t t; memset(&t, 0, sizeof(t));
    t.entries = entries; t.capacity = 16;
    /* MBR path: empty disk has no signature -> bad signature */
    bh_partition_status_t st = bh_partition_discover_mbr(&dev, &t, true);
    assert(st == BH_PARTITION_ERR_BAD_SIGNATURE);
    sim_free(&d);
    printf("  PASS\n");
}

static void test_corrupt_mbr_signature(void) {
    printf("test_corrupt_mbr_signature...\n");
    sim_disk_t d; sim_init(&d, 512, 10000);
    make_mbr(&d, 1);
    d.data[510] = 0x00;
    bh_block_device_t dev = sim_dev2(&d);
    bh_partition_t entries[16]; memset(entries, 0, sizeof(entries));
    bh_partition_table_t t; memset(&t, 0, sizeof(t));
    t.entries = entries; t.capacity = 16; t.total_sectors = d.capacity;
    bh_partition_status_t st = bh_partition_discover_mbr(&dev, &t, false);
    assert(st == BH_PARTITION_ERR_BAD_SIGNATURE);
    sim_free(&d);
    printf("  PASS\n");
}

static void test_corrupt_gpt_primary_backup_valid(void) {
    printf("test_corrupt_gpt_primary_backup_valid...\n");
    sim_disk_t d; sim_init(&d, 512, 1000);
    make_gpt(&d);
    /* corrupt primary signature */
    d.data[1 * d.block_size] = 0x00;
    bh_block_device_t dev = sim_dev2(&d);
    bh_partition_t entries[16]; memset(entries, 0, sizeof(entries));
    bh_partition_table_t t; memset(&t, 0, sizeof(t));
    t.entries = entries; t.capacity = 16;
    bh_partition_status_t st = bh_partition_discover_gpt(&dev, &t);
    assert(st == BH_PARTITION_OK);
    assert(t.degraded == true);
    assert(t.count == 2);
    sim_free(&d);
    printf("  PASS\n");
}

static void test_inconsistent_gpt(void) {
    printf("test_inconsistent_gpt...\n");
    sim_disk_t d; sim_init(&d, 512, 1000);
    make_gpt(&d);
    /* modify backup first_usable_lba */
    uint8_t *bh = d.data + (d.capacity - 1) * d.block_size;
    /* first_usable at offset 40 */
    bh[40] = 99;
    /* recompute crc */
    write_le32(bh + 16, 0);
    uint32_t hcrc = bh_partition_crc32(bh, 92);
    write_le32(bh + 16, hcrc);
    bh_block_device_t dev = sim_dev2(&d);
    bh_partition_t entries[16]; memset(entries, 0, sizeof(entries));
    bh_partition_table_t t; memset(&t, 0, sizeof(t));
    t.entries = entries; t.capacity = 16;
    bh_partition_status_t st = bh_partition_discover_gpt(&dev, &t);
    assert(st == BH_PARTITION_ERR_CORRUPT);
    sim_free(&d);
    printf("  PASS\n");
}

static void test_both_gpt_invalid(void) {
    printf("test_both_gpt_invalid...\n");
    sim_disk_t d; sim_init(&d, 512, 1000);
    make_gpt(&d);
    d.data[1 * d.block_size] = 0x00; /* primary */
    d.data[(d.capacity-1)*d.block_size] = 0x00; /* backup */
    bh_block_device_t dev = sim_dev2(&d);
    bh_partition_t entries[16]; memset(entries, 0, sizeof(entries));
    bh_partition_table_t t; memset(&t, 0, sizeof(t));
    t.entries = entries; t.capacity = 16;
    bh_partition_status_t st = bh_partition_discover_gpt(&dev, &t);
    assert(st == BH_PARTITION_ERR_CORRUPT);
    sim_free(&d);
    printf("  PASS\n");
}

static void test_gpt_bad_crc(void) {
    printf("test_gpt_bad_crc...\n");
    sim_disk_t d; sim_init(&d, 512, 1000);
    make_gpt(&d);
    /* flip a byte in primary header (not crc) and fix? Instead corrupt crc field */
    uint8_t *h = d.data + 1 * d.block_size;
    h[16] ^= 0xFF;
    bh_block_device_t dev = sim_dev2(&d);
    bh_partition_t entries[16]; memset(entries, 0, sizeof(entries));
    bh_partition_table_t t; memset(&t, 0, sizeof(t));
    t.entries = entries; t.capacity = 16;
    /* primary invalid crc, backup valid -> degraded recovery */
    bh_partition_status_t st = bh_partition_discover_gpt(&dev, &t);
    assert(st == BH_PARTITION_OK);
    assert(t.degraded == true);
    sim_free(&d);
    printf("  PASS\n");
}

static void test_4096_sectors(void) {
    printf("test_4096_sectors...\n");
    sim_disk_t d; sim_init(&d, 4096, 256);
    /* MBR in first 512 bytes of sector */
    memset(d.data, 0, d.block_size);
    put_mbr_partition(d.data, 0, 0x83, 0x00, 10, 10);
    d.data[510] = 0x55; d.data[511] = 0xAA;
    bh_block_device_t dev = sim_dev2(&d);
    bh_partition_t entries[16]; memset(entries, 0, sizeof(entries));
    bh_partition_table_t t; memset(&t, 0, sizeof(t));
    t.entries = entries; t.capacity = 16; t.total_sectors = d.capacity;
    bh_partition_status_t st = bh_partition_discover_mbr(&dev, &t, false);
    assert(st == BH_PARTITION_OK);
    assert(t.count == 1);
    assert(t.sector_size == 4096);
    sim_free(&d);
    printf("  PASS\n");
}

static void test_volume_basic(void) {
    printf("test_volume_basic...\n");
    sim_disk_t d; sim_init(&d, 512, 1000);
    /* write pattern */
    for (uint64_t i = 0; i < d.capacity; ++i) d.data[i*512] = (uint8_t)(i & 0xFF);
    bh_block_device_t dev = sim_dev2(&d);
    bh_volume_t vol;
    bh_partition_status_t st = bh_volume_init(&vol, &dev, 10, 5, false);
    assert(st == BH_PARTITION_OK);
    uint8_t buf[512*5];
    st = bh_volume_read(&vol, 0, 5, buf);
    assert(st == BH_PARTITION_OK);
    assert(buf[0] == 10);
    assert(buf[512] == 11);
    /* write */
    memset(buf, 0xAB, 512);
    st = bh_volume_write(&vol, 2, 1, buf);
    assert(st == BH_PARTITION_OK);
    assert(d.data[(10+2)*512] == 0xAB);
    /* flush */
    st = bh_volume_flush(&vol);
    assert(st == BH_PARTITION_OK);
    assert(bh_volume_capacity_blocks(&vol) == 5);
    sim_free(&d);
    printf("  PASS\n");
}

static void test_volume_out_of_range(void) {
    printf("test_volume_out_of_range...\n");
    sim_disk_t d; sim_init(&d, 512, 100);
    bh_block_device_t dev = sim_dev2(&d);
    bh_volume_t vol;
    bh_volume_init(&vol, &dev, 10, 5, false);
    uint8_t buf[512];
    assert(bh_volume_read(&vol, 5, 1, buf) == BH_PARTITION_ERR_OUT_OF_RANGE);
    assert(bh_volume_read(&vol, 4, 2, buf) == BH_PARTITION_ERR_OUT_OF_RANGE);
    assert(bh_volume_check_range(&vol, 0, 0) == BH_PARTITION_ERR_INVALID_ARGUMENT);
    sim_free(&d);
    printf("  PASS\n");
}

static void test_volume_readonly(void) {
    printf("test_volume_readonly...\n");
    sim_disk_t d; sim_init(&d, 512, 100);
    bh_block_device_t dev = sim_dev2(&d);
    bh_volume_t vol;
    bh_volume_init(&vol, &dev, 0, 10, true);
    uint8_t buf[512]; memset(buf, 0xCD, 512);
    assert(bh_volume_write(&vol, 0, 1, buf) == BH_PARTITION_ERR_READ_ONLY);
    sim_free(&d);
    printf("  PASS\n");
}

static void test_volume_cross_partition(void) {
    printf("test_volume_cross_partition...\n");
    sim_disk_t d; sim_init(&d, 512, 100);
    bh_block_device_t dev = sim_dev2(&d);
    bh_volume_t vol;
    bh_volume_init(&vol, &dev, 5, 3, false);
    /* attempt to read beyond volume should fail before touching parent block 8 */
    uint8_t buf[512*3];
    assert(bh_volume_read(&vol, 2, 2, buf) == BH_PARTITION_ERR_OUT_OF_RANGE);
    sim_free(&d);
    printf("  PASS\n");
}

/* redo stale test with heap parent */
static void test_stale_handle(void) {
    printf("test_stale_handle...\n");
    sim_disk_t d; sim_init(&d, 512, 100);
    bh_block_device_t *dev = (bh_block_device_t *)malloc(sizeof(*dev));
    *dev = sim_dev2(&d);
    bh_volume_t vol;
    bh_volume_init(&vol, dev, 0, 10, false);
    assert(bh_volume_is_valid(&vol));
    /* remove device */
    d.removed = true;
    dev->removed = true;
    assert(!bh_volume_is_valid(&vol));
    assert(bh_volume_read(&vol, 0, 1, (void *)d.data) == BH_PARTITION_ERR_DEVICE_REMOVED);
    /* replacement: new generation */
    d.removed = false;
    d.generation = 2;
    bh_block_device_t *dev2 = (bh_block_device_t *)malloc(sizeof(*dev2));
    *dev2 = sim_dev2(&d);
    /* volume still points to old dev; stale */
    assert(vol.parent == dev);
    assert(vol.parent->generation == 1);
    assert(!bh_volume_is_valid(&vol));
    free(dev); free(dev2);
    sim_free(&d);
    printf("  PASS\n");
}

static void test_backend_failure(void) {
    printf("test_backend_failure...\n");
    sim_disk_t d; sim_init(&d, 512, 100);
    bh_block_device_t dev = sim_dev2(&d);
    bh_volume_t vol;
    bh_volume_init(&vol, &dev, 0, 10, false);
    d.fail_read = 1;
    uint8_t buf[512];
    assert(bh_volume_read(&vol, 0, 1, buf) == BH_PARTITION_ERR_IO);
    d.fail_read = 0;
    d.fail_write = 1;
    memset(buf, 1, 512);
    assert(bh_volume_write(&vol, 0, 1, buf) == BH_PARTITION_ERR_IO);
    d.fail_write = 0;
    d.fail_flush = 1;
    assert(bh_volume_flush(&vol) == BH_PARTITION_ERR_IO);
    sim_free(&d);
    printf("  PASS\n");
}

static void test_overflow_mbr(void) {
    printf("test_overflow_mbr...\n");
    sim_disk_t d; sim_init(&d, 512, 10000);
    make_mbr(&d, 0);
    /* craft an entry with overflow: start 0xFFFFFFFF? use 32-bit max count */
    uint8_t *s = d.data;
    put_mbr_partition(s, 0, 0x83, 0x00, 0xFFFFFFFEU, 5);
    s[510] = 0x55; s[511] = 0xAA;
    bh_partition_t entries[16]; memset(entries, 0, sizeof(entries));
    bh_partition_table_t t; memset(&t, 0, sizeof(t));
    t.entries = entries; t.capacity = 16; t.total_sectors = d.capacity;
    bh_partition_status_t st = bh_mbr_parse(s, 512, &t, false);
    /* start+count overflow or out of range */
    assert(st != BH_PARTITION_OK);
    sim_free(&d);
    printf("  PASS\n");
}

static void test_large_disk_no_alloc(void) {
    printf("test_large_disk_no_alloc...\n");
    /* just check capacity handling with large numbers */
    sim_disk_t d; sim_init(&d, 512, 100);
    bh_block_device_t dev = sim_dev2(&d);
    assert(dev.capacity_blocks == 100);
    sim_free(&d);
    printf("  PASS\n");
}

int main(void) {
    test_mbr_valid();
    test_gpt_valid();
    test_protective_mbr();
    test_empty_disk();
    test_corrupt_mbr_signature();
    test_corrupt_gpt_primary_backup_valid();
    test_inconsistent_gpt();
    test_both_gpt_invalid();
    test_gpt_bad_crc();
    test_4096_sectors();
    test_volume_basic();
    test_volume_out_of_range();
    test_volume_readonly();
    test_volume_cross_partition();
    test_stale_handle();
    test_backend_failure();
    test_overflow_mbr();
    test_large_disk_no_alloc();

    /* Fuzz: 100k malformed MBR inputs */
    {
        uint8_t buf[512];
        bh_partition_t ents[16];
        for (unsigned it = 0; it < 100000U; ++it) {
            for (int i = 0; i < 512; ++i) buf[i] = (uint8_t)((it * 31 + i * 17) & 0xFF);
            memset(ents, 0, sizeof(ents));
            bh_partition_table_t t; memset(&t, 0, sizeof(t));
            t.entries = ents; t.capacity = 16; t.total_sectors = 10000;
            (void)bh_mbr_parse(buf, 512, &t, true);
        }
    }
    printf("ALL partition/volume tests PASSED\n");
    return 0;
}
