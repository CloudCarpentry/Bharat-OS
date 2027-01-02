/* SPDX-License-Identifier: MIT */
#include "nvme_queue.h"

static void q_zero(void *dst, size_t len)
{
    uint8_t *p = (uint8_t *)dst;
    size_t i;
    for (i = 0U; i < len; ++i) {
        p[i] = 0U;
    }
}

static uint16_t q_next_index(uint16_t idx, uint32_t depth)
{
    uint32_t n = (uint32_t)idx + 1U;
    if (n >= depth) {
        n = 0U;
    }
    return (uint16_t)n;
}

static bool request_slot_reusable(uint8_t state)
{
    return state == (uint8_t)NVME_REQ_FREE ||
           state == (uint8_t)NVME_REQ_COMPLETED ||
           state == (uint8_t)NVME_REQ_FAILED ||
           state == (uint8_t)NVME_REQ_CANCELLED;
}

bool nvme_queue_memory_requirements(uint32_t depth, size_t *sq_bytes,
                                    size_t *cq_bytes, size_t *request_count)
{
    if (depth < 2U || depth > NVME_MAX_QUEUE_DEPTH) {
        return false;
    }
    if (sq_bytes) {
        *sq_bytes = (size_t)depth * (size_t)NVME_SQE_SIZE;
    }
    if (cq_bytes) {
        *cq_bytes = (size_t)depth * (size_t)NVME_CQE_SIZE;
    }
    if (request_count) {
        *request_count = (size_t)depth;
    }
    return true;
}

nvme_queue_result_t nvme_queue_init(nvme_queue_t *q,
                                    const nvme_queue_config_t *cfg)
{
    if (!q || !cfg) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (cfg->depth < 2U || cfg->depth > NVME_MAX_QUEUE_DEPTH) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    size_t need_sq = (size_t)cfg->depth * (size_t)NVME_SQE_SIZE;
    size_t need_cq = (size_t)cfg->depth * (size_t)NVME_CQE_SIZE;
    if (!cfg->sq_mem || !cfg->cq_mem || !cfg->requests) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (cfg->sq_bytes < need_sq || cfg->cq_bytes < need_cq ||
        cfg->request_count < (size_t)cfg->depth) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    /* The SQ must be 64-byte aligned and the CQ 16-byte aligned so a device
     * can consume them directly. */
    if (((uintptr_t)cfg->sq_mem & 63U) != 0U ||
        ((uintptr_t)cfg->cq_mem & 15U) != 0U) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (cfg->qid > 0xFFFFU) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if ((cfg->admin_queue && cfg->qid != 0U) ||
        (!cfg->admin_queue && cfg->qid == 0U)) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }

    q_zero(q, sizeof(*q));
    q->qid = cfg->qid;
    q->depth = cfg->depth;
    q->sq = (uint8_t *)cfg->sq_mem;
    q->cq = (uint8_t *)cfg->cq_mem;
    q->requests = cfg->requests;
    q->callbacks = cfg->callbacks;
    q->state = NVME_QUEUE_STATE_ACTIVE;
    q->admin_queue = cfg->admin_queue;
    q->host_cq_phase = 1U;
    q->dev_cq_phase = 1U;

    q_zero(q->sq, need_sq);
    q_zero(q->cq, need_cq);
    q_zero(q->requests, (size_t)cfg->depth * sizeof(nvme_request_t));
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_queue_destroy(nvme_queue_t *q)
{
    if (!q) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (q->state == NVME_QUEUE_STATE_ACTIVE) {
        return NVME_QUEUE_ERR_BAD_STATE;
    }
    q_zero(q, sizeof(*q));
    return NVME_QUEUE_OK;
}

static int find_free_cid(const nvme_queue_t *q)
{
    uint32_t i;
    for (i = 0U; i < q->depth; ++i) {
        if (request_slot_reusable(q->requests[i].state)) {
            return (int)i;
        }
    }
    return -1;
}

static uint32_t count_free_cids(const nvme_queue_t *q)
{
    uint32_t i;
    uint32_t count = 0U;
    for (i = 0U; i < q->depth; ++i) {
        if (request_slot_reusable(q->requests[i].state)) {
            ++count;
        }
    }
    return count;
}

