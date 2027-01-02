/* BH-STORAGE-P0-006B: integrated NVMe storage pipeline host test. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include "nvme_protocol.h"
#include "nvme_namespace.h"
#include "nvme_queue.h"
#include "nvme_sim.h"
#include "nvme_block.h"
#include "nvme_block_device.h"

#include "bharat/stacks/storage/partition.h"
#include "bharat/stacks/storage/volume.h"
#include "bharat/stacks/storage/fs/fat32.h"

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static uint8_t *read_file(const char *path, size_t *out_len) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    if (fseeko(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
    off_t sz = ftello(fp);
    if (sz < 0) { fclose(fp); return NULL; }
    if (fseeko(fp, 0, SEEK_SET) != 0) { fclose(fp); return NULL; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 1U);
    if (!buf) { fclose(fp); return NULL; }
    if (sz > 0 && fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        free(buf); fclose(fp); return NULL;
    }
    fclose(fp);
    *out_len = (size_t)sz;
    return buf;
}

typedef struct {
    nvme_sim_controller_t sim;
    nvme_queue_t queue;
    uint8_t *sq;
    uint8_t *cq;
    nvme_request_t *reqs;
    nvme_block_adapter_ctx_t adapter;
    uint8_t *storage;
    uint8_t *dma;
    size_t storage_bytes;
    uint64_t capacity;
} rig_t;

static void rig_init(rig_t *r, uint8_t *image, size_t image_bytes) {
    memset(r, 0, sizeof(*r));
    uint32_t bs = 512U;
    uint64_t cap = image_bytes / bs;
    r->storage_bytes = image_bytes;
    r->storage = (uint8_t *)malloc(image_bytes);
    CHECK(r->storage);
    memcpy(r->storage, image, image_bytes);
    r->capacity = cap;
    r->dma = (uint8_t *)aligned_alloc(4096, 1 << 20);
    CHECK(r->dma);
    memset(r->dma, 0, 1 << 20);

    nvme_sim_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.nsid = 1U;
    cfg.block_size = bs;
    cfg.block_count = cap;
    cfg.max_transfer_bytes = 4096U;
    cfg.page_size = 4096U;
    cfg.max_queue_depth = 64U;
    cfg.max_queues = 4U;
    cfg.read_only = false;
    cfg.flush_supported = true;
    strcpy(cfg.serial, "INTEG01");
    strcpy(cfg.model, "Integ Model");
    strcpy(cfg.firmware, "1.0");
    CHECK(nvme_sim_init(&r->sim, &cfg, r->storage, r->storage_bytes) == NVME_QUEUE_OK);

    size_t sq_bytes = 64U * NVME_SQE_SIZE;
    size_t cq_bytes = 64U * NVME_CQE_SIZE;
    r->sq = (uint8_t *)aligned_alloc(4096, (sq_bytes + 4095U) & ~4095U);
    r->cq = (uint8_t *)aligned_alloc(4096, (cq_bytes + 4095U) & ~4095U);
    r->reqs = (nvme_request_t *)aligned_alloc(64, 64U * sizeof(nvme_request_t));
    CHECK(r->sq && r->cq && r->reqs);
    memset(r->sq, 0, sq_bytes);
    memset(r->cq, 0, cq_bytes);
    memset(r->reqs, 0, 64U * sizeof(nvme_request_t));

    nvme_queue_config_t qcfg;
    memset(&qcfg, 0, sizeof(qcfg));
    qcfg.qid = 1U;
    qcfg.depth = 64U;
    qcfg.sq_mem = r->sq;
    qcfg.sq_bytes = sq_bytes;
    qcfg.cq_mem = r->cq;
    qcfg.cq_bytes = cq_bytes;
    qcfg.requests = r->reqs;
    qcfg.request_count = 64U;
    CHECK(nvme_queue_init(&r->queue, &qcfg) == NVME_QUEUE_OK);
    CHECK(nvme_sim_attach_queue(&r->sim, &r->queue) == NVME_QUEUE_OK);

    /* Identity parse sanity. */
    uint8_t ctrl_buf[NVME_IDENTIFY_SIZE];
    uint8_t ns_buf[NVME_IDENTIFY_SIZE];
    CHECK(nvme_sim_build_controller_identify(&r->sim, ctrl_buf) == NVME_QUEUE_OK);
    CHECK(nvme_sim_build_namespace_identify(&r->sim, ns_buf) == NVME_QUEUE_OK);
    nvme_controller_info_t cinfo;
    nvme_namespace_info_t ninfo;
    memset(&cinfo, 0, sizeof(cinfo));
    memset(&ninfo, 0, sizeof(ninfo));
    CHECK(nvme_parse_controller_identify(ctrl_buf, NVME_IDENTIFY_SIZE, &cinfo) == NVME_CODEC_OK);
    CHECK(cinfo.valid);
    CHECK(nvme_parse_namespace_identify(ns_buf, NVME_IDENTIFY_SIZE, 1U, &cinfo, 4096U, &ninfo) == NVME_CODEC_OK);
    CHECK(ninfo.valid);

    nvme_block_geometry_t geo;
    CHECK(nvme_block_geometry_from_ns(&geo, &ninfo, 4096U, false, true, false) == IO_STATUS_OK);

    nvme_block_adapter_config_t acfg;
    memset(&acfg, 0, sizeof(acfg));
    acfg.sim = &r->sim;
    acfg.queue = &r->queue;
    acfg.geometry = &geo;
    acfg.dma_base = 0x40000000ULL;
    acfg.dma_host = r->dma;
    acfg.dma_length = 1 << 20;
    acfg.page_size = 4096U;
    acfg.generation = 1U;
    CHECK(nvme_block_adapter_init(&r->adapter, &acfg) == IO_STATUS_OK);
}

