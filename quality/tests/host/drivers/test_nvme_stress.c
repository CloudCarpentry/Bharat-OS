/* BH-STORAGE-P0-006A: deterministic malformed-input and queue lifecycle stress. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include "nvme_protocol.h"
#include "nvme_namespace.h"
#include "nvme_queue.h"
#include "nvme_sim.h"

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static uint64_t g_rng = 0x9E3779B97F4A7C15ULL;

static uint64_t rng_next(void) {
    g_rng ^= g_rng << 7;
    g_rng ^= g_rng >> 9;
    g_rng ^= g_rng << 8;
    return g_rng;
}

static uint32_t rng_below(uint32_t bound) {
    return (uint32_t)(rng_next() % (uint64_t)bound);
}

static void *xaligned(size_t alignment, size_t size) {
    size_t rounded = ((size + alignment - 1U) / alignment) * alignment;
    void *p = aligned_alloc(alignment, rounded);
    CHECK(p != NULL);
    memset(p, 0, rounded);
    return p;
}

static void wr16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static void wr64(uint8_t *p, uint64_t v) {
    wr32(p, (uint32_t)(v & 0xFFFFFFFFULL));
    wr32(p + 4, (uint32_t)((v >> 32) & 0xFFFFFFFFULL));
}

static void wr_padded(uint8_t *dst, size_t len, const char *s) {
    size_t i = 0U;
    while (i < len && s[i] != '\0') {
        dst[i] = (uint8_t)s[i];
        i++;
    }
    while (i < len) dst[i++] = 0x20U;
}

static void build_good_ctrl(uint8_t buf[4096]) {
    memset(buf, 0, 4096);
    wr16(buf + 0, 0x1B36U);
    wr16(buf + 2, 0x1B36U);
    wr_padded(buf + 4, 20, "STRESS001");
    wr_padded(buf + 24, 40, "Stress NVMe Model");
    wr_padded(buf + 64, 8, "9.9.9");
    buf[77] = 1U;
    wr16(buf + 78, 1U);
    buf[512] = 0x44U;
    buf[513] = 0x44U;
    wr16(buf + 514, 16U);
    wr32(buf + 516, 1U);
    wr16(buf + 520, NVME_ONCS_COMPARE | NVME_ONCS_WRITE_ZEROES);
    buf[525] = 1U;
}

static void build_good_ns(uint8_t buf[4096]) {
    memset(buf, 0, 4096);
    wr64(buf + 0, 1024U);
    wr64(buf + 8, 1024U);
    wr64(buf + 16, 16U);
    buf[25] = 1U;
    buf[26] = 0U;
    wr32(buf + 128, (9U << 16));
    wr32(buf + 132, (12U << 16));
}

static bool cstr_within(const char *s, size_t max_len) {
    size_t i;
    for (i = 0U; i < max_len; ++i) {
        if (s[i] == '\0') return true;
    }
    return false;
}

static void run_malformed_iterations(uint32_t iterations) {
    uint8_t buf[4096];
    uint8_t good_ctrl[4096];
    uint8_t good_ns[4096];
    build_good_ctrl(good_ctrl);
    build_good_ns(good_ns);

    uint32_t i;
    for (i = 0U; i < iterations; ++i) {
        if ((i & 1U) == 0U) {
            size_t j = 0U;
            while (j < sizeof(buf)) {
                uint64_t v = rng_next();
                size_t k;
                for (k = 0U; k < 8U && j < sizeof(buf); ++k, ++j) {
                    buf[j] = (uint8_t)((v >> (k * 8U)) & 0xFFU);
                }
            }
        } else {
            memcpy(buf, ((i & 2U) == 0U) ? good_ctrl : good_ns, sizeof(buf));
            uint32_t flips = 1U + rng_below(6U);
            uint32_t f;
            for (f = 0U; f < flips; ++f) {
                uint32_t pos = rng_below((uint32_t)sizeof(buf));
                buf[pos] ^= (uint8_t)(1U << (rng_below(8U)));
            }
        }

        /* Command decode/encode and validation must never fault. */
        nvme_command_t cmd;
        nvme_cmd_decode(buf, &cmd);
        nvme_codec_status_t v1 = nvme_cmd_validate_basic(&cmd);
        CHECK(v1 == NVME_CODEC_OK || v1 == NVME_CODEC_INVALID_ARGUMENT ||
              v1 == NVME_CODEC_UNSUPPORTED || v1 == NVME_CODEC_OUT_OF_RANGE ||
              v1 == NVME_CODEC_OVERFLOW);

        nvme_cmd_caps_t caps;
        caps.supported_commands = (uint32_t)rng_next();
        uint32_t limits[4] = {0U, 1U, 512U, 65536U};
        caps.max_transfer_bytes = limits[rng_below(4U)];
        caps.min_page_size = (rng_below(3U) == 0U) ? 0U
                             : ((rng_below(2U) == 0U) ? 4096U : 65536U);
        caps.max_queue_depth = (uint16_t)(1U + rng_below(64U));
        uint32_t vpage = (rng_below(4U) == 0U) ? 0U
                        : ((rng_below(2U) == 0U) ? 4096U : 65536U);
        nvme_codec_status_t v2 = nvme_cmd_validate(&cmd, &caps, vpage);
        CHECK(v2 == NVME_CODEC_OK || v2 == NVME_CODEC_INVALID_ARGUMENT ||
              v2 == NVME_CODEC_UNSUPPORTED || v2 == NVME_CODEC_OUT_OF_RANGE ||
              v2 == NVME_CODEC_OVERFLOW);

        uint8_t enc[NVME_SQE_SIZE];
        nvme_cmd_encode(&cmd, enc);
        nvme_command_t cmd2;
        nvme_cmd_decode(enc, &cmd2);
        CHECK(memcmp(&cmd, &cmd2, sizeof(cmd)) == 0);

        /* Completion decode/encode helper invariants. */
        nvme_completion_t cqe;
        nvme_cqe_decode(buf, &cqe);
        uint8_t cenc[NVME_CQE_SIZE];
        nvme_cqe_encode(&cqe, cenc);
        nvme_completion_t cqe2;
        nvme_cqe_decode(cenc, &cqe2);
        CHECK(cqe.result == cqe2.result && cqe.sq_head == cqe2.sq_head &&
              cqe.sq_id == cqe2.sq_id && cqe.command_id == cqe2.command_id &&
              cqe.status_field == cqe2.status_field);
        CHECK(nvme_cqe_status_type(&cqe) < 8U);
        uint16_t status = nvme_status_make(nvme_cqe_status_type(&cqe),
                                           nvme_cqe_status_code(&cqe),
                                           nvme_cqe_dnr(&cqe));
        CHECK(nvme_cqe_status_type(&(nvme_completion_t){ .status_field = status }) ==
              nvme_cqe_status_type(&cqe));

        /* Controller Identify parser invariants. */
        nvme_controller_info_t ctrl;
        nvme_codec_status_t cp = nvme_parse_controller_identify(buf, sizeof(buf), &ctrl);
        if (cp == NVME_CODEC_OK) {
            CHECK(ctrl.valid);
            CHECK(ctrl.min_sqes <= ctrl.max_sqes && ctrl.max_sqes <= 15U);
            CHECK(ctrl.min_cqes <= ctrl.max_cqes && ctrl.max_cqes <= 15U);
            CHECK(cstr_within(ctrl.serial, sizeof(ctrl.serial)));
            CHECK(cstr_within(ctrl.model, sizeof(ctrl.model)));
            CHECK(cstr_within(ctrl.firmware, sizeof(ctrl.firmware)));
        } else {
            CHECK(!ctrl.valid);
        }

        /* Namespace Identify parser invariants. */
        nvme_namespace_info_t ns;
        uint32_t nsid = 1U + rng_below(16U);
        uint32_t page = (rng_below(2U) == 0U) ? 4096U : 65536U;
        nvme_codec_status_t np =
            nvme_parse_namespace_identify(buf, sizeof(buf), nsid, NULL, page, &ns);
        if (np == NVME_CODEC_OK) {
            CHECK(ns.valid);
            CHECK(ns.logical_block_size == 512U || ns.logical_block_size == 1024U ||
                  ns.logical_block_size == 2048U || ns.logical_block_size == 4096U);
            CHECK(ns.nsze > 0U && ns.nsze <= UINT64_MAX / ns.logical_block_size);
            CHECK(ns.capacity_bytes == ns.nsze * (uint64_t)ns.logical_block_size);
            CHECK(ns.active_lba_format <= ns.nlbaf);
            CHECK(ns.nlbaf < NVME_MAX_LBA_FORMATS);
            CHECK(ns.lba_format_count == (uint8_t)(ns.nlbaf + 1U));
        } else {
            CHECK(!ns.valid);
        }

        /* Namespace list parser invariants. */
        uint32_t ids[8];
        size_t count = 0U;
        nvme_codec_status_t lp = nvme_parse_ns_list(buf, sizeof(buf), ids, 8U, &count);
        if (lp == NVME_CODEC_OK) {
            CHECK(count <= 8U);
            size_t k;
            for (k = 0U; k < count; ++k) {
                CHECK(ids[k] != 0U && ids[k] != 0xFFFFFFFFU);
            }
        }
    }
}

