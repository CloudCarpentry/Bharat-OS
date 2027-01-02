/* BH-STORAGE-P0-006A: queue engine and deterministic simulated controller tests. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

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

static int g_sections = 0;

static void section(const char *name) {
    printf("  %s...\n", name);
    g_sections++;
}

static void *xaligned(size_t alignment, size_t size) {
    size_t rounded = ((size + alignment - 1U) / alignment) * alignment;
    void *p = aligned_alloc(alignment, rounded);
    CHECK(p != NULL);
    memset(p, 0, rounded);
    return p;
}

typedef struct cb_state {
    uint32_t ring_sq_count;
    uint32_t ring_cq_count;
    uint16_t last_sq_tail;
    uint16_t last_cq_head;
    uint32_t done_count;
    uint16_t last_done_cid;
    nvme_request_state_t last_done_state;
    uint8_t last_done_sct;
    uint8_t last_done_sc;
    uint32_t failed_count;
    uint32_t timed_out_count;
    uint32_t cancelled_count;
} cb_state_t;

static void cb_ring_sq(void *ctx, uint32_t qid, uint16_t value) {
    (void)qid;
    cb_state_t *s = (cb_state_t *)ctx;
    s->ring_sq_count++;
    s->last_sq_tail = value;
}

static void cb_ring_cq(void *ctx, uint32_t qid, uint16_t value) {
    (void)qid;
    cb_state_t *s = (cb_state_t *)ctx;
    s->ring_cq_count++;
    s->last_cq_head = value;
}

static void cb_done(void *ctx, uint32_t qid, uint16_t cid,
                    nvme_request_state_t state,
                    const nvme_completion_t *completion, void *cookie) {
    (void)qid;
    (void)cookie;
    cb_state_t *s = (cb_state_t *)ctx;
    s->done_count++;
    s->last_done_cid = cid;
    s->last_done_state = state;
    if (completion) {
        s->last_done_sct = nvme_cqe_status_type(completion);
        s->last_done_sc = nvme_cqe_status_code(completion);
    }
    if (state == NVME_REQ_FAILED) s->failed_count++;
    if (state == NVME_REQ_TIMED_OUT) s->timed_out_count++;
    if (state == NVME_REQ_CANCELLED) s->cancelled_count++;
}

typedef struct tq {
    nvme_queue_t q;
    uint8_t *sq;
    uint8_t *cq;
    nvme_request_t *reqs;
    cb_state_t cb;
} tq_t;

static void tq_init(tq_t *tq, uint32_t qid, uint32_t depth, bool admin) {
    memset(tq, 0, sizeof(*tq));
    size_t sq_bytes = (size_t)depth * NVME_SQE_SIZE;
    size_t cq_bytes = (size_t)depth * NVME_CQE_SIZE;
    tq->sq = (uint8_t *)xaligned(4096, sq_bytes);
    tq->cq = (uint8_t *)xaligned(4096, cq_bytes);
    tq->reqs = (nvme_request_t *)xaligned(64, (size_t)depth * sizeof(nvme_request_t));
    nvme_queue_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.qid = qid;
    cfg.depth = depth;
    cfg.sq_mem = tq->sq;
    cfg.sq_bytes = sq_bytes;
    cfg.cq_mem = tq->cq;
    cfg.cq_bytes = cq_bytes;
    cfg.requests = tq->reqs;
    cfg.request_count = depth;
    cfg.admin_queue = admin;
    cfg.callbacks.ctx = &tq->cb;
    cfg.callbacks.ring_sq = cb_ring_sq;
    cfg.callbacks.ring_cq = cb_ring_cq;
    cfg.callbacks.on_done = cb_done;
    CHECK(nvme_queue_init(&tq->q, &cfg) == NVME_QUEUE_OK);
}

static void tq_free(tq_t *tq) {
    free(tq->sq);
    free(tq->cq);
    free(tq->reqs);
    memset(tq, 0, sizeof(*tq));
}

static void submit_flush(tq_t *tq, uint64_t now, uint16_t *cid) {
    nvme_command_t cmd;
    CHECK(nvme_cmd_flush(0U, 1U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&tq->q, &cmd, now, NULL, cid) == NVME_QUEUE_OK);
}

static void test_queue_init_and_memory(void) {
    section("queue init validation, memory sizing and configurable depth");

    size_t sq_b = 0U, cq_b = 0U, rc = 0U;
    CHECK(nvme_queue_memory_requirements(16U, &sq_b, &cq_b, &rc));
    CHECK(sq_b == 16U * 64U && cq_b == 16U * 16U && rc == 16U);
    CHECK(!nvme_queue_memory_requirements(1U, &sq_b, &cq_b, &rc));
    CHECK(!nvme_queue_memory_requirements(NVME_MAX_QUEUE_DEPTH + 1U, &sq_b, &cq_b, &rc));

    nvme_queue_t q;
    nvme_queue_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    CHECK(nvme_queue_init(NULL, &cfg) == NVME_QUEUE_ERR_INVALID_ARGUMENT);
    CHECK(nvme_queue_init(&q, NULL) == NVME_QUEUE_ERR_INVALID_ARGUMENT);
    cfg.qid = 1U;
    cfg.depth = 4U;
    cfg.requests = NULL;
    CHECK(nvme_queue_init(&q, &cfg) == NVME_QUEUE_ERR_INVALID_ARGUMENT);

    _Alignas(64) uint8_t sq[4U * 64U];
    _Alignas(64) uint8_t cq[4U * 16U];
    nvme_request_t reqs[4];
    memset(sq, 0, sizeof(sq));
    memset(cq, 0, sizeof(cq));
    memset(reqs, 0, sizeof(reqs));
    cfg.sq_mem = sq;
    cfg.sq_bytes = sizeof(sq);
    cfg.cq_mem = cq;
    cfg.cq_bytes = sizeof(cq);
    cfg.requests = reqs;
    cfg.request_count = 4U;
    cfg.sq_mem = sq + 1; /* misaligned SQ */
    CHECK(nvme_queue_init(&q, &cfg) == NVME_QUEUE_ERR_INVALID_ARGUMENT);
    cfg.sq_mem = sq;
    cfg.cq_mem = cq + 1; /* misaligned CQ */
    CHECK(nvme_queue_init(&q, &cfg) == NVME_QUEUE_ERR_INVALID_ARGUMENT);
    cfg.cq_mem = cq;
    CHECK(nvme_queue_init(&q, &cfg) == NVME_QUEUE_OK);
    CHECK(nvme_queue_destroy(&q) == NVME_QUEUE_ERR_BAD_STATE);
    CHECK(nvme_queue_quiesce(&q) == NVME_QUEUE_OK);
    CHECK(nvme_queue_destroy(&q) == NVME_QUEUE_OK);
    /* Admin/IO queue ID rules. */
    cfg.admin_queue = true;
    cfg.qid = 1U;
    CHECK(nvme_queue_init(&q, &cfg) == NVME_QUEUE_ERR_INVALID_ARGUMENT);
    cfg.admin_queue = false;
    cfg.qid = 0U;
    CHECK(nvme_queue_init(&q, &cfg) == NVME_QUEUE_ERR_INVALID_ARGUMENT);
    cfg.qid = 1U;
    cfg.depth = 1U;
    CHECK(nvme_queue_init(&q, &cfg) == NVME_QUEUE_ERR_INVALID_ARGUMENT);

    tq_t tq;
    tq_init(&tq, 1U, 16U, false);
    CHECK(nvme_queue_get_state(&tq.q) == NVME_QUEUE_STATE_ACTIVE);
    CHECK(nvme_queue_outstanding(&tq.q) == 0U);
    CHECK(nvme_queue_free_cids(&tq.q) == 16U);
    CHECK(nvme_queue_destroy(&tq.q) == NVME_QUEUE_ERR_BAD_STATE);
    CHECK(nvme_queue_quiesce(&tq.q) == NVME_QUEUE_OK);
    CHECK(nvme_queue_destroy(&tq.q) == NVME_QUEUE_OK);
    tq_free(&tq);
}