nvme_queue_result_t nvme_queue_submit(nvme_queue_t *q, nvme_command_t *cmd,
                                      uint64_t now_ns, void *cookie,
                                      uint16_t *out_cid)
{
    if (!q || !cmd) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (q->state == NVME_QUEUE_STATE_REMOVED) {
        return NVME_QUEUE_ERR_DEVICE_REMOVED;
    }
    if (q->state != NVME_QUEUE_STATE_ACTIVE) {
        return NVME_QUEUE_ERR_BAD_STATE;
    }
    nvme_codec_status_t vst = nvme_cmd_validate_basic_ctx(cmd, q->admin_queue);
    if (vst != NVME_CODEC_OK) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    /* Never overwrite a command the controller has not consumed. */
    if (q->sq_pending >= q->depth || q->outstanding >= q->depth) {
        return NVME_QUEUE_ERR_FULL;
    }
    int slot = find_free_cid(q);
    if (slot < 0) {
        return NVME_QUEUE_ERR_FULL;
    }
    uint16_t cid = (uint16_t)((uint32_t)slot + 1U);
    nvme_request_t *req = &q->requests[slot];
    req->generation++;
    req->state = (uint8_t)NVME_REQ_PENDING;
    req->opcode = cmd->opcode;
    req->command_id = cid;
    req->nsid = cmd->nsid;
    req->submit_time_ns = now_ns;
    req->deadline_ns = 0U;
    req->user_cookie = cookie;
    q_zero(&req->completion, sizeof(req->completion));
    if (cmd->opcode == NVME_OP_NVM_READ || cmd->opcode == NVME_OP_NVM_WRITE) {
        req->expected_blocks = (uint16_t)(((cmd->cdw12 & 0xFFFFU) + 1U) & 0xFFFFU);
        if ((cmd->cdw12 & 0xFFFFU) == 0xFFFFU) {
            req->expected_blocks = 0xFFFFU;
        }
    } else {
        req->expected_blocks = 0U;
    }

    cmd->command_id = cid;
    nvme_cmd_encode(cmd, q->sq + ((size_t)q->sq_tail * (size_t)NVME_SQE_SIZE));
    q->sq_tail = q_next_index(q->sq_tail, q->depth);
    q->sq_pending++;
    q->outstanding++;
    req->state = (uint8_t)NVME_REQ_SUBMITTED;
    if (out_cid) {
        *out_cid = cid;
    }
    if (q->callbacks.ring_sq) {
        q->callbacks.ring_sq(q->callbacks.ctx, q->qid, q->sq_tail);
    }
    return NVME_QUEUE_OK;
}

static bool completion_is_success(const nvme_completion_t *cqe)
{
    return nvme_cqe_status_code(cqe) == 0U && nvme_cqe_status_type(cqe) == 0U;
}