static void rig_free(rig_t *r) {
    free(r->storage);
    free(r->dma);
    free(r->sq);
    free(r->cq);
    free(r->reqs);
}

static void test_superfloppy(const char *dir) {
    printf("test_superfloppy...\\n");
    char path[1024];
    snprintf(path, sizeof(path), "%s/fat32.img", dir);
    size_t len = 0;
    uint8_t *img = read_file(path, &len);
    CHECK(img);
    rig_t r;
    rig_init(&r, img, len);
    free(img);

    bh_block_device_t *dev = nvme_block_adapter_bh_device(&r.adapter);
    CHECK(dev);

    bh_volume_t vol;
    CHECK(bh_volume_init(&vol, dev, 0, r.capacity, true) == BH_PARTITION_OK);

    uint8_t sbuf[512];
    bh_fat32_t fs;
    memset(&fs, 0, sizeof(fs));
    CHECK(bh_fat32_mount(&fs, &vol, sbuf, 512) == BH_FAT32_OK);

    /* Enumerate root. */
    bh_fat32_dir_t *d = NULL;
    CHECK(bh_fat32_opendir(&fs, "/", &d) == BH_FAT32_OK);
    bool found_ref = false;
    for (;;) {
        bh_fat32_entry_t e;
        bh_fat32_status_t st = bh_fat32_readdir(&fs, d, &e);
        if (st == BH_FAT32_END_OF_DIR) break;
        CHECK(st == BH_FAT32_OK);
        if (strcmp(e.name, "REF.TXT") == 0) found_ref = true;
    }
    CHECK(bh_fat32_closedir(&fs, d) == BH_FAT32_OK);
    CHECK(found_ref);

    /* Read REF.TXT. */
    bh_fat32_file_t *f = NULL;
    CHECK(bh_fat32_open(&fs, "REF.TXT", &f) == BH_FAT32_OK);
    char buf[64];
    size_t got = 0;
    CHECK(bh_fat32_read(&fs, f, buf, sizeof(buf), &got) == BH_FAT32_OK);
    CHECK(got == strlen("Reference FAT32 file.\n"));
    CHECK(memcmp(buf, "Reference FAT32 file.\n", got) == 0);
    CHECK(bh_fat32_close(&fs, f) == BH_FAT32_OK);

    bh_fat32_unmount(&fs);
    rig_free(&r);
    printf("  PASS\\n");
}