static void test_queue_ring_phase_and_out_of_order(void) {
    section("queue wraparound, phase transitions and out-of-order completion");

    tq_t tq;
    tq_init(&tq, 1U, 4U, false);

    for (uint32_t cycle = 0U; cycle < 6U; ++cycle) {
        uint16_t cids[4];
        for (uint32_t i = 0U; i < 4U; ++i) {
            submit_flush(&tq, 100U + cycle * 10U + i, &cids[i]);
            CHECK(cids[i] == (uint16_t)(i + 1U));
        }
        CHECK(tq.q.outstanding == 4U);
        CHECK(tq.cb.ring_sq_count == cycle * 4U + 4U);
        CHECK(tq.cb.last_sq_tail == 0U); /* wrapped after 4 writes */
        nvme_command_t cmd;
        memset(&cmd, 0xFF, sizeof(cmd));
        CHECK(nvme_queue_submit(&tq.q, &cmd, 0U, NULL, NULL) ==
              NVME_QUEUE_ERR_INVALID_ARGUMENT); /* malformed cmd rejected */
        nvme_command_t extra;
        CHECK(nvme_cmd_flush(0U, 1U, &extra) == NVME_CODEC_OK);
        CHECK(nvme_queue_submit(&tq.q, &extra, 0U, NULL, NULL) == NVME_QUEUE_ERR_FULL);

        /* Device fetches all four; decode and check queue order and CIDs. */
        for (uint32_t i = 0U; i < 4U; ++i) {
            CHECK(nvme_queue_device_fetch_sq(&tq.q, &cmd) == NVME_QUEUE_OK);
            CHECK(cmd.opcode == NVME_OP_NVM_FLUSH && cmd.nsid == 1U);
            CHECK(cmd.command_id == (uint16_t)(i + 1U));
        }
        CHECK(nvme_queue_device_fetch_sq(&tq.q, &cmd) == NVME_QUEUE_EMPTY);

        /* Complete out of order: 3, 1, 4 (failure), 2. */
        CHECK(nvme_queue_device_complete(&tq.q, 3U, 0U, 0U, 0U) == NVME_QUEUE_OK);
        CHECK(nvme_queue_device_complete(&tq.q, 1U, 0U, 0U, 0U) == NVME_QUEUE_OK);
        CHECK(nvme_queue_device_complete(&tq.q, 4U, 0U, NVME_SCT_GENERIC,
                                         NVME_SC_INVALID_FIELD) == NVME_QUEUE_OK);
        CHECK(nvme_queue_device_complete(&tq.q, 2U, 0U, 0U, 0U) == NVME_QUEUE_OK);

        /* Device phase toggles when its CQ tail wraps. */
        CHECK(tq.q.dev_cq_phase == (uint8_t)((cycle & 1U) ? 1U : 0U));

        nvme_completion_t cqe;
        uint16_t cid;
        nvme_request_state_t state;
        CHECK(nvme_queue_poll(&tq.q, &cqe, &cid, &state) == NVME_QUEUE_OK);
        CHECK(cid == 3U && state == NVME_REQ_COMPLETED);
        CHECK(nvme_queue_poll(&tq.q, &cqe, &cid, &state) == NVME_QUEUE_OK);
        CHECK(cid == 1U && state == NVME_REQ_COMPLETED);
        CHECK(nvme_queue_poll(&tq.q, &cqe, &cid, &state) == NVME_QUEUE_OK);
        CHECK(cid == 4U && state == NVME_REQ_FAILED);
        CHECK(nvme_cqe_status_code(&cqe) == NVME_SC_INVALID_FIELD);
        CHECK(nvme_queue_poll(&tq.q, &cqe, &cid, &state) == NVME_QUEUE_OK);
        CHECK(cid == 2U && state == NVME_REQ_COMPLETED);
        CHECK(nvme_queue_poll(&tq.q, &cqe, &cid, &state) == NVME_QUEUE_EMPTY);
        CHECK(tq.q.outstanding == 0U);
        CHECK(nvme_queue_free_cids(&tq.q) == 4U);

        /* After a full CQ wrap the old entries have the wrong phase. */
        if ((cycle & 1U) == 1U) {
            CHECK(nvme_queue_poll(&tq.q, &cqe, &cid, &state) == NVME_QUEUE_EMPTY);
        }
    }
    CHECK(tq.cb.done_count == 24U);
    CHECK(tq.cb.failed_count == 6U);
    CHECK(nvme_queue_quiesce(&tq.q) == NVME_QUEUE_OK);
    CHECK(nvme_queue_destroy(&tq.q) == NVME_QUEUE_OK);
    tq_free(&tq);
}

static void test_queue_saturation_and_no_overwrite(void) {
    section("queue full, command ID exhaustion and preserving unconsumed SQ entries");

    tq_t tq;
    tq_init(&tq, 1U, 4U, false);
    uint16_t cids[4];
    for (uint32_t i = 0U; i < 4U; ++i) {
        submit_flush(&tq, 10U + i, &cids[i]);
    }
    uint8_t before[4U * NVME_SQE_SIZE];
    memcpy(before, tq.sq, sizeof(before));

    nvme_command_t extra;
    CHECK(nvme_cmd_flush(0U, 1U, &extra) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&tq.q, &extra, 99U, NULL, NULL) == NVME_QUEUE_ERR_FULL);
    CHECK(memcmp(before, tq.sq, sizeof(before)) == 0);

    nvme_command_t fetched;
    CHECK(nvme_queue_device_fetch_sq(&tq.q, &fetched) == NVME_QUEUE_OK);
    CHECK(fetched.command_id == 1U);
    /* Device consumed one, but all four CIDs are still outstanding. */
    CHECK(nvme_queue_submit(&tq.q, &extra, 99U, NULL, NULL) == NVME_QUEUE_ERR_FULL);
    CHECK(memcmp(before, tq.sq, sizeof(before)) == 0);

    /* Complete command 1 and poll; one CID and one SQ slot become free. */
    CHECK(nvme_queue_device_complete(&tq.q, 1U, 0U, 0U, 0U) == NVME_QUEUE_OK);
    nvme_completion_t cqe;
    uint16_t cid;
    nvme_request_state_t state;
    CHECK(nvme_queue_poll(&tq.q, &cqe, &cid, &state) == NVME_QUEUE_OK);
    CHECK(cid == 1U && state == NVME_REQ_COMPLETED);
    uint16_t new_cid;
    CHECK(nvme_queue_submit(&tq.q, &extra, 100U, NULL, &new_cid) == NVME_QUEUE_OK);
    CHECK(new_cid == 1U);
    /* Unconsumed slots 1..3 are unchanged; only the consumed slot 0 changed. */
    CHECK(memcmp(before + NVME_SQE_SIZE, tq.sq + NVME_SQE_SIZE,
                 3U * NVME_SQE_SIZE) == 0);
    /* Next fetched command is still old cid 2, then 3, then 4, then new 1. */
    for (uint16_t expect = 2U; expect <= 4U; ++expect) {
        CHECK(nvme_queue_device_fetch_sq(&tq.q, &fetched) == NVME_QUEUE_OK);
        CHECK(fetched.command_id == expect);
    }
    CHECK(nvme_queue_device_fetch_sq(&tq.q, &fetched) == NVME_QUEUE_OK);
    CHECK(fetched.command_id == 1U);

    CHECK(nvme_queue_quiesce(&tq.q) == NVME_QUEUE_OK);
    CHECK(nvme_queue_destroy(&tq.q) == NVME_QUEUE_OK);
    tq_free(&tq);
}