/* ------------------- randomized queue lifecycle ------------------- */

#define RAND_NSID     1U
#define RAND_BLOCK_SZ 512U
#define RAND_BLOCKS   128U
#define RAND_PAGE     4096U
#define RAND_POOL     32U
#define RAND_QDEPTH   8U
#define RAND_QCOUNT   2U
#define RAND_DMA_BASE 0x40000000ULL

typedef struct pending_info {
    bool used;
    int pool_idx;
    bool is_write;
    bool is_read;
    bool is_flush;
    uint32_t lba;
    uint32_t seed;
} pending_info_t;

typedef struct rand_fixture {
    nvme_sim_controller_t sim;
    size_t storage_size;
    uint8_t *storage;
    uint8_t *model;
    uint8_t *pool;
    nvme_queue_t queues[RAND_QCOUNT];
    uint8_t *sq[RAND_QCOUNT];
    uint8_t *cq[RAND_QCOUNT];
    nvme_request_t *reqs[RAND_QCOUNT];
    pending_info_t pending[RAND_QCOUNT][RAND_QDEPTH];
    bool pool_busy[RAND_POOL];
    uint64_t submitted;
    uint64_t completed;
    uint64_t reads_checked;
    uint64_t writes_done;
    uint64_t flushes_done;
    uint64_t full_rejects;
} rand_fixture_t;