nvme_queue_result_t nvme_queue_poll(nvme_queue_t *q, nvme_completion_t *out_cqe,
                                    uint16_t *out_cid,
                                    nvme_request_state_t *out_state)
{
    if (!q) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (q->state == NVME_QUEUE_STATE_FREE) {
        return NVME_QUEUE_ERR_BAD_STATE;
    }
    if (q->state == NVME_QUEUE_STATE_REMOVED) {
        return NVME_QUEUE_ERR_DEVICE_REMOVED;
    }
    if (!out_cqe) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }

    const uint8_t *slot_ptr = q->cq + ((size_t)q->cq_head * (size_t)NVME_CQE_SIZE);
    nvme_completion_t cqe;
    nvme_cqe_decode(slot_ptr, &cqe);
    if (nvme_cqe_phase(&cqe) != q->host_cq_phase) {
        return NVME_QUEUE_EMPTY;
    }

    /* Consume the completion slot before validating its contents so a
     * malformed entry cannot wedge the queue head. */
    q->cq_head = q_next_index(q->cq_head, q->depth);
    if (q->cq_head == 0U) {
        q->host_cq_phase ^= 1U;
    }
    if (q->cq_used > 0U) {
        q->cq_used--;
    }
    if (q->callbacks.ring_cq) {
        q->callbacks.ring_cq(q->callbacks.ctx, q->qid, q->cq_head);
    }
    *out_cqe = cqe;
    if (out_cid) {
        *out_cid = cqe.command_id;
    }
    if (out_state) {
        *out_state = NVME_REQ_FREE;
    }

    if (cqe.sq_id != (uint16_t)q->qid || (uint32_t)cqe.sq_head >= q->depth) {
        return NVME_QUEUE_ERR_CQ_CORRUPT;
    }
    if (cqe.command_id == 0U || (uint32_t)cqe.command_id > q->depth) {
        return NVME_QUEUE_ERR_NOT_FOUND;
    }
    uint32_t index = (uint32_t)cqe.command_id - 1U;
    nvme_request_t *req = &q->requests[index];
    if (req->command_id != cqe.command_id) {
        return NVME_QUEUE_ERR_NOT_FOUND;
    }
    if (req->state == (uint8_t)NVME_REQ_FREE) {
        return NVME_QUEUE_ERR_NOT_FOUND;
    }
    if (req->state == (uint8_t)NVME_REQ_COMPLETED ||
        req->state == (uint8_t)NVME_REQ_FAILED ||
        req->state == (uint8_t)NVME_REQ_CANCELLED) {
        if (out_state) {
            *out_state = (nvme_request_state_t)req->state;
        }
        return NVME_QUEUE_ERR_DUPLICATE;
    }
    if (req->state == (uint8_t)NVME_REQ_TIMED_OUT) {
        /* A late completion proves the controller finished with this command.
         * Report it as stale, but release the held slot now. */
        req->completion = cqe;
        req->state = (uint8_t)NVME_REQ_FAILED;
        if (q->outstanding > 0U) {
            q->outstanding--;
        }
        if (out_state) {
            *out_state = NVME_REQ_FAILED;
        }
        return NVME_QUEUE_ERR_STALE;
    }
    if (req->state != (uint8_t)NVME_REQ_SUBMITTED &&
        req->state != (uint8_t)NVME_REQ_CANCELLING) {
        return NVME_QUEUE_ERR_STALE;
    }

    nvme_request_state_t new_state;
    if (completion_is_success(&cqe)) {
        new_state = NVME_REQ_COMPLETED;
    } else {
        uint8_t sc = nvme_cqe_status_code(&cqe);
        if (req->state == (uint8_t)NVME_REQ_CANCELLING &&
            (sc == NVME_SC_ABORTED_BY_REQUEST ||
             sc == NVME_SC_ABORTED_QUEUE_DELETION ||
             sc == NVME_SC_ABORTED_DUE_TO_RESET)) {
            new_state = NVME_REQ_CANCELLED;
        } else {
            new_state = NVME_REQ_FAILED;
        }
    }
    req->completion = cqe;
    req->state = (uint8_t)new_state;
    if (q->outstanding > 0U) {
        q->outstanding--;
    }
    if (out_state) {
        *out_state = new_state;
    }
    if (q->callbacks.on_done) {
        q->callbacks.on_done(q->callbacks.ctx, q->qid, req->command_id,
                             new_state, &req->completion, req->user_cookie);
    }
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_queue_cancel(nvme_queue_t *q, uint16_t cid,
                                      uint64_t now_ns)
{
    (void)now_ns;
    if (!q) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (q->state == NVME_QUEUE_STATE_REMOVED) {
        return NVME_QUEUE_ERR_DEVICE_REMOVED;
    }
    if (cid == 0U || (uint32_t)cid > q->depth) {
        return NVME_QUEUE_ERR_NOT_FOUND;
    }
    nvme_request_t *req = &q->requests[(uint32_t)cid - 1U];
    if (req->state == (uint8_t)NVME_REQ_PENDING) {
        /* A command not yet visible to the controller can be cancelled. */
        req->state = (uint8_t)NVME_REQ_CANCELLED;
        if (q->outstanding > 0U) {
            q->outstanding--;
        }
        nvme_completion_t completion;
        q_zero(&completion, sizeof(completion));
        completion.command_id = cid;
        completion.sq_id = (uint16_t)q->qid;
        completion.status_field = nvme_status_make(NVME_SCT_GENERIC,
                                                   NVME_SC_ABORTED_BY_REQUEST,
                                                   true);
        req->completion = completion;
        if (q->callbacks.on_done) {
            q->callbacks.on_done(q->callbacks.ctx, q->qid, cid,
                                 NVME_REQ_CANCELLED, &completion,
                                 req->user_cookie);
        }
        return NVME_QUEUE_OK;
    }
    if (req->state == (uint8_t)NVME_REQ_SUBMITTED) {
        /* In-flight cancellation is a request, not a guarantee. The command
         * keeps its CID and buffers until the controller reports completion. */
        req->state = (uint8_t)NVME_REQ_CANCELLING;
        return NVME_QUEUE_ERR_BUSY;
    }
    if (req->state == (uint8_t)NVME_REQ_TIMED_OUT) {
        return NVME_QUEUE_ERR_TIMEOUT;
    }
    if (req->state == (uint8_t)NVME_REQ_CANCELLING) {
        return NVME_QUEUE_ERR_BUSY;
    }
    return NVME_QUEUE_ERR_NOT_FOUND;
}