static void test_queue_stale_and_duplicate(void) {
    section("unknown, duplicate, stale and corrupt completions are rejected");

    tq_t tq;
    tq_init(&tq, 1U, 4U, false);
    uint16_t cid;
    submit_flush(&tq, 10U, &cid);
    nvme_command_t cmd;
    CHECK(nvme_queue_device_fetch_sq(&tq.q, &cmd) == NVME_QUEUE_OK);
    CHECK(nvme_queue_device_complete(&tq.q, cid, 0U, 0U, 0U) == NVME_QUEUE_OK);

    nvme_completion_t cqe;
    nvme_request_state_t state;
    uint16_t out_cid;
    CHECK(nvme_queue_poll(&tq.q, &cqe, &out_cid, &state) == NVME_QUEUE_OK);
    CHECK(out_cid == cid && state == NVME_REQ_COMPLETED);

    /* Duplicate completion for a completed CID. */
    CHECK(nvme_queue_device_complete(&tq.q, cid, 0U, 0U, 0U) == NVME_QUEUE_OK);
    CHECK(nvme_queue_poll(&tq.q, &cqe, &out_cid, &state) == NVME_QUEUE_ERR_DUPLICATE);
    CHECK(out_cid == cid && state == NVME_REQ_COMPLETED);

    /* Unknown CID values. */
    CHECK(nvme_queue_device_complete(&tq.q, 99U, 0U, 0U, 0U) == NVME_QUEUE_OK);
    CHECK(nvme_queue_poll(&tq.q, &cqe, &out_cid, &state) == NVME_QUEUE_ERR_NOT_FOUND);
    CHECK(nvme_queue_device_complete(&tq.q, 0U, 0U, 0U, 0U) == NVME_QUEUE_OK);
    CHECK(nvme_queue_poll(&tq.q, &cqe, &out_cid, &state) == NVME_QUEUE_ERR_NOT_FOUND);

    /* Wrong SQ ID and out-of-range SQ head are corrupt CQEs. */
    nvme_completion_t bad;
    memset(&bad, 0, sizeof(bad));
    bad.sq_id = 2U;
    bad.command_id = 1U;
    CHECK(nvme_queue_device_post_cq(&tq.q, &bad) == NVME_QUEUE_OK);
    CHECK(nvme_queue_poll(&tq.q, &cqe, &out_cid, &state) == NVME_QUEUE_ERR_CQ_CORRUPT);
    memset(&bad, 0, sizeof(bad));
    bad.sq_id = 1U;
    bad.sq_head = 99U;
    bad.command_id = 1U;
    CHECK(nvme_queue_device_post_cq(&tq.q, &bad) == NVME_QUEUE_OK);
    CHECK(nvme_queue_poll(&tq.q, &cqe, &out_cid, &state) == NVME_QUEUE_ERR_CQ_CORRUPT);

    /* Write a stale-phase entry directly at the next host CQ slot. */
    nvme_completion_t stale;
    memset(&stale, 0, sizeof(stale));
    stale.sq_id = 1U;
    stale.command_id = 1U;
    stale.status_field = nvme_status_make(NVME_SCT_GENERIC, 0U, false) |
                         (uint8_t)(tq.q.host_cq_phase ^ 1U);
    uint8_t raw[NVME_CQE_SIZE];
    nvme_cqe_encode(&stale, raw);
    memcpy(tq.q.cq + (size_t)tq.q.cq_head * NVME_CQE_SIZE, raw, NVME_CQE_SIZE);
    CHECK(nvme_queue_poll(&tq.q, &cqe, &out_cid, &state) == NVME_QUEUE_EMPTY);
    /* A real completion overwrites the stale slot with the current phase. */
    submit_flush(&tq, 20U, &cid);
    CHECK(nvme_queue_device_fetch_sq(&tq.q, &cmd) == NVME_QUEUE_OK);
    CHECK(nvme_queue_device_complete(&tq.q, cid, 0U, 0U, 0U) == NVME_QUEUE_OK);
    CHECK(nvme_queue_poll(&tq.q, &cqe, &out_cid, &state) == NVME_QUEUE_OK);
    CHECK(out_cid == cid && state == NVME_REQ_COMPLETED);

    CHECK(nvme_queue_quiesce(&tq.q) == NVME_QUEUE_OK);
    CHECK(nvme_queue_destroy(&tq.q) == NVME_QUEUE_OK);
    tq_free(&tq);
}