static uint8_t init_storage_byte(uint32_t lba, uint32_t off) {
    return (uint8_t)(((lba * 37U) ^ (off * 13U) ^ 0x5AU) & 0xFFU);
}

static void fill_pattern(uint8_t *buf, uint32_t seed) {
    uint32_t i;
    for (i = 0U; i < RAND_BLOCK_SZ; ++i) {
        buf[i] = (uint8_t)(((seed * 73U) ^ (i * 29U) ^ (i >> 3)) & 0xFFU);
    }
}

static void rand_fixture_init(rand_fixture_t *fx) {
    memset(fx, 0, sizeof(*fx));
    fx->storage_size = (size_t)RAND_BLOCKS * RAND_BLOCK_SZ;
    fx->storage = (uint8_t *)xaligned(4096, fx->storage_size);
    fx->model = (uint8_t *)xaligned(4096, fx->storage_size);
    fx->pool = (uint8_t *)xaligned(4096, (size_t)RAND_POOL * RAND_PAGE);
    uint32_t lba, off;
    for (lba = 0U; lba < RAND_BLOCKS; ++lba) {
        for (off = 0U; off < RAND_BLOCK_SZ; ++off) {
            uint8_t v = init_storage_byte(lba, off);
            fx->storage[(size_t)lba * RAND_BLOCK_SZ + off] = v;
            fx->model[(size_t)lba * RAND_BLOCK_SZ + off] = v;
        }
    }

    nvme_sim_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.nsid = RAND_NSID;
    cfg.block_size = RAND_BLOCK_SZ;
    cfg.block_count = RAND_BLOCKS;
    cfg.max_transfer_bytes = RAND_PAGE;
    cfg.page_size = RAND_PAGE;
    cfg.max_queue_depth = RAND_QDEPTH;
    cfg.max_queues = RAND_QCOUNT + 1U;
    cfg.read_only = false;
    cfg.flush_supported = true;
    strcpy(cfg.serial, "RANDOM01");
    strcpy(cfg.model, "Random Model");
    strcpy(cfg.firmware, "1.0");
    CHECK(nvme_sim_init(&fx->sim, &cfg, fx->storage, fx->storage_size) == NVME_QUEUE_OK);
    CHECK(nvme_sim_add_dma_region(&fx->sim, RAND_DMA_BASE, fx->pool,
                                  RAND_POOL * RAND_PAGE) == NVME_QUEUE_OK);

    uint32_t qi;
    for (qi = 0U; qi < RAND_QCOUNT; ++qi) {
        size_t sq_bytes = (size_t)RAND_QDEPTH * NVME_SQE_SIZE;
        size_t cq_bytes = (size_t)RAND_QDEPTH * NVME_CQE_SIZE;
        fx->sq[qi] = (uint8_t *)xaligned(4096, sq_bytes);
        fx->cq[qi] = (uint8_t *)xaligned(4096, cq_bytes);
        fx->reqs[qi] = (nvme_request_t *)xaligned(64, (size_t)RAND_QDEPTH * sizeof(nvme_request_t));
        nvme_queue_config_t qcfg;
        memset(&qcfg, 0, sizeof(qcfg));
        qcfg.qid = qi + 1U;
        qcfg.depth = RAND_QDEPTH;
        qcfg.sq_mem = fx->sq[qi];
        qcfg.sq_bytes = sq_bytes;
        qcfg.cq_mem = fx->cq[qi];
        qcfg.cq_bytes = cq_bytes;
        qcfg.requests = fx->reqs[qi];
        qcfg.request_count = RAND_QDEPTH;
        CHECK(nvme_queue_init(&fx->queues[qi], &qcfg) == NVME_QUEUE_OK);
        CHECK(nvme_sim_attach_queue(&fx->sim, &fx->queues[qi]) == NVME_QUEUE_OK);
    }
}

