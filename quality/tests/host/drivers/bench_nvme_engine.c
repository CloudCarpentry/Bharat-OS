/* BH-STORAGE-P0-006A: host software-processing benchmark (not SSD performance). */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <time.h>

#include "nvme_protocol.h"
#include "nvme_namespace.h"
#include "nvme_queue.h"
#include "nvme_block.h"
#include "nvme_sim.h"

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static uint64_t now_ns(void) {
    struct timespec ts;
    CHECK(clock_gettime(CLOCK_MONOTONIC, &ts) == 0);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void *xaligned(size_t alignment, size_t size) {
    size_t rounded = ((size + alignment - 1U) / alignment) * alignment;
    void *p = aligned_alloc(alignment, rounded);
    CHECK(p != NULL);
    memset(p, 0, rounded);
    return p;
}

static uint64_t g_rng = 0x123456789ABCDEFULL;
static uint32_t rng_below(uint32_t n) {
    g_rng ^= g_rng << 7;
    g_rng ^= g_rng >> 9;
    g_rng ^= g_rng << 8;
    return (uint32_t)(g_rng % n);
}

static void bench_queue_engine(uint32_t depth, uint32_t total_ops) {
    size_t sq_bytes = (size_t)depth * NVME_SQE_SIZE;
    size_t cq_bytes = (size_t)depth * NVME_CQE_SIZE;
    uint8_t *sq = (uint8_t *)xaligned(4096, sq_bytes);
    uint8_t *cq = (uint8_t *)xaligned(4096, cq_bytes);
    nvme_request_t *reqs = (nvme_request_t *)xaligned(64, (size_t)depth * sizeof(nvme_request_t));
    nvme_queue_t q;
    nvme_queue_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.qid = 1U;
    cfg.depth = depth;
    cfg.sq_mem = sq;
    cfg.sq_bytes = sq_bytes;
    cfg.cq_mem = cq;
    cfg.cq_bytes = cq_bytes;
    cfg.requests = reqs;
    cfg.request_count = depth;
    CHECK(nvme_queue_init(&q, &cfg) == NVME_QUEUE_OK);

    nvme_command_t cmd;
    CHECK(nvme_cmd_flush(0U, 1U, &cmd) == NVME_CODEC_OK);

    /* Warm up. */
    for (uint32_t i = 0U; i < depth; ++i) {
        CHECK(nvme_queue_submit(&q, &cmd, 0U, NULL, NULL) == NVME_QUEUE_OK);
    }
    for (uint32_t i = 0U; i < depth; ++i) {
        nvme_command_t fetched;
        CHECK(nvme_queue_device_fetch_sq(&q, &fetched) == NVME_QUEUE_OK);
        CHECK(nvme_queue_device_complete(&q, fetched.command_id, 0U, 0U, 0U) == NVME_QUEUE_OK);
    }
    for (uint32_t i = 0U; i < depth; ++i) {
        nvme_completion_t cqe;
        uint16_t cid;
        nvme_request_state_t st;
        CHECK(nvme_queue_poll(&q, &cqe, &cid, &st) == NVME_QUEUE_OK);
    }

    uint64_t t0 = now_ns();
    uint32_t done = 0U;
    while (done < total_ops) {
        uint32_t batch = total_ops - done;
        if (batch > depth) batch = depth;
        for (uint32_t i = 0U; i < batch; ++i) {
            CHECK(nvme_queue_submit(&q, &cmd, 0U, NULL, NULL) == NVME_QUEUE_OK);
        }
        for (uint32_t i = 0U; i < batch; ++i) {
            nvme_command_t fetched;
            CHECK(nvme_queue_device_fetch_sq(&q, &fetched) == NVME_QUEUE_OK);
            CHECK(nvme_queue_device_complete(&q, fetched.command_id, 0U, 0U, 0U) == NVME_QUEUE_OK);
        }
        for (uint32_t i = 0U; i < batch; ++i) {
            nvme_completion_t cqe;
            uint16_t cid;
            nvme_request_state_t st;
            CHECK(nvme_queue_poll(&q, &cqe, &cid, &st) == NVME_QUEUE_OK);
        }
        done += batch;
    }
    uint64_t t1 = now_ns();
    double ns_per_op = (double)(t1 - t0) / (double)total_ops;
    double ops_per_sec = 1e9 / ns_per_op;
    size_t memory = sizeof(nvme_queue_t) + sq_bytes + cq_bytes +
                    (size_t)depth * sizeof(nvme_request_t);
    printf("queue depth=%4u: %8.1f ns/op  %10.0f ops/s  memory=%zu bytes\n",
           depth, ns_per_op, ops_per_sec, memory);
    CHECK(nvme_queue_quiesce(&q) == NVME_QUEUE_OK);
    CHECK(nvme_queue_destroy(&q) == NVME_QUEUE_OK);
    free(sq);
    free(cq);
    free(reqs);
}

typedef struct sim_bench_ctx {
    nvme_sim_controller_t sim;
    size_t storage_size;
    uint8_t *storage;
    uint8_t *iobuf;
    nvme_queue_t q;
    uint8_t *sq;
    uint8_t *cq;
    nvme_request_t *reqs;
} sim_bench_ctx_t;

#define BENCH_DMA_BASE 0x50000000ULL
#define BENCH_BS 512U
#define BENCH_BLOCKS 4096U
#define BENCH_DEPTH 64U

static void sim_bench_init(sim_bench_ctx_t *ctx) {
    memset(ctx, 0, sizeof(*ctx));
    ctx->storage_size = (size_t)BENCH_BLOCKS * BENCH_BS;
    ctx->storage = (uint8_t *)xaligned(4096, ctx->storage_size);
    ctx->iobuf = (uint8_t *)xaligned(4096, 8192U);
    for (size_t i = 0U; i < ctx->storage_size; ++i) {
        ctx->storage[i] = (uint8_t)(i * 17U + 3U);
    }
    nvme_sim_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.nsid = 1U;
    cfg.block_size = BENCH_BS;
    cfg.block_count = BENCH_BLOCKS;
    cfg.max_transfer_bytes = 8192U;
    cfg.page_size = 4096U;
    cfg.max_queue_depth = BENCH_DEPTH;
    cfg.max_queues = 2U;
    cfg.flush_supported = true;
    strcpy(cfg.serial, "BENCH01");
    strcpy(cfg.model, "Bench Model");
    strcpy(cfg.firmware, "1.0");
    CHECK(nvme_sim_init(&ctx->sim, &cfg, ctx->storage, ctx->storage_size) == NVME_QUEUE_OK);
    CHECK(nvme_sim_add_dma_region(&ctx->sim, BENCH_DMA_BASE, ctx->iobuf, 8192U) == NVME_QUEUE_OK);
    ctx->sq = (uint8_t *)xaligned(4096, BENCH_DEPTH * NVME_SQE_SIZE);
    ctx->cq = (uint8_t *)xaligned(4096, BENCH_DEPTH * NVME_CQE_SIZE);
    ctx->reqs = (nvme_request_t *)xaligned(64, BENCH_DEPTH * sizeof(nvme_request_t));
    nvme_queue_config_t qcfg;
    memset(&qcfg, 0, sizeof(qcfg));
    qcfg.qid = 1U;
    qcfg.depth = BENCH_DEPTH;
    qcfg.sq_mem = ctx->sq;
    qcfg.sq_bytes = BENCH_DEPTH * NVME_SQE_SIZE;
    qcfg.cq_mem = ctx->cq;
    qcfg.cq_bytes = BENCH_DEPTH * NVME_CQE_SIZE;
    qcfg.requests = ctx->reqs;
    qcfg.request_count = BENCH_DEPTH;
    CHECK(nvme_queue_init(&ctx->q, &qcfg) == NVME_QUEUE_OK);
    CHECK(nvme_sim_attach_queue(&ctx->sim, &ctx->q) == NVME_QUEUE_OK);
}

static void sim_bench_run(sim_bench_ctx_t *ctx, const char *label,
                          uint32_t ops, uint32_t blocks, bool random_lba) {
    uint64_t t0 = now_ns();
    uint32_t done = 0U;
    uint32_t lba_cursor = 0U;
    while (done < ops) {
        uint32_t batch = ops - done;
        if (batch > BENCH_DEPTH) batch = BENCH_DEPTH;
        for (uint32_t i = 0U; i < batch; ++i) {
            uint32_t lba;
            if (random_lba) {
                lba = rng_below(BENCH_BLOCKS - blocks);
            } else {
                lba = lba_cursor;
                lba_cursor += blocks;
                if (lba_cursor + blocks > BENCH_BLOCKS) lba_cursor = 0U;
            }
            nvme_command_t cmd;
            CHECK(nvme_cmd_nvm_read(0U, 1U, lba, blocks, BENCH_DMA_BASE, 0U, &cmd) == NVME_CODEC_OK);
            CHECK(nvme_queue_submit(&ctx->q, &cmd, 0U, NULL, NULL) == NVME_QUEUE_OK);
        }
        CHECK(nvme_sim_process(&ctx->sim) == NVME_QUEUE_OK);
        for (uint32_t i = 0U; i < batch; ++i) {
            nvme_completion_t cqe;
            uint16_t cid;
            nvme_request_state_t st;
            CHECK(nvme_queue_poll(&ctx->q, &cqe, &cid, &st) == NVME_QUEUE_OK);
            CHECK(st == NVME_REQ_COMPLETED);
        }
        done += batch;
    }
    uint64_t t1 = now_ns();
    double ns_per_op = (double)(t1 - t0) / (double)ops;
    double mib_per_sec = ((double)ops * (double)blocks * BENCH_BS) /
                         ((double)(t1 - t0) * 1e-9) / (1024.0 * 1024.0);
    printf("sim %-15s: %8.1f ns/op  %9.0f ops/s  (host copy %.1f MiB/s)\n",
           label, ns_per_op, 1e9 / ns_per_op, mib_per_sec);
}

static void sim_bench_free(sim_bench_ctx_t *ctx) {
    free(ctx->storage);
    free(ctx->iobuf);
    free(ctx->sq);
    free(ctx->cq);
    free(ctx->reqs);
}

int main(void) {
    printf("NVMe portable engine host benchmark (software processing only)\n");
    printf("outstanding request metadata sizeof(nvme_request_t) = %zu bytes\n",
           sizeof(nvme_request_t));
    static const uint32_t depths[] = {16U, 64U, 256U, 1024U};
    for (size_t i = 0U; i < sizeof(depths) / sizeof(depths[0]); ++i) {
        bench_queue_engine(depths[i], 200000U);
    }

    sim_bench_ctx_t ctx;
    sim_bench_init(&ctx);
    sim_bench_run(&ctx, "seq read 4KiB", 50000U, 8U, false);
    sim_bench_run(&ctx, "random read 512B", 50000U, 1U, true);
    sim_bench_free(&ctx);
    return 0;
}
