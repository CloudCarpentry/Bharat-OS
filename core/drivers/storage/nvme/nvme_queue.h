/* SPDX-License-Identifier: MIT */
#ifndef BHARATOS_NVME_QUEUE_H
#define BHARATOS_NVME_QUEUE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "nvme_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Portable submission/completion queue engine.
 *
 * The engine owns queue-index state and request metadata only. Queue memory
 * (SQ ring, CQ ring and request table) is supplied by the caller. It never
 * performs MMIO, interrupt, or DMA-map operations. Optional callbacks let a
 * transport ring doorbells and observe final request states.
 */

typedef enum nvme_queue_state {
    NVME_QUEUE_STATE_FREE = 0,
    NVME_QUEUE_STATE_ACTIVE,
    NVME_QUEUE_STATE_QUIESCED,
    NVME_QUEUE_STATE_REMOVED
} nvme_queue_state_t;

typedef enum nvme_request_state {
    NVME_REQ_FREE = 0,
    NVME_REQ_PENDING,
    NVME_REQ_SUBMITTED,
    NVME_REQ_COMPLETED,
    NVME_REQ_FAILED,
    NVME_REQ_TIMED_OUT,
    NVME_REQ_CANCELLED,
    NVME_REQ_CANCELLING
} nvme_request_state_t;

typedef enum nvme_queue_result {
    NVME_QUEUE_OK = 0,
    NVME_QUEUE_EMPTY = 1,
    NVME_QUEUE_ERR_INVALID_ARGUMENT = -1,
    NVME_QUEUE_ERR_BAD_STATE = -2,
    NVME_QUEUE_ERR_FULL = -3,
    NVME_QUEUE_ERR_NOT_FOUND = -4,
    NVME_QUEUE_ERR_DUPLICATE = -5,
    NVME_QUEUE_ERR_STALE = -6,
    NVME_QUEUE_ERR_CQ_CORRUPT = -7,
    NVME_QUEUE_ERR_DEVICE_REMOVED = -8,
    NVME_QUEUE_ERR_NOT_SUPPORTED = -9,
    NVME_QUEUE_ERR_BUSY = -10,
    NVME_QUEUE_ERR_TIMEOUT = -11
} nvme_queue_result_t;

/*
 * Per-command metadata. A slot whose state is FREE, COMPLETED, FAILED or
 * CANCELLED may be reused for a new command. A slot in PENDING, SUBMITTED,
 * CANCELLING or TIMED_OUT is held: the controller may still read or write the
 * command's DMA buffers. Timeout does not prove DMA has stopped; only a valid
 * completion, controller removal, or quiesce+reset cleanup releases a held slot.
 */
typedef struct nvme_request {
    uint8_t state;
    uint8_t opcode;
    uint16_t command_id;
    uint32_t generation;
    uint32_t nsid;
    uint16_t expected_blocks;
    uint16_t reserved0;
    uint64_t submit_time_ns;
    uint64_t deadline_ns;
    void *user_cookie;
    nvme_completion_t completion;
} nvme_request_t;

typedef void (*nvme_ring_fn)(void *ctx, uint32_t qid, uint16_t value);
typedef void (*nvme_request_done_fn)(void *ctx, uint32_t qid, uint16_t cid,
                                     nvme_request_state_t state,
                                     const nvme_completion_t *completion,
                                     void *cookie);

typedef struct nvme_queue_callbacks {
    void *ctx;
    nvme_ring_fn ring_sq;
    nvme_ring_fn ring_cq;
    nvme_request_done_fn on_done;
} nvme_queue_callbacks_t;

typedef struct nvme_queue_config {
    uint32_t qid;
    uint32_t depth;
    void *sq_mem;
    size_t sq_bytes;
    void *cq_mem;
    size_t cq_bytes;
    nvme_request_t *requests;
    size_t request_count;
    bool admin_queue;
    nvme_queue_callbacks_t callbacks;
} nvme_queue_config_t;