static void test_queue_timeout_cancel_reset(void) {
    section("timeout, cancellation, late completion and reset cleanup");

    tq_t tq;
    tq_init(&tq, 1U, 4U, false);
    uint16_t c1, c2, c3, c4;
    submit_flush(&tq, 0U, &c1);
    submit_flush(&tq, 0U, &c2);
    CHECK(nvme_queue_set_deadline(&tq.q, c1, 100U) == NVME_QUEUE_OK);
    CHECK(nvme_queue_set_deadline(&tq.q, 99U, 100U) == NVME_QUEUE_ERR_NOT_FOUND);

    uint32_t timed_out = 99U;
    CHECK(nvme_queue_check_timeouts(&tq.q, 50U, &timed_out) == NVME_QUEUE_OK);
    CHECK(timed_out == 0U);
    CHECK(nvme_queue_check_timeouts(&tq.q, 100U, &timed_out) == NVME_QUEUE_OK);
    CHECK(timed_out == 1U);
    CHECK(tq.cb.timed_out_count == 1U);
    nvme_request_t info;
    CHECK(nvme_queue_request_info(&tq.q, c1, &info) == NVME_QUEUE_OK);
    CHECK(info.state == NVME_REQ_TIMED_OUT);
    CHECK(nvme_queue_outstanding(&tq.q) == 2U); /* timed-out command still held */
    CHECK(nvme_queue_free_cids(&tq.q) == 2U);
    CHECK(nvme_queue_check_timeouts(&tq.q, 200U, &timed_out) == NVME_QUEUE_OK);
    CHECK(timed_out == 0U); /* no double timeout */

    /* Timed-out CID cannot be reused until completion or reset. */
    submit_flush(&tq, 0U, &c3);
    submit_flush(&tq, 0U, &c4);
    CHECK(c1 != c3 && c1 != c4 && c2 != c3 && c4 != c3);
    CHECK(nvme_queue_free_cids(&tq.q) == 0U);
    nvme_command_t cmd;
    CHECK(nvme_cmd_flush(0U, 1U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&tq.q, &cmd, 0U, NULL, NULL) == NVME_QUEUE_ERR_FULL);

    /* Late completion for timed-out CID is reported stale but proves the
     * controller no longer owns the command, so the slot can be reclaimed. */
    CHECK(nvme_queue_device_complete(&tq.q, c1, 0U, 0U, 0U) == NVME_QUEUE_OK);
    nvme_completion_t cqe;
    uint16_t out_cid;
    nvme_request_state_t state;
    CHECK(nvme_queue_poll(&tq.q, &cqe, &out_cid, &state) == NVME_QUEUE_ERR_STALE);
    CHECK(out_cid == c1 && state == NVME_REQ_FAILED);
    CHECK(nvme_queue_outstanding(&tq.q) == 3U);
    CHECK(nvme_queue_free_cids(&tq.q) == 1U);
    CHECK(nvme_queue_device_complete(&tq.q, c1, 0U, 0U, 0U) == NVME_QUEUE_OK);
    CHECK(nvme_queue_poll(&tq.q, &cqe, &out_cid, &state) == NVME_QUEUE_ERR_DUPLICATE);

    /* In-flight cancellation is a request; the controller later reports it. */
    CHECK(nvme_queue_cancel(&tq.q, c2, 10U) == NVME_QUEUE_ERR_BUSY);
    CHECK(nvme_queue_request_info(&tq.q, c2, &info) == NVME_QUEUE_OK);
    CHECK(info.state == NVME_REQ_CANCELLING);
    CHECK(nvme_queue_cancel(&tq.q, c2, 10U) == NVME_QUEUE_ERR_BUSY);
    CHECK(nvme_queue_cancel(&tq.q, 99U, 10U) == NVME_QUEUE_ERR_NOT_FOUND);
    CHECK(nvme_queue_device_complete(&tq.q, c2, 0U, NVME_SCT_GENERIC,
                                     NVME_SC_ABORTED_BY_REQUEST) == NVME_QUEUE_OK);
    CHECK(nvme_queue_poll(&tq.q, &cqe, &out_cid, &state) == NVME_QUEUE_OK);
    CHECK(out_cid == c2 && state == NVME_REQ_CANCELLED);
    CHECK(tq.cb.cancelled_count == 1U);

    /* Active queue cannot be reclaimed; quiesce is the reset contract gate. */
    CHECK(nvme_queue_reset_cleanup(&tq.q) == NVME_QUEUE_ERR_BAD_STATE);
    CHECK(nvme_queue_quiesce(&tq.q) == NVME_QUEUE_OK);
    CHECK(nvme_queue_submit(&tq.q, &cmd, 0U, NULL, NULL) == NVME_QUEUE_ERR_BAD_STATE);
    uint32_t failed_before = tq.cb.failed_count;
    CHECK(nvme_queue_reset_cleanup(&tq.q) == NVME_QUEUE_OK);
    CHECK((tq.cb.failed_count - failed_before) == 2U); /* c3 and c4 aborted */
    CHECK(nvme_queue_get_state(&tq.q) == NVME_QUEUE_STATE_ACTIVE);
    CHECK(nvme_queue_outstanding(&tq.q) == 0U);
    CHECK(nvme_queue_free_cids(&tq.q) == 4U);
    CHECK(tq.q.reset_generation == 1U);
    for (uint32_t i = 0U; i < 4U * NVME_SQE_SIZE; ++i) CHECK(tq.q.sq[i] == 0U);
    for (uint32_t i = 0U; i < 4U * NVME_CQE_SIZE; ++i) CHECK(tq.q.cq[i] == 0U);
    CHECK(tq.q.host_cq_phase == 1U && tq.q.dev_cq_phase == 1U);

    /* Queue is usable again after reset cleanup. */
    uint16_t c5;
    submit_flush(&tq, 0U, &c5);
    CHECK(c5 == 1U);
    CHECK(nvme_queue_device_fetch_sq(&tq.q, &cmd) == NVME_QUEUE_OK);
    CHECK(nvme_queue_device_complete(&tq.q, c5, 0U, 0U, 0U) == NVME_QUEUE_OK);
    CHECK(nvme_queue_poll(&tq.q, &cqe, &out_cid, &state) == NVME_QUEUE_OK);
    CHECK(out_cid == c5 && state == NVME_REQ_COMPLETED);

    /* Reset cleanup does not double-notify a timed-out request. */
    tq_t tq2;
    tq_init(&tq2, 2U, 4U, false);
    uint16_t c;
    submit_flush(&tq2, 0U, &c);
    CHECK(nvme_queue_set_deadline(&tq2.q, c, 10U) == NVME_QUEUE_OK);
    CHECK(nvme_queue_check_timeouts(&tq2.q, 10U, &timed_out) == NVME_QUEUE_OK);
    CHECK(timed_out == 1U && tq2.cb.done_count == 1U);
    CHECK(nvme_queue_quiesce(&tq2.q) == NVME_QUEUE_OK);
    CHECK(nvme_queue_reset_cleanup(&tq2.q) == NVME_QUEUE_OK);
    CHECK(tq2.cb.done_count == 1U);

    CHECK(nvme_queue_quiesce(&tq.q) == NVME_QUEUE_OK);
    CHECK(nvme_queue_destroy(&tq.q) == NVME_QUEUE_OK);
    tq_free(&tq);
    CHECK(nvme_queue_quiesce(&tq2.q) == NVME_QUEUE_OK);
    CHECK(nvme_queue_destroy(&tq2.q) == NVME_QUEUE_OK);
    tq_free(&tq2);
}

static void test_queue_cq_backpressure_and_remove(void) {
    section("CQ backpressure, device removal and fail-closed states");

    tq_t tq;
    tq_init(&tq, 1U, 2U, false);
    uint16_t c1, c2;
    submit_flush(&tq, 0U, &c1);
    submit_flush(&tq, 0U, &c2);
    nvme_command_t cmd;
    CHECK(nvme_queue_device_fetch_sq(&tq.q, &cmd) == NVME_QUEUE_OK);
    CHECK(nvme_queue_device_fetch_sq(&tq.q, &cmd) == NVME_QUEUE_OK);
    CHECK(nvme_queue_device_complete(&tq.q, c1, 0U, 0U, 0U) == NVME_QUEUE_OK);
    CHECK(nvme_queue_device_complete(&tq.q, c2, 0U, 0U, 0U) == NVME_QUEUE_OK);
    nvme_completion_t extra;
    memset(&extra, 0, sizeof(extra));
    extra.sq_id = 1U;
    extra.command_id = 1U;
    CHECK(nvme_queue_device_post_cq(&tq.q, &extra) == NVME_QUEUE_ERR_FULL);
    nvme_completion_t cqe;
    uint16_t cid;
    nvme_request_state_t state;
    CHECK(nvme_queue_poll(&tq.q, &cqe, &cid, &state) == NVME_QUEUE_OK);
    CHECK(cid == c1);
    CHECK(nvme_queue_device_post_cq(&tq.q, &extra) == NVME_QUEUE_OK);
    CHECK(nvme_queue_poll(&tq.q, &cqe, &cid, &state) == NVME_QUEUE_OK);
    CHECK(cid == c2);
    /* Extra duplicate entry is now readable and rejected as duplicate. */
    CHECK(nvme_queue_poll(&tq.q, &cqe, &cid, &state) == NVME_QUEUE_ERR_DUPLICATE);

    /* Device removal fails outstanding requests and blocks further work. */
    tq_t tq2;
    tq_init(&tq2, 2U, 4U, false);
    submit_flush(&tq2, 0U, &c1);
    submit_flush(&tq2, 0U, &c2);
    CHECK(nvme_queue_remove(&tq2.q) == NVME_QUEUE_OK);
    CHECK(nvme_queue_get_state(&tq2.q) == NVME_QUEUE_STATE_REMOVED);
    CHECK(nvme_queue_outstanding(&tq2.q) == 0U);
    CHECK(tq2.cb.done_count == 2U && tq2.cb.failed_count == 2U);
    CHECK(nvme_cmd_flush(0U, 1U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&tq2.q, &cmd, 0U, NULL, NULL) == NVME_QUEUE_ERR_DEVICE_REMOVED);
    CHECK(nvme_queue_poll(&tq2.q, &cqe, &cid, &state) == NVME_QUEUE_ERR_DEVICE_REMOVED);
    CHECK(nvme_queue_device_fetch_sq(&tq2.q, &cmd) == NVME_QUEUE_ERR_DEVICE_REMOVED);
    CHECK(nvme_queue_device_post_cq(&tq2.q, &extra) == NVME_QUEUE_ERR_DEVICE_REMOVED);
    CHECK(nvme_queue_remove(&tq2.q) == NVME_QUEUE_ERR_DEVICE_REMOVED);
    CHECK(nvme_queue_reset_cleanup(&tq2.q) == NVME_QUEUE_OK);
    CHECK(nvme_queue_get_state(&tq2.q) == NVME_QUEUE_STATE_FREE);
    CHECK(nvme_queue_destroy(&tq2.q) == NVME_QUEUE_OK);

    CHECK(nvme_queue_quiesce(&tq.q) == NVME_QUEUE_OK);
    CHECK(nvme_queue_destroy(&tq.q) == NVME_QUEUE_OK);
    tq_free(&tq);
    tq_free(&tq2);
}