static void test_partitioned(const char *dir, const char *imgname, int is_gpt) {
    printf("test_partitioned (%s)...\\n", imgname);
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", dir, imgname);
    size_t len = 0;
    uint8_t *img = read_file(path, &len);
    CHECK(img);
    rig_t r;
    rig_init(&r, img, len);
    free(img);

    bh_block_device_t *dev = nvme_block_adapter_bh_device(&r.adapter);
    CHECK(dev);

    bh_partition_t entries[16];
    memset(entries, 0, sizeof(entries));
    bh_partition_table_t table;
    memset(&table, 0, sizeof(table));
    table.entries = entries;
    table.capacity = 16;

    bh_partition_status_t pst;
    if (is_gpt) {
        pst = bh_partition_discover_gpt(dev, &table);
    } else {
        pst = bh_partition_discover_mbr(dev, &table, true);
    }
    CHECK(pst == BH_PARTITION_OK);
    CHECK(table.count >= 1);

    /* Find partition with start >= 1. */
    bh_partition_t *part = &table.entries[0];
    bh_volume_t vol;
    CHECK(bh_volume_from_partition(&vol, dev, part, true) == BH_PARTITION_OK);

    uint8_t sbuf[512];
    bh_fat32_t fs;
    memset(&fs, 0, sizeof(fs));
    CHECK(bh_fat32_mount(&fs, &vol, sbuf, 512) == BH_FAT32_OK);

    bh_fat32_file_t *f = NULL;
    CHECK(bh_fat32_open(&fs, "REF.TXT", &f) == BH_FAT32_OK);
    char buf[64];
    size_t got = 0;
    CHECK(bh_fat32_read(&fs, f, buf, sizeof(buf), &got) == BH_FAT32_OK);
    CHECK(got == strlen("Reference FAT32 file.\n"));
    CHECK(memcmp(buf, "Reference FAT32 file.\n", got) == 0);
    CHECK(bh_fat32_close(&fs, f) == BH_FAT32_OK);

    bh_fat32_unmount(&fs);
    rig_free(&r);
    printf("  PASS\\n");
}

static void test_faults(const char *dir) {
    (void)dir;
    printf("test_faults...\n");
    size_t len = 512U * 100U;
    uint8_t *img = (uint8_t *)calloc(len, 1U);
    CHECK(img);
    for (size_t i = 0; i < len; ++i) img[i] = (uint8_t)(i & 0xFFU);
    rig_t r;
    rig_init(&r, img, len);
    free(img);

    CHECK(nvme_sim_set_backend_failure(&r.sim, true, NVME_SCT_MEDIA_ERROR, 0U) == NVME_QUEUE_OK);
    uint8_t buf[512];
    bh_partition_status_t pr = nvme_adapter_bh_read(&r.adapter, 0U, 1U, buf);
    CHECK(pr == BH_PARTITION_ERR_IO);

    CHECK(nvme_sim_set_backend_failure(&r.sim, false, 0U, 0U) == NVME_QUEUE_OK);
    pr = nvme_adapter_bh_read(&r.adapter, 0U, 1U, buf);
    CHECK(pr == BH_PARTITION_OK);
    CHECK(buf[0] == 0U);

    nvme_block_adapter_remove(&r.adapter);
    pr = nvme_adapter_bh_read(&r.adapter, 0U, 1U, buf);
    CHECK(pr == BH_PARTITION_ERR_DEVICE_REMOVED);

    rig_free(&r);
    printf("  PASS\n");
}

static void test_lifecycle_ops(const char *dir) {
    (void)dir;
    printf("test_lifecycle_ops...\n");
    size_t len = 512U * 100U;
    uint8_t *img = (uint8_t *)calloc(len, 1U);
    CHECK(img);
    for (size_t i = 0; i < len; ++i) img[i] = (uint8_t)((i * 13U + 7U) & 0xFFU);
    rig_t r;
    rig_init(&r, img, len);
    free(img);

    uint64_t ops = 0U;
    uint8_t buf[512];
    for (uint64_t i = 0U; i < 20000U; ++i) {
        uint64_t lba = i % 99U;
        bh_partition_status_t pr = nvme_adapter_bh_read(&r.adapter, lba, 1U, buf);
        CHECK(pr == BH_PARTITION_OK);
        CHECK(buf[0] == (uint8_t)((lba * 512U * 13U + 7U) & 0xFFU));
        ++ops;
    }
    CHECK(ops == 20000U);
    rig_free(&r);
    printf("  lifecycle ops: %llu PASS\n", (unsigned long long)ops);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <fixture_dir>\\n", argv[0]);
        return 2;
    }
    const char *dir = argv[1];
    test_superfloppy(dir);
    test_partitioned(dir, "mbr_fat32.img", 0);
    test_partitioned(dir, "gpt_fat32.img", 1);
    test_faults(dir);
    test_lifecycle_ops(dir);
    printf("ALL integrated storage tests PASSED\\n");
    return 0;
}