typedef struct nvme_queue {
    uint32_t qid;
    uint32_t depth;
    uint8_t *sq;
    uint8_t *cq;
    nvme_request_t *requests;
    nvme_queue_callbacks_t callbacks;
    nvme_queue_state_t state;
    bool admin_queue;

    uint16_t sq_tail;      /* next host write slot */
    uint16_t sq_head;      /* next device-consumed slot */
    uint16_t cq_head;      /* next host read slot */
    uint16_t dev_cq_tail;  /* next device write slot */

    uint32_t outstanding;  /* submitted/cancelling/timed-out commands */
    uint32_t sq_pending;   /* written to SQ, not yet fetched by device */
    uint32_t cq_used;      /* written by device, not yet consumed by host */
    uint32_t reset_generation;

    uint8_t host_cq_phase;
    uint8_t dev_cq_phase;
} nvme_queue_t;

/* Caller-provided memory sizing helpers (checked for overflow). */
bool nvme_queue_memory_requirements(uint32_t depth, size_t *sq_bytes,
                                    size_t *cq_bytes, size_t *request_count);

nvme_queue_result_t nvme_queue_init(nvme_queue_t *q,
                                    const nvme_queue_config_t *cfg);
nvme_queue_result_t nvme_queue_destroy(nvme_queue_t *q);

/* Host submission path. The engine allocates a unique command ID and encodes
 * the command into the next unconsumed SQ slot. */
nvme_queue_result_t nvme_queue_submit(nvme_queue_t *q, nvme_command_t *cmd,
                                      uint64_t now_ns, void *cookie,
                                      uint16_t *out_cid);

/* Host completion path. Returns NVME_QUEUE_EMPTY when no completion is ready.
 * A completion with an engine-specific error still consumes the CQ slot. */
nvme_queue_result_t nvme_queue_poll(nvme_queue_t *q, nvme_completion_t *out_cqe,
                                    uint16_t *out_cid,
                                    nvme_request_state_t *out_state);

/* Request lifecycle control. */
nvme_queue_result_t nvme_queue_cancel(nvme_queue_t *q, uint16_t cid,
                                      uint64_t now_ns);
nvme_queue_result_t nvme_queue_set_deadline(nvme_queue_t *q, uint16_t cid,
                                            uint64_t deadline_ns);
nvme_queue_result_t nvme_queue_check_timeouts(nvme_queue_t *q, uint64_t now_ns,
                                              uint32_t *out_timed_out);
nvme_queue_result_t nvme_queue_quiesce(nvme_queue_t *q);
nvme_queue_result_t nvme_queue_reset_cleanup(nvme_queue_t *q);
nvme_queue_result_t nvme_queue_remove(nvme_queue_t *q);

nvme_queue_result_t nvme_queue_request_info(const nvme_queue_t *q, uint16_t cid,
                                            nvme_request_t *out_info);
nvme_queue_state_t nvme_queue_get_state(const nvme_queue_t *q);
uint32_t nvme_queue_outstanding(const nvme_queue_t *q);
uint32_t nvme_queue_free_cids(const nvme_queue_t *q);

/* Device-side model helpers used by the simulated controller and tests. */
nvme_queue_result_t nvme_queue_device_fetch_sq(nvme_queue_t *q,
                                               nvme_command_t *out_cmd);
nvme_queue_result_t nvme_queue_device_complete(nvme_queue_t *q, uint16_t cid,
                                               uint32_t result, uint8_t sct,
                                               uint8_t sc);
nvme_queue_result_t nvme_queue_device_post_cq(nvme_queue_t *q,
                                              const nvme_completion_t *cqe);
nvme_queue_result_t nvme_queue_device_reset(nvme_queue_t *q);

#ifdef __cplusplus
}
#endif

#endif /* BHARATOS_NVME_QUEUE_H */