/* ---------------- Simulated controller tests ---------------- */

typedef struct sim_fixture {
    nvme_sim_controller_t sim;
    size_t storage_size;
    uint8_t *storage;
    uint8_t *idbuf;
    uint8_t *iobuf;
    tq_t admin;
    tq_t io1;
    tq_t io2;
    tq_t io3;
} sim_fixture_t;

#define DMA_ID_BASE  0x10000000ULL
#define DMA_IO_BASE  0x20000000ULL
#define IO_BUF_SIZE  16384U
#define SIM_BLOCKS   256U
#define SIM_BS       512U

static void sim_fixture_init(sim_fixture_t *fx) {
    memset(fx, 0, sizeof(*fx));
    fx->storage_size = (size_t)SIM_BLOCKS * SIM_BS;
    fx->storage = (uint8_t *)xaligned(4096, fx->storage_size);
    fx->idbuf = (uint8_t *)xaligned(4096, NVME_IDENTIFY_SIZE);
    fx->iobuf = (uint8_t *)xaligned(4096, IO_BUF_SIZE);

    nvme_sim_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.nsid = 1U;
    cfg.block_size = SIM_BS;
    cfg.block_count = SIM_BLOCKS;
    cfg.max_transfer_bytes = 8192U;
    cfg.page_size = 4096U;
    cfg.max_queue_depth = 16U;
    cfg.max_queues = 4U;
    cfg.read_only = false;
    cfg.flush_supported = true;
    strcpy(cfg.serial, "SIMSN001");
    strcpy(cfg.model, "Bharat NVMe Sim");
    strcpy(cfg.firmware, "0.1");
    CHECK(nvme_sim_init(&fx->sim, &cfg, fx->storage, fx->storage_size) == NVME_QUEUE_OK);
    CHECK(nvme_sim_add_dma_region(&fx->sim, DMA_ID_BASE, fx->idbuf,
                                  NVME_IDENTIFY_SIZE) == NVME_QUEUE_OK);
    CHECK(nvme_sim_add_dma_region(&fx->sim, DMA_IO_BASE, fx->iobuf,
                                  IO_BUF_SIZE) == NVME_QUEUE_OK);
    tq_init(&fx->admin, 0U, 8U, true);
    tq_init(&fx->io1, 1U, 8U, false);
    tq_init(&fx->io2, 2U, 8U, false);
    tq_init(&fx->io3, 3U, 2U, false);
    CHECK(nvme_sim_attach_queue(&fx->sim, &fx->admin.q) == NVME_QUEUE_OK);
    CHECK(nvme_sim_attach_queue(&fx->sim, &fx->io1.q) == NVME_QUEUE_OK);
    CHECK(nvme_sim_attach_queue(&fx->sim, &fx->io2.q) == NVME_QUEUE_OK);
    CHECK(nvme_sim_attach_queue(&fx->sim, &fx->io3.q) == NVME_QUEUE_OK);
}

static void sim_fixture_free(sim_fixture_t *fx) {
    free(fx->storage);
    free(fx->idbuf);
    free(fx->iobuf);
    tq_free(&fx->admin);
    tq_free(&fx->io1);
    tq_free(&fx->io2);
    tq_free(&fx->io3);
}

static void pattern_fill(uint8_t *buf, size_t len, uint32_t seed) {
    for (size_t i = 0U; i < len; ++i) {
        buf[i] = (uint8_t)(((seed * 131U) ^ (uint32_t)i ^ ((uint32_t)i >> 8)) & 0xFFU);
    }
}

static void run_immediate(sim_fixture_t *fx) {
    CHECK(nvme_sim_process(&fx->sim) == NVME_QUEUE_OK);
}

static nvme_request_state_t poll_one(tq_t *tq, nvme_completion_t *cqe, uint16_t *cid) {
    nvme_request_state_t st;
    CHECK(nvme_queue_poll(&tq->q, cqe, cid, &st) == NVME_QUEUE_OK);
    return st;
}

static void test_sim_identify_and_admin(void) {
    section("simulated Identify Controller/Namespace/List and queue admin commands");

    sim_fixture_t fx;
    sim_fixture_init(&fx);

    nvme_command_t cmd;
    uint16_t cid;
    nvme_completion_t cqe;

    CHECK(nvme_cmd_identify(0U, 0U, NVME_CNS_CONTROLLER, DMA_ID_BASE, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.admin.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.admin, &cqe, &cid) == NVME_REQ_COMPLETED);
    CHECK(fx.sim.identify_count == 1U);

    nvme_controller_info_t ctrl;
    CHECK(nvme_parse_controller_identify(fx.idbuf, NVME_IDENTIFY_SIZE, &ctrl) == NVME_CODEC_OK);
    CHECK(strcmp(ctrl.serial, "SIMSN001") == 0);
    CHECK(strcmp(ctrl.model, "Bharat NVMe Sim") == 0);
    CHECK(strcmp(ctrl.firmware, "0.1") == 0);
    CHECK(ctrl.mdts == 2U);
    CHECK(ctrl.max_sqes == 4U && ctrl.min_sqes == 1U);
    CHECK(ctrl.volatile_write_cache_present);

    memset(fx.idbuf, 0, NVME_IDENTIFY_SIZE);
    CHECK(nvme_cmd_identify(0U, 1U, NVME_CNS_NAMESPACE, DMA_ID_BASE, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.admin.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.admin, &cqe, &cid) == NVME_REQ_COMPLETED);
    nvme_namespace_info_t ns;
    CHECK(nvme_parse_namespace_identify(fx.idbuf, NVME_IDENTIFY_SIZE, 1U, &ctrl,
                                        4096U, &ns) == NVME_CODEC_OK);
    CHECK(ns.logical_block_size == 512U && ns.capacity_bytes == (uint64_t)SIM_BLOCKS * 512ULL);
    CHECK(ns.max_transfer_bytes == 8192U);

    /* Wrong namespace ID is rejected by the model. */
    CHECK(nvme_cmd_identify(0U, 2U, NVME_CNS_NAMESPACE, DMA_ID_BASE, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.admin.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.admin, &cqe, &cid) == NVME_REQ_FAILED);
    CHECK(nvme_cqe_status_code(&cqe) == NVME_SC_INVALID_NAMESPACE);

    memset(fx.idbuf, 0, NVME_IDENTIFY_SIZE);
    CHECK(nvme_cmd_identify(0U, 0U, NVME_CNS_ACTIVE_NS_LIST, DMA_ID_BASE, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.admin.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.admin, &cqe, &cid) == NVME_REQ_COMPLETED);
    uint32_t ids[4];
    size_t count = 0U;
    CHECK(nvme_parse_ns_list(fx.idbuf, NVME_IDENTIFY_SIZE, ids, 4U, &count) == NVME_CODEC_OK);
    CHECK(count == 1U && ids[0] == 1U);

    /* Create/Delete I/O queue admin commands. */
    CHECK(nvme_cmd_create_cq(0U, 3U, 7U, 0U, true, false, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.admin.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.admin, &cqe, &cid) == NVME_REQ_FAILED); /* qid 3 attached => present */
    CHECK(nvme_cmd_delete_cq(0U, 3U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.admin.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.admin, &cqe, &cid) == NVME_REQ_COMPLETED);
    CHECK(nvme_cmd_create_cq(0U, 3U, 7U, 0U, true, false, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.admin.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.admin, &cqe, &cid) == NVME_REQ_COMPLETED);
    CHECK(nvme_cmd_create_sq(0U, 3U, 7U, 3U, 0U, true, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.admin.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.admin, &cqe, &cid) == NVME_REQ_FAILED); /* already present */
    CHECK(nvme_cmd_delete_sq(0U, 3U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.admin.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.admin, &cqe, &cid) == NVME_REQ_COMPLETED);
    CHECK(nvme_cmd_delete_sq(0U, 3U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.admin.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.admin, &cqe, &cid) == NVME_REQ_FAILED);
    CHECK(nvme_cmd_create_sq(0U, 3U, 7U, 3U, 0U, true, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.admin.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.admin, &cqe, &cid) == NVME_REQ_COMPLETED);

    sim_fixture_free(&fx);
}