static void rand_fixture_free(rand_fixture_t *fx) {
    uint32_t qi;
    for (qi = 0U; qi < RAND_QCOUNT; ++qi) {
        free(fx->sq[qi]);
        free(fx->cq[qi]);
        free(fx->reqs[qi]);
    }
    free(fx->storage);
    free(fx->model);
    free(fx->pool);
}

static bool lba_in_flight(const rand_fixture_t *fx, uint32_t lba) {
    uint32_t qi, c;
    for (qi = 0U; qi < RAND_QCOUNT; ++qi) {
        for (c = 0U; c < RAND_QDEPTH; ++c) {
            const pending_info_t *p = &fx->pending[qi][c];
            if (p->used && (p->is_write || p->is_read) && p->lba == lba) {
                return true;
            }
        }
    }
    return false;
}

static int alloc_pool(rand_fixture_t *fx) {
    uint32_t i;
    for (i = 0U; i < RAND_POOL; ++i) {
        if (!fx->pool_busy[i]) {
            fx->pool_busy[i] = true;
            return (int)i;
        }
    }
    return -1;
}

static void release_pool(rand_fixture_t *fx, int idx) {
    if (idx >= 0) {
        fx->pool_busy[(uint32_t)idx] = false;
    }
}

static void poll_queue_random(rand_fixture_t *fx, uint32_t qi, uint32_t max_polls) {
    uint32_t n;
    for (n = 0U; n < max_polls; ++n) {
        nvme_completion_t cqe;
        uint16_t cid;
        nvme_request_state_t st;
        nvme_queue_result_t before = nvme_queue_poll(&fx->queues[qi], &cqe, &cid, &st);
        if (before == NVME_QUEUE_EMPTY) {
            return;
        }
        CHECK(before == NVME_QUEUE_OK);
        /* Restore by recording the same completion is not possible; instead
         * handle directly using the already consumed result. */
        CHECK(cid >= 1U && cid <= RAND_QDEPTH);
        pending_info_t *p = &fx->pending[qi][cid - 1U];
        CHECK(p->used);
        CHECK(st == NVME_REQ_COMPLETED);
        if (p->is_read) {
            uint8_t *buf = fx->pool + (size_t)(uint32_t)p->pool_idx * RAND_PAGE;
            CHECK(memcmp(buf, fx->model + (size_t)p->lba * RAND_BLOCK_SZ,
                         RAND_BLOCK_SZ) == 0);
            fx->reads_checked++;
        } else if (p->is_write) {
            fx->writes_done++;
        } else if (p->is_flush) {
            fx->flushes_done++;
        }
        release_pool(fx, p->pool_idx);
        memset(p, 0, sizeof(*p));
        fx->completed++;
    }
}