nvme_queue_result_t nvme_queue_set_deadline(nvme_queue_t *q, uint16_t cid,
                                            uint64_t deadline_ns)
{
    if (!q) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (q->state == NVME_QUEUE_STATE_REMOVED) {
        return NVME_QUEUE_ERR_DEVICE_REMOVED;
    }
    if (cid == 0U || (uint32_t)cid > q->depth) {
        return NVME_QUEUE_ERR_NOT_FOUND;
    }
    nvme_request_t *req = &q->requests[(uint32_t)cid - 1U];
    if (req->state != (uint8_t)NVME_REQ_SUBMITTED &&
        req->state != (uint8_t)NVME_REQ_CANCELLING) {
        return NVME_QUEUE_ERR_NOT_FOUND;
    }
    req->deadline_ns = deadline_ns;
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_queue_check_timeouts(nvme_queue_t *q, uint64_t now_ns,
                                              uint32_t *out_timed_out)
{
    if (!q) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (q->state == NVME_QUEUE_STATE_REMOVED) {
        return NVME_QUEUE_ERR_DEVICE_REMOVED;
    }
    if (out_timed_out) {
        *out_timed_out = 0U;
    }
    uint32_t i;
    uint32_t count = 0U;
    for (i = 0U; i < q->depth; ++i) {
        nvme_request_t *req = &q->requests[i];
        if ((req->state != (uint8_t)NVME_REQ_SUBMITTED &&
             req->state != (uint8_t)NVME_REQ_CANCELLING) ||
            req->deadline_ns == 0U || now_ns < req->deadline_ns) {
            continue;
        }
        req->state = (uint8_t)NVME_REQ_TIMED_OUT;
        /* Do not release the command ID or buffers here. The device may still
         * own DMA. Only reset cleanup or a late completion releases them. */
        if (q->callbacks.on_done) {
            q->callbacks.on_done(q->callbacks.ctx, q->qid, req->command_id,
                                 NVME_REQ_TIMED_OUT, &req->completion,
                                 req->user_cookie);
        }
        ++count;
    }
    if (out_timed_out) {
        *out_timed_out = count;
    }
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_queue_quiesce(nvme_queue_t *q)
{
    if (!q) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (q->state == NVME_QUEUE_STATE_REMOVED) {
        return NVME_QUEUE_ERR_DEVICE_REMOVED;
    }
    if (q->state == NVME_QUEUE_STATE_FREE) {
        return NVME_QUEUE_ERR_BAD_STATE;
    }
    if (q->state == NVME_QUEUE_STATE_ACTIVE) {
        q->state = NVME_QUEUE_STATE_QUIESCED;
    }
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_queue_reset_cleanup(nvme_queue_t *q)
{
    if (!q) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (q->state != NVME_QUEUE_STATE_QUIESCED &&
        q->state != NVME_QUEUE_STATE_REMOVED) {
        return NVME_QUEUE_ERR_BAD_STATE;
    }
    nvme_queue_state_t next_state = (q->state == NVME_QUEUE_STATE_REMOVED)
                                        ? NVME_QUEUE_STATE_FREE
                                        : NVME_QUEUE_STATE_ACTIVE;
    nvme_completion_t aborted;
    q_zero(&aborted, sizeof(aborted));
    aborted.sq_id = (uint16_t)q->qid;
    aborted.status_field = nvme_status_make(NVME_SCT_GENERIC,
                                            NVME_SC_ABORTED_DUE_TO_RESET, true);
    uint32_t i;
    for (i = 0U; i < q->depth; ++i) {
        nvme_request_t *req = &q->requests[i];
        if (req->state == (uint8_t)NVME_REQ_PENDING ||
            req->state == (uint8_t)NVME_REQ_SUBMITTED ||
            req->state == (uint8_t)NVME_REQ_CANCELLING) {
            aborted.command_id = req->command_id;
            req->completion = aborted;
            req->state = (uint8_t)NVME_REQ_FAILED;
            if (q->callbacks.on_done) {
                q->callbacks.on_done(q->callbacks.ctx, q->qid, req->command_id,
                                     NVME_REQ_FAILED, &req->completion,
                                     req->user_cookie);
            }
        }
    }
    q_zero(q->sq, (size_t)q->depth * (size_t)NVME_SQE_SIZE);
    q_zero(q->cq, (size_t)q->depth * (size_t)NVME_CQE_SIZE);
    q_zero(q->requests, (size_t)q->depth * sizeof(nvme_request_t));
    q->sq_tail = 0U;
    q->sq_head = 0U;
    q->cq_head = 0U;
    q->dev_cq_tail = 0U;
    q->outstanding = 0U;
    q->sq_pending = 0U;
    q->cq_used = 0U;
    q->host_cq_phase = 1U;
    q->dev_cq_phase = 1U;
    q->reset_generation++;
    q->state = next_state;
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_queue_remove(nvme_queue_t *q)
{
    if (!q) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (q->state == NVME_QUEUE_STATE_REMOVED) {
        return NVME_QUEUE_ERR_DEVICE_REMOVED;
    }
    if (q->state == NVME_QUEUE_STATE_FREE) {
        return NVME_QUEUE_ERR_BAD_STATE;
    }
    nvme_completion_t removed;
    q_zero(&removed, sizeof(removed));
    removed.sq_id = (uint16_t)q->qid;
    removed.status_field = nvme_status_make(NVME_SCT_GENERIC,
                                            NVME_SC_ABORTED_BY_REQUEST, true);
    uint32_t i;
    for (i = 0U; i < q->depth; ++i) {
        nvme_request_t *req = &q->requests[i];
        if (req->state == (uint8_t)NVME_REQ_PENDING ||
            req->state == (uint8_t)NVME_REQ_SUBMITTED ||
            req->state == (uint8_t)NVME_REQ_CANCELLING ||
            req->state == (uint8_t)NVME_REQ_TIMED_OUT) {
            bool already_timed_out = req->state == (uint8_t)NVME_REQ_TIMED_OUT;
            removed.command_id = req->command_id;
            req->completion = removed;
            req->state = (uint8_t)NVME_REQ_FAILED;
            if (!already_timed_out && q->callbacks.on_done) {
                q->callbacks.on_done(q->callbacks.ctx, q->qid, req->command_id,
                                     NVME_REQ_FAILED, &req->completion,
                                     req->user_cookie);
            }
        }
    }
    q->outstanding = 0U;
    q->sq_pending = 0U;
    q->cq_used = 0U;
    q->state = NVME_QUEUE_STATE_REMOVED;
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_queue_request_info(const nvme_queue_t *q, uint16_t cid,
                                            nvme_request_t *out_info)
{
    if (!q || !out_info) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (cid == 0U || (uint32_t)cid > q->depth) {
        return NVME_QUEUE_ERR_NOT_FOUND;
    }
    const nvme_request_t *req = &q->requests[(uint32_t)cid - 1U];
    if (req->state == (uint8_t)NVME_REQ_FREE) {
        return NVME_QUEUE_ERR_NOT_FOUND;
    }
    *out_info = *req;
    return NVME_QUEUE_OK;
}

nvme_queue_state_t nvme_queue_get_state(const nvme_queue_t *q)
{
    if (!q) {
        return NVME_QUEUE_STATE_FREE;
    }
    return q->state;
}

uint32_t nvme_queue_outstanding(const nvme_queue_t *q)
{
    return q ? q->outstanding : 0U;
}

uint32_t nvme_queue_free_cids(const nvme_queue_t *q)
{
    return q ? count_free_cids(q) : 0U;
}

nvme_queue_result_t nvme_queue_device_fetch_sq(nvme_queue_t *q,
                                               nvme_command_t *out_cmd)
{
    if (!q || !out_cmd) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (q->state == NVME_QUEUE_STATE_REMOVED) {
        return NVME_QUEUE_ERR_DEVICE_REMOVED;
    }
    if (q->state != NVME_QUEUE_STATE_ACTIVE &&
        q->state != NVME_QUEUE_STATE_QUIESCED) {
        return NVME_QUEUE_ERR_BAD_STATE;
    }
    if (q->sq_pending == 0U) {
        return NVME_QUEUE_EMPTY;
    }
    const uint8_t *slot_ptr = q->sq + ((size_t)q->sq_head * (size_t)NVME_SQE_SIZE);
    nvme_cmd_decode(slot_ptr, out_cmd);
    q->sq_head = q_next_index(q->sq_head, q->depth);
    q->sq_pending--;
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_queue_device_post_cq(nvme_queue_t *q,
                                              const nvme_completion_t *cqe)
{
    if (!q || !cqe) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (q->state == NVME_QUEUE_STATE_REMOVED) {
        return NVME_QUEUE_ERR_DEVICE_REMOVED;
    }
    if (q->state != NVME_QUEUE_STATE_ACTIVE &&
        q->state != NVME_QUEUE_STATE_QUIESCED) {
        return NVME_QUEUE_ERR_BAD_STATE;
    }
    if (q->cq_used >= q->depth) {
        return NVME_QUEUE_ERR_FULL;
    }
    nvme_completion_t entry = *cqe;
    entry.status_field = nvme_cqe_with_phase(&entry, q->dev_cq_phase);
    uint8_t *slot_ptr = q->cq + ((size_t)q->dev_cq_tail * (size_t)NVME_CQE_SIZE);
    nvme_cqe_encode(&entry, slot_ptr);
    q->dev_cq_tail = q_next_index(q->dev_cq_tail, q->depth);
    if (q->dev_cq_tail == 0U) {
        q->dev_cq_phase ^= 1U;
    }
    q->cq_used++;
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_queue_device_complete(nvme_queue_t *q, uint16_t cid,
                                               uint32_t result, uint8_t sct,
                                               uint8_t sc)
{
    if (!q) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    nvme_completion_t cqe;
    q_zero(&cqe, sizeof(cqe));
    cqe.result = result;
    cqe.sq_head = q->sq_head;
    cqe.sq_id = (uint16_t)q->qid;
    cqe.command_id = cid;
    cqe.status_field = nvme_status_make(sct, sc, false);
    return nvme_queue_device_post_cq(q, &cqe);
}

nvme_queue_result_t nvme_queue_device_reset(nvme_queue_t *q)
{
    if (!q) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (q->state == NVME_QUEUE_STATE_FREE) {
        return NVME_QUEUE_ERR_BAD_STATE;
    }
    /* Device-side view only: discard unconsumed submissions and reset the
     * completion producer phase. Host side is cleared by reset_cleanup(). */
    q->dev_cq_tail = 0U;
    q->dev_cq_phase = 1U;
    q->sq_head = 0U;
    q->sq_pending = 0U;
    q->cq_used = 0U;
    return NVME_QUEUE_OK;
}