static void test_sim_read_write_flush(void) {
    section("simulated NVM read/write/flush integrity, PRP pages and block adapter");

    sim_fixture_t fx;
    sim_fixture_init(&fx);

    const uint32_t lba = 20U;
    const uint32_t blocks = 12U; /* 6144 bytes spans two 4096-byte pages */
    const uint32_t bytes = blocks * SIM_BS;
    pattern_fill(fx.iobuf, bytes, 7U);
    uint8_t expected[6144];
    memcpy(expected, fx.iobuf, bytes);

    nvme_command_t cmd;
    uint16_t cid;
    nvme_completion_t cqe;
    CHECK(nvme_cmd_nvm_write(0U, 1U, lba, blocks, DMA_IO_BASE,
                             DMA_IO_BASE + 4096U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.io1, &cqe, &cid) == NVME_REQ_COMPLETED);
    CHECK(fx.sim.write_count == 1U);
    CHECK(memcmp(fx.storage + (size_t)lba * SIM_BS, expected, bytes) == 0);

    /* Read back into a different pair of pages. */
    memset(fx.iobuf + 8192U, 0xAA, bytes);
    CHECK(nvme_cmd_nvm_read(0U, 1U, lba, blocks, DMA_IO_BASE + 8192U,
                            DMA_IO_BASE + 12288U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.io1, &cqe, &cid) == NVME_REQ_COMPLETED);
    CHECK(fx.sim.read_count == 1U);
    CHECK(memcmp(fx.iobuf + 8192U, expected, bytes) == 0);

    /* Flush. */
    CHECK(nvme_cmd_flush(0U, 1U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.io1, &cqe, &cid) == NVME_REQ_COMPLETED);
    CHECK(fx.sim.flush_count == 1U);

    /* Prepared block-adapter command with descriptor through the same path. */
    nvme_controller_info_t ctrl;
    nvme_namespace_info_t ns;
    CHECK(nvme_sim_build_controller_identify(&fx.sim, fx.idbuf) == NVME_QUEUE_OK);
    CHECK(nvme_parse_controller_identify(fx.idbuf, NVME_IDENTIFY_SIZE, &ctrl) == NVME_CODEC_OK);
    CHECK(nvme_sim_build_namespace_identify(&fx.sim, fx.idbuf) == NVME_QUEUE_OK);
    CHECK(nvme_parse_namespace_identify(fx.idbuf, NVME_IDENTIFY_SIZE, 1U, &ctrl, 4096U, &ns) == NVME_CODEC_OK);
    nvme_block_geometry_t geo;
    CHECK(nvme_block_geometry_from_ns(&geo, &ns, 0U, false, true, false) == IO_STATUS_OK);
    io_request_t req;
    memset(&req, 0, sizeof(req));
    req.id = 9U;
    req.opcode = IO_OP_READ;
    req.lba = lba;
    req.block_count = blocks;
    nvme_block_op_t op;
    CHECK(nvme_block_prepare(&geo, &req, &op) == IO_STATUS_OK);
    memset(fx.iobuf + 8192U, 0x55, bytes);
    nvme_data_descriptor_t desc;
    CHECK(nvme_data_descriptor_init(&desc, fx.iobuf + 8192U,
                                    DMA_IO_BASE + 8192U, DMA_IO_BASE + 12288U,
                                    bytes, 4096U) == NVME_CODEC_OK);
    CHECK(nvme_block_attach_dma(&op, &desc, 4096U) == IO_STATUS_OK);
    CHECK(nvme_queue_submit(&fx.io1.q, &op.command, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.io1, &cqe, &cid) == NVME_REQ_COMPLETED);
    CHECK(memcmp(fx.iobuf + 8192U, expected, bytes) == 0);

    /* Boundary and error status checks. */
    CHECK(nvme_cmd_nvm_read(0U, 3U, 0U, 1U, DMA_IO_BASE, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.io1, &cqe, &cid) == NVME_REQ_FAILED);
    CHECK(nvme_cqe_status_type(&cqe) == NVME_SCT_GENERIC);
    CHECK(nvme_cqe_status_code(&cqe) == NVME_SC_INVALID_NAMESPACE);

    CHECK(nvme_cmd_nvm_read(0U, 1U, SIM_BLOCKS - 1U, 2U, DMA_IO_BASE, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.io1, &cqe, &cid) == NVME_REQ_FAILED);
    CHECK(nvme_cqe_status_type(&cqe) == NVME_SCT_COMMAND_SPECIFIC);
    CHECK(nvme_cqe_status_code(&cqe) == NVME_SC_LBA_OUT_OF_RANGE);

    CHECK(nvme_cmd_nvm_read(0U, 1U, 0U, 17U, DMA_IO_BASE, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.io1, &cqe, &cid) == NVME_REQ_FAILED);
    CHECK(nvme_cqe_status_code(&cqe) == NVME_SC_CAPACITY_EXCEEDED);

    CHECK(nvme_cmd_nvm_read(0U, 1U, 0U, 1U, 0x30000000ULL, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.io1, &cqe, &cid) == NVME_REQ_FAILED);
    CHECK(nvme_cqe_status_code(&cqe) == NVME_SC_DATA_TRANSFER_ERROR);

    sim_fixture_free(&fx);
}