static void submit_random(rand_fixture_t *fx) {
    uint32_t qi = rng_below(RAND_QCOUNT);
    uint32_t kind = rng_below(10U);
    nvme_command_t cmd;
    int pool_idx = -1;
    uint32_t lba = 0U;
    uint32_t seed = 0U;
    pending_info_t info;
    memset(&info, 0, sizeof(info));
    info.pool_idx = -1;

    if (kind == 0U) {
        if (nvme_cmd_flush(0U, RAND_NSID, &cmd) != NVME_CODEC_OK) return;
        info.is_flush = true;
    } else {
        lba = rng_below(RAND_BLOCKS);
        if (lba_in_flight(fx, lba)) {
            return;
        }
        pool_idx = alloc_pool(fx);
        if (pool_idx < 0) {
            return;
        }
        seed = (uint32_t)rng_next();
        uint8_t *buf = fx->pool + (size_t)(uint32_t)pool_idx * RAND_PAGE;
        uint64_t dma = RAND_DMA_BASE + (uint64_t)(uint32_t)pool_idx * RAND_PAGE;
        if (kind <= 4U) {
            fill_pattern(buf, seed);
            if (nvme_cmd_nvm_write(0U, RAND_NSID, lba, 1U, dma, 0U, &cmd) != NVME_CODEC_OK) {
                release_pool(fx, pool_idx);
                return;
            }
            info.is_write = true;
        } else {
            memset(buf, 0xA5, RAND_BLOCK_SZ);
            if (nvme_cmd_nvm_read(0U, RAND_NSID, lba, 1U, dma, 0U, &cmd) != NVME_CODEC_OK) {
                release_pool(fx, pool_idx);
                return;
            }
            info.is_read = true;
        }
        info.pool_idx = pool_idx;
        info.lba = lba;
        info.seed = seed;
    }

    uint16_t cid = 0U;
    nvme_queue_result_t r = nvme_queue_submit(&fx->queues[qi], &cmd, fx->sim.now_ns,
                                              NULL, &cid);
    if (r == NVME_QUEUE_ERR_FULL) {
        release_pool(fx, pool_idx);
        fx->full_rejects++;
        return;
    }
    CHECK(r == NVME_QUEUE_OK);
    CHECK(cid >= 1U && cid <= RAND_QDEPTH);
    CHECK(!fx->pending[qi][cid - 1U].used);
    if (info.is_write) {
        uint8_t *buf = fx->pool + (size_t)(uint32_t)pool_idx * RAND_PAGE;
        memcpy(fx->model + (size_t)lba * RAND_BLOCK_SZ, buf, RAND_BLOCK_SZ);
    }
    info.used = true;
    fx->pending[qi][cid - 1U] = info;
    fx->submitted++;
}