static void test_sim_delayed_out_of_order_and_backend(void) {
    section("delayed/out-of-order completions, failure injection and multiple queues");

    sim_fixture_t fx;
    sim_fixture_init(&fx);

    nvme_command_t cmd;
    uint16_t cid_a, cid_b, cid;
    nvme_completion_t cqe;
    nvme_request_state_t st;

    /* Delayed completion. */
    CHECK(nvme_sim_set_default_delay(&fx.sim, 100U) == NVME_QUEUE_OK);
    CHECK(nvme_cmd_nvm_read(0U, 1U, 0U, 1U, DMA_IO_BASE, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, &cid_a) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(nvme_sim_pending_count(&fx.sim) == 1U);
    CHECK(nvme_queue_poll(&fx.io1.q, &cqe, &cid, &st) == NVME_QUEUE_EMPTY);
    CHECK(nvme_sim_advance(&fx.sim, 99U) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(nvme_queue_poll(&fx.io1.q, &cqe, &cid, &st) == NVME_QUEUE_EMPTY);
    CHECK(nvme_sim_advance(&fx.sim, 1U) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.io1, &cqe, &cid) == NVME_REQ_COMPLETED);
    CHECK(cid == cid_a);

    /* Out-of-order: A due at +500, B due at +10. */
    CHECK(nvme_sim_set_default_delay(&fx.sim, 0U) == NVME_QUEUE_OK);
    CHECK(nvme_sim_set_next_delay(&fx.sim, 500U) == NVME_QUEUE_OK);
    CHECK(nvme_cmd_nvm_read(0U, 1U, 0U, 1U, DMA_IO_BASE, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, &cid_a) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(nvme_sim_set_next_delay(&fx.sim, 10U) == NVME_QUEUE_OK);
    CHECK(nvme_cmd_nvm_read(0U, 1U, 1U, 1U, DMA_IO_BASE + 4096U, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, &cid_b) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(nvme_sim_pending_count(&fx.sim) == 2U);
    CHECK(nvme_sim_advance(&fx.sim, 10U) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.io1, &cqe, &cid) == NVME_REQ_COMPLETED);
    CHECK(cid == cid_b);
    CHECK(nvme_queue_poll(&fx.io1.q, &cqe, &cid, &st) == NVME_QUEUE_EMPTY);
    CHECK(nvme_sim_advance(&fx.sim, 490U) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.io1, &cqe, &cid) == NVME_REQ_COMPLETED);
    CHECK(cid == cid_a);

    /* Multiple independent I/O queues and CIDs. */
    uint8_t data1[512], data2[512];
    pattern_fill(data1, sizeof(data1), 11U);
    pattern_fill(data2, sizeof(data2), 23U);
    memcpy(fx.iobuf, data1, sizeof(data1));
    memcpy(fx.iobuf + 4096U, data2, sizeof(data2));
    CHECK(nvme_cmd_nvm_write(0U, 1U, 30U, 1U, DMA_IO_BASE, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, &cid_a) == NVME_QUEUE_OK);
    CHECK(nvme_cmd_nvm_write(0U, 1U, 40U, 1U, DMA_IO_BASE + 4096U, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.io2.q, &cmd, 0U, NULL, &cid_b) == NVME_QUEUE_OK);
    CHECK(cid_a == 1U && cid_b == 1U);
    run_immediate(&fx);
    CHECK(poll_one(&fx.io1, &cqe, &cid) == NVME_REQ_COMPLETED);
    CHECK(poll_one(&fx.io2, &cqe, &cid) == NVME_REQ_COMPLETED);
    CHECK(memcmp(fx.storage + 30U * SIM_BS, data1, sizeof(data1)) == 0);
    CHECK(memcmp(fx.storage + 40U * SIM_BS, data2, sizeof(data2)) == 0);

    /* Backend failure injection leaves storage untouched. */
    uint8_t snapshot[512];
    memcpy(snapshot, fx.storage + 50U * SIM_BS, sizeof(snapshot));
    memcpy(fx.iobuf, data1, sizeof(data1));
    CHECK(nvme_sim_set_backend_failure(&fx.sim, true, NVME_SCT_GENERIC,
                                       NVME_SC_INTERNAL_ERROR) == NVME_QUEUE_OK);
    CHECK(nvme_cmd_nvm_write(0U, 1U, 50U, 1U, DMA_IO_BASE, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.io1, &cqe, &cid) == NVME_REQ_FAILED);
    CHECK(nvme_cqe_status_code(&cqe) == NVME_SC_INTERNAL_ERROR);
    CHECK(memcmp(snapshot, fx.storage + 50U * SIM_BS, sizeof(snapshot)) == 0);
    CHECK(nvme_sim_set_backend_failure(&fx.sim, false, 0U, 0U) == NVME_QUEUE_OK);

    CHECK(nvme_sim_inject_failures(&fx.sim, 1U, NVME_SCT_COMMAND_SPECIFIC,
                                   NVME_SC_LBA_OUT_OF_RANGE) == NVME_QUEUE_OK);
    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.io1, &cqe, &cid) == NVME_REQ_FAILED);
    CHECK(nvme_cqe_status_type(&cqe) == NVME_SCT_COMMAND_SPECIFIC);
    CHECK(nvme_cqe_status_code(&cqe) == NVME_SC_LBA_OUT_OF_RANGE);
    CHECK(memcmp(snapshot, fx.storage + 50U * SIM_BS, sizeof(snapshot)) == 0);

    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(poll_one(&fx.io1, &cqe, &cid) == NVME_REQ_COMPLETED);
    CHECK(memcmp(data1, fx.storage + 50U * SIM_BS, sizeof(data1)) == 0);

    sim_fixture_free(&fx);
}

static void test_sim_saturation_and_invalid_completions(void) {
    section("queue saturation, CQ backpressure and injected invalid completions");

    sim_fixture_t fx;
    sim_fixture_init(&fx);

    /* qid3 has depth 2. */
    nvme_command_t cmd;
    uint16_t c1, c2, cid;
    CHECK(nvme_cmd_nvm_read(0U, 1U, 0U, 1U, DMA_IO_BASE, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.io3.q, &cmd, 0U, NULL, &c1) == NVME_QUEUE_OK);
    CHECK(nvme_queue_submit(&fx.io3.q, &cmd, 0U, NULL, &c2) == NVME_QUEUE_OK);
    CHECK(c1 == 1U && c2 == 2U);
    CHECK(nvme_queue_submit(&fx.io3.q, &cmd, 0U, NULL, NULL) == NVME_QUEUE_ERR_FULL);
    run_immediate(&fx);
    /* CQ is full, so an injected completion is rejected by backpressure. */
    CHECK(nvme_sim_inject_invalid_completion(&fx.sim, 3U, 99U, 0U, 0U) ==
          NVME_QUEUE_ERR_FULL);
    nvme_completion_t cqe;
    nvme_request_state_t st;
    CHECK(nvme_queue_poll(&fx.io3.q, &cqe, &cid, &st) == NVME_QUEUE_OK);
    CHECK(cid == c1 && st == NVME_REQ_COMPLETED);
    /* One slot freed: submit and process a new command. */
    uint16_t c3;
    CHECK(nvme_queue_submit(&fx.io3.q, &cmd, 0U, NULL, &c3) == NVME_QUEUE_OK);
    CHECK(c3 == 1U);
    run_immediate(&fx);
    CHECK(nvme_queue_poll(&fx.io3.q, &cqe, &cid, &st) == NVME_QUEUE_OK);
    CHECK(cid == c2 && st == NVME_REQ_COMPLETED);
    CHECK(nvme_queue_poll(&fx.io3.q, &cqe, &cid, &st) == NVME_QUEUE_OK);
    CHECK(cid == c3 && st == NVME_REQ_COMPLETED);
    CHECK(nvme_queue_poll(&fx.io3.q, &cqe, &cid, &st) == NVME_QUEUE_EMPTY);

    /* Inject unknown CID, wrong SQ ID and then verify normal operation. */
    CHECK(nvme_sim_inject_invalid_completion(&fx.sim, 1U, 99U, 0U, 0U) == NVME_QUEUE_OK);
    CHECK(nvme_queue_poll(&fx.io1.q, &cqe, &cid, &st) == NVME_QUEUE_ERR_NOT_FOUND);
    CHECK(cid == 99U);
    nvme_completion_t bad;
    memset(&bad, 0, sizeof(bad));
    bad.sq_id = 2U;
    bad.command_id = 1U;
    CHECK(nvme_sim_inject_cqe(&fx.sim, 1U, &bad) == NVME_QUEUE_OK);
    CHECK(nvme_queue_poll(&fx.io1.q, &cqe, &cid, &st) == NVME_QUEUE_ERR_CQ_CORRUPT);

    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(nvme_queue_poll(&fx.io1.q, &cqe, &cid, &st) == NVME_QUEUE_OK);
    CHECK(st == NVME_REQ_COMPLETED);

    sim_fixture_free(&fx);
}

static void test_sim_reset_timeout_race_and_removal(void) {
    section("reset contract, timeout/reset race and device removal");

    sim_fixture_t fx;
    sim_fixture_init(&fx);

    nvme_command_t cmd;
    uint16_t cid;
    nvme_completion_t cqe;
    nvme_request_state_t st;

    /* Submit a write that the controller fetches but delays completing. */
    uint8_t data[512];
    pattern_fill(data, sizeof(data), 31U);
    memcpy(fx.iobuf, data, sizeof(data));
    CHECK(nvme_sim_set_default_delay(&fx.sim, 1000U) == NVME_QUEUE_OK);
    CHECK(nvme_cmd_nvm_write(0U, 1U, 60U, 1U, DMA_IO_BASE, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(nvme_sim_pending_count(&fx.sim) == 1U);
    CHECK(nvme_queue_outstanding(&fx.io1.q) == 1U);
    CHECK(nvme_queue_poll(&fx.io1.q, &cqe, &cid, &st) == NVME_QUEUE_EMPTY);

    /* Controller reset quiesces the queue and discards pending completions. */
    CHECK(nvme_sim_reset(&fx.sim) == NVME_QUEUE_OK);
    CHECK(nvme_queue_get_state(&fx.io1.q) == NVME_QUEUE_STATE_QUIESCED);
    CHECK(nvme_queue_get_state(&fx.admin.q) == NVME_QUEUE_STATE_QUIESCED);
    CHECK(nvme_sim_pending_count(&fx.sim) == 0U);
    CHECK(nvme_sim_process(&fx.sim) == NVME_QUEUE_ERR_BAD_STATE);
    CHECK(nvme_sim_reset_complete(&fx.sim) == NVME_QUEUE_ERR_BUSY);
    uint32_t failed_before = fx.io1.cb.failed_count;
    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, NULL) == NVME_QUEUE_ERR_BAD_STATE);
    /* Host reset cleanup is the reclamation point. */
    CHECK(nvme_queue_reset_cleanup(&fx.io1.q) == NVME_QUEUE_OK);
    CHECK(fx.io1.cb.failed_count == failed_before + 1U);
    CHECK(fx.io1.cb.last_done_state == NVME_REQ_FAILED);
    CHECK(fx.io1.cb.last_done_sct == NVME_SCT_GENERIC);
    CHECK(fx.io1.cb.last_done_sc == NVME_SC_ABORTED_DUE_TO_RESET);
    CHECK(nvme_queue_get_state(&fx.io1.q) == NVME_QUEUE_STATE_ACTIVE);
    CHECK(nvme_queue_reset_cleanup(&fx.admin.q) == NVME_QUEUE_OK);
    CHECK(nvme_queue_reset_cleanup(&fx.io2.q) == NVME_QUEUE_OK);
    CHECK(nvme_queue_reset_cleanup(&fx.io3.q) == NVME_QUEUE_OK);
    CHECK(nvme_sim_reset_complete(&fx.sim) == NVME_QUEUE_OK);
    CHECK(nvme_sim_is_ready(&fx.sim));

    /* Controller is usable after reset. */
    CHECK(nvme_sim_set_default_delay(&fx.sim, 0U) == NVME_QUEUE_OK);
    CHECK(nvme_cmd_nvm_read(0U, 1U, 60U, 1U, DMA_IO_BASE + 4096U, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    run_immediate(&fx);
    CHECK(nvme_queue_poll(&fx.io1.q, &cqe, &cid, &st) == NVME_QUEUE_OK);
    CHECK(st == NVME_REQ_COMPLETED);
    CHECK(memcmp(fx.iobuf + 4096U, data, sizeof(data)) == 0);

    /* Timeout then reset: no duplicate terminal callback. */
    CHECK(nvme_sim_set_default_delay(&fx.sim, 1000U) == NVME_QUEUE_OK);
    CHECK(nvme_cmd_nvm_read(0U, 1U, 0U, 1U, DMA_IO_BASE, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.io1.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    CHECK(nvme_queue_set_deadline(&fx.io1.q, cid, 10U) == NVME_QUEUE_OK);
    run_immediate(&fx);
    uint32_t timed_out = 0U;
    CHECK(nvme_queue_check_timeouts(&fx.io1.q, 20U, &timed_out) == NVME_QUEUE_OK);
    CHECK(timed_out == 1U);
    uint32_t done_before = fx.io1.cb.done_count;
    CHECK(nvme_sim_reset(&fx.sim) == NVME_QUEUE_OK);
    CHECK(nvme_queue_reset_cleanup(&fx.io1.q) == NVME_QUEUE_OK);
    CHECK(fx.io1.cb.done_count == done_before); /* timeout already reported */
    CHECK(nvme_queue_reset_cleanup(&fx.admin.q) == NVME_QUEUE_OK);
    CHECK(nvme_queue_reset_cleanup(&fx.io2.q) == NVME_QUEUE_OK);
    CHECK(nvme_queue_reset_cleanup(&fx.io3.q) == NVME_QUEUE_OK);
    CHECK(nvme_sim_reset_complete(&fx.sim) == NVME_QUEUE_OK);

    /* Device removal: fail outstanding work, reject new work, preserve data. */
    CHECK(nvme_sim_set_default_delay(&fx.sim, 0U) == NVME_QUEUE_OK);
    uint8_t snapshot[512];
    memcpy(snapshot, fx.storage + 70U * SIM_BS, sizeof(snapshot));
    memcpy(fx.iobuf, data, sizeof(data));
    CHECK(nvme_cmd_nvm_write(0U, 1U, 70U, 1U, DMA_IO_BASE, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_queue_submit(&fx.io2.q, &cmd, 0U, NULL, &cid) == NVME_QUEUE_OK);
    CHECK(nvme_sim_remove(&fx.sim) == NVME_QUEUE_OK);
    CHECK(fx.io2.cb.done_count == 1U && fx.io2.cb.last_done_state == NVME_REQ_FAILED);
    CHECK(nvme_queue_get_state(&fx.io2.q) == NVME_QUEUE_STATE_REMOVED);
    CHECK(memcmp(snapshot, fx.storage + 70U * SIM_BS, sizeof(snapshot)) == 0);
    CHECK(nvme_queue_submit(&fx.io2.q, &cmd, 0U, NULL, NULL) == NVME_QUEUE_ERR_DEVICE_REMOVED);
    CHECK(nvme_queue_poll(&fx.io2.q, &cqe, &cid, &st) == NVME_QUEUE_ERR_DEVICE_REMOVED);
    CHECK(nvme_sim_process(&fx.sim) == NVME_QUEUE_ERR_DEVICE_REMOVED);
    CHECK(nvme_sim_reset_complete(&fx.sim) == NVME_QUEUE_ERR_DEVICE_REMOVED);
    CHECK(nvme_sim_remove(&fx.sim) == NVME_QUEUE_ERR_DEVICE_REMOVED);
    CHECK(nvme_queue_reset_cleanup(&fx.io2.q) == NVME_QUEUE_OK);
    CHECK(nvme_queue_get_state(&fx.io2.q) == NVME_QUEUE_STATE_FREE);

    sim_fixture_free(&fx);
}

int main(void) {
    printf("NVMe queue engine and simulated controller tests\n");
    test_queue_init_and_memory();
    test_queue_ring_phase_and_out_of_order();
    test_queue_saturation_and_no_overwrite();
    test_queue_stale_and_duplicate();
    test_queue_timeout_cancel_reset();
    test_queue_cq_backpressure_and_remove();
    test_sim_identify_and_admin();
    test_sim_read_write_flush();
    test_sim_delayed_out_of_order_and_backend();
    test_sim_saturation_and_invalid_completions();
    test_sim_reset_timeout_race_and_removal();
    printf("PASS: %d sections\n", g_sections);
    return 0;
}