static void run_random_lifecycle(uint32_t iterations) {
    rand_fixture_t fx;
    rand_fixture_init(&fx);

    uint32_t i;
    for (i = 0U; i < iterations; ++i) {
        if (rng_below(3U) == 0U) {
            uint64_t delay = (uint64_t)rng_below(4U);
            CHECK(nvme_sim_set_default_delay(&fx.sim, delay) == NVME_QUEUE_OK);
        }
        CHECK(nvme_sim_advance(&fx.sim, (uint64_t)rng_below(5U)) == NVME_QUEUE_OK);
        if (rng_below(10U) < 7U) {
            submit_random(&fx);
        }
        CHECK(nvme_sim_process(&fx.sim) == NVME_QUEUE_OK);
        if (rng_below(2U) == 0U) {
            poll_queue_random(&fx, 0U, 1U + rng_below(RAND_QDEPTH));
        }
        if (rng_below(2U) == 0U) {
            poll_queue_random(&fx, 1U, 1U + rng_below(RAND_QDEPTH));
        }
    }

    /* Drain all work and verify final storage matches the model. */
    CHECK(nvme_sim_set_default_delay(&fx.sim, 0U) == NVME_QUEUE_OK);
    CHECK(nvme_sim_advance(&fx.sim, 1000000000ULL) == NVME_QUEUE_OK);
    uint32_t guard;
    for (guard = 0U; guard < 10000U; ++guard) {
        CHECK(nvme_sim_process(&fx.sim) == NVME_QUEUE_OK);
        poll_queue_random(&fx, 0U, RAND_QDEPTH);
        poll_queue_random(&fx, 1U, RAND_QDEPTH);
        bool any_pending = false;
        uint32_t qi, c;
        for (qi = 0U; qi < RAND_QCOUNT; ++qi) {
            for (c = 0U; c < RAND_QDEPTH; ++c) {
                if (fx.pending[qi][c].used) any_pending = true;
            }
        }
        if (!any_pending && nvme_sim_pending_count(&fx.sim) == 0U &&
            nvme_queue_outstanding(&fx.queues[0]) == 0U &&
            nvme_queue_outstanding(&fx.queues[1]) == 0U) {
            break;
        }
    }
    CHECK(guard < 10000U);
    CHECK(memcmp(fx.storage, fx.model, fx.storage_size) == 0);
    CHECK(fx.completed == fx.submitted);
    CHECK(fx.writes_done > 0U && fx.reads_checked > 0U && fx.flushes_done > 0U);
    CHECK(fx.pool_busy[0] == false);
    printf("  randomized lifecycle: submitted=%llu completed=%llu full_rejects=%llu "
           "writes=%llu reads_checked=%llu flushes=%llu\n",
           (unsigned long long)fx.submitted, (unsigned long long)fx.completed,
           (unsigned long long)fx.full_rejects,
           (unsigned long long)fx.writes_done,
           (unsigned long long)fx.reads_checked,
           (unsigned long long)fx.flushes_done);
    rand_fixture_free(&fx);
}

int main(void) {
    printf("NVMe stress tests\n");
    printf("  malformed-input iterations: 100000\n");
    run_malformed_iterations(100000U);
    printf("  malformed-input parser/codec invariants passed\n");
    printf("  randomized queue lifecycle operations: 20000\n");
    run_random_lifecycle(20000U);
    printf("PASS: stress suite\n");
    return 0;
}
