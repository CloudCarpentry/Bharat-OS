/* SPDX-License-Identifier: MIT */
#include "nvme_sim.h"

static void sim_zero(void *dst, size_t len)
{
    uint8_t *p = (uint8_t *)dst;
    size_t i;
    for (i = 0U; i < len; ++i) {
        p[i] = 0U;
    }
}

static void sim_copy(void *dst, const void *src, size_t len)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    size_t i;
    for (i = 0U; i < len; ++i) {
        d[i] = s[i];
    }
}

static bool sim_is_power_of_two(uint32_t v)
{
    return v != 0U && (v & (v - 1U)) == 0U;
}

static bool sim_block_size_valid(uint32_t bs)
{
    return bs == 512U || bs == 1024U || bs == 2048U || bs == 4096U;
}

static uint8_t log2_exponent(uint32_t v)
{
    uint8_t e = 0U;
    uint32_t x = v;
    while (x > 1U) {
        x >>= 1U;
        ++e;
    }
    return e;
}

static void put_ascii_padded(uint8_t *dst, size_t len, const char *src)
{
    size_t i = 0U;
    if (src) {
        while (i < len && src[i] != '\0') {
            dst[i] = (uint8_t)src[i];
            ++i;
        }
    }
    while (i < len) {
        dst[i] = 0x20U;
        ++i;
    }
}

nvme_queue_result_t nvme_sim_init(nvme_sim_controller_t *sim,
                                  const nvme_sim_config_t *cfg,
                                  uint8_t *storage, size_t storage_bytes)
{
    if (!sim || !cfg || !storage) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (cfg->nsid == 0U || cfg->nsid == 0xFFFFFFFFU ||
        !sim_block_size_valid(cfg->block_size) || cfg->block_count == 0U ||
        !sim_is_power_of_two(cfg->page_size) ||
        cfg->page_size < NVME_DMA_PAGE_MIN ||
        cfg->page_size > NVME_DMA_PAGE_MAX) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (cfg->max_queue_depth < 2U ||
        cfg->max_queue_depth > NVME_MAX_QUEUE_DEPTH ||
        cfg->max_queues < 2U || cfg->max_queues > NVME_SIM_MAX_QUEUES) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (cfg->block_count > (UINT64_MAX / (uint64_t)cfg->block_size)) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    uint64_t need = cfg->block_count * (uint64_t)cfg->block_size;
    if (need > (uint64_t)storage_bytes) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (cfg->max_transfer_bytes != 0U &&
        cfg->max_transfer_bytes < cfg->block_size) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }

    sim_zero(sim, sizeof(*sim));
    sim->cfg = *cfg;
    sim->storage = storage;
    sim->storage_bytes = storage_bytes;
    sim->ready = true;
    sim->next_queue_cursor = 0U;
    sim->cq_present[0] = true;
    sim->sq_present[0] = true;
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_sim_add_dma_region(nvme_sim_controller_t *sim,
                                            uint64_t device_base, void *host,
                                            uint32_t length)
{
    if (!sim || !host || length == 0U) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (device_base + (uint64_t)length < device_base) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    uint32_t i;
    for (i = 0U; i < NVME_SIM_MAX_DMA_REGIONS; ++i) {
        if (!sim->dma_regions[i].used) {
            sim->dma_regions[i].used = true;
            sim->dma_regions[i].device_base = device_base;
            sim->dma_regions[i].host = host;
            sim->dma_regions[i].length = length;
            return NVME_QUEUE_OK;
        }
    }
    return NVME_QUEUE_ERR_FULL;
}

static uint8_t *sim_dma_resolve(nvme_sim_controller_t *sim, uint64_t addr,
                                uint32_t len)
{
    uint32_t i;
    for (i = 0U; i < NVME_SIM_MAX_DMA_REGIONS; ++i) {
        nvme_sim_dma_region_t *r = &sim->dma_regions[i];
        if (!r->used || addr < r->device_base) {
            continue;
        }
        uint64_t off = addr - r->device_base;
        if (off > (uint64_t)r->length) {
            continue;
        }
        if ((uint64_t)len > (uint64_t)r->length - off) {
            continue;
        }
        return (uint8_t *)r->host + (size_t)off;
    }
    return NULL;
}

static bool sim_dma_access(nvme_sim_controller_t *sim, uint64_t prp1,
                           uint64_t prp2, uint32_t len, void *cpu_buf,
                           bool device_to_host)
{
    if (nvme_prp_validate(prp1, prp2, len, sim->cfg.page_size) != NVME_CODEC_OK) {
        return false;
    }
    uint64_t offset = prp1 & (uint64_t)(sim->cfg.page_size - 1U);
    uint32_t first = sim->cfg.page_size - (uint32_t)offset;
    if (first > len) {
        first = len;
    }
    uint8_t *dst = sim_dma_resolve(sim, prp1, first);
    if (!dst) {
        return false;
    }
    uint8_t *cpu = (uint8_t *)cpu_buf;
    if (device_to_host) {
        sim_copy(dst, cpu, first);
    } else {
        sim_copy(cpu, dst, first);
    }
    if (len > first) {
        uint32_t rest = len - first;
        uint8_t *dst2 = sim_dma_resolve(sim, prp2, rest);
        if (!dst2) {
            return false;
        }
        if (device_to_host) {
            sim_copy(dst2, cpu + first, rest);
        } else {
            sim_copy(cpu + first, dst2, rest);
        }
    }
    return true;
}

static nvme_queue_t *sim_find_queue(nvme_sim_controller_t *sim, uint32_t qid)
{
    uint32_t i;
    for (i = 0U; i < sim->cfg.max_queues && i < NVME_SIM_MAX_QUEUES; ++i) {
        if (sim->queues[i] && sim->queues[i]->qid == qid) {
            return sim->queues[i];
        }
    }
    return NULL;
}

nvme_queue_result_t nvme_sim_attach_queue(nvme_sim_controller_t *sim,
                                          nvme_queue_t *q)
{
    if (!sim || !q) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (q->qid >= sim->cfg.max_queues || q->qid >= NVME_SIM_MAX_QUEUES) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (q->depth < 2U || q->depth > sim->cfg.max_queue_depth) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (sim->queues[q->qid] != NULL) {
        return NVME_QUEUE_ERR_DUPLICATE;
    }
    sim->queues[q->qid] = q;
    if (q->qid != 0U) {
        sim->cq_present[q->qid] = true;
        sim->sq_present[q->qid] = true;
    }
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_sim_detach_queue(nvme_sim_controller_t *sim,
                                          uint32_t qid)
{
    if (!sim || qid >= sim->cfg.max_queues || qid >= NVME_SIM_MAX_QUEUES) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (!sim->queues[qid]) {
        return NVME_QUEUE_ERR_NOT_FOUND;
    }
    sim->queues[qid] = NULL;
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_sim_build_controller_identify(const nvme_sim_controller_t *sim,
                                                       uint8_t buf[NVME_IDENTIFY_SIZE])
{
    if (!sim || !buf) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    sim_zero(buf, NVME_IDENTIFY_SIZE);
    nvme_le16_put(buf + NVME_ID_CTRL_VID, 0x1B36U);
    nvme_le16_put(buf + NVME_ID_CTRL_SSVID, 0x1B36U);
    put_ascii_padded(buf + NVME_ID_CTRL_SN, NVME_ID_CTRL_SN_LEN, sim->cfg.serial);
    put_ascii_padded(buf + NVME_ID_CTRL_MN, NVME_ID_CTRL_MN_LEN, sim->cfg.model);
    put_ascii_padded(buf + NVME_ID_CTRL_FR, NVME_ID_CTRL_FR_LEN, sim->cfg.firmware);
    uint8_t max_es = log2_exponent(sim->cfg.max_queue_depth);
    if (max_es > 15U) {
        max_es = 15U;
    }
    buf[NVME_ID_CTRL_MDTS] = (sim->cfg.max_transfer_bytes == 0U)
                                 ? 0U
                                 : (uint8_t)(sim->cfg.max_transfer_bytes /
                                             sim->cfg.page_size);
    nvme_le16_put(buf + NVME_ID_CTRL_CNTLID, 1U);
    nvme_le32_put(buf + NVME_ID_CTRL_VER, 0x00010400U);
    buf[NVME_ID_CTRL_SQES] = (uint8_t)((1U & 0x0FU) | ((uint32_t)max_es << 4));
    buf[NVME_ID_CTRL_CQES] = (uint8_t)((1U & 0x0FU) | ((uint32_t)max_es << 4));
    nvme_le16_put(buf + NVME_ID_CTRL_MAXCMD, (uint16_t)sim->cfg.max_queue_depth);
    nvme_le32_put(buf + NVME_ID_CTRL_NN, 1U);
    nvme_le16_put(buf + NVME_ID_CTRL_ONCS, 0U);
    buf[NVME_ID_CTRL_VWC] = sim->cfg.flush_supported ? 0x01U : 0x00U;
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_sim_build_namespace_identify(const nvme_sim_controller_t *sim,
                                                      uint8_t buf[NVME_IDENTIFY_SIZE])
{
    if (!sim || !buf) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    sim_zero(buf, NVME_IDENTIFY_SIZE);
    nvme_le64_put(buf + NVME_ID_NS_NSZE, sim->cfg.block_count);
    nvme_le64_put(buf + NVME_ID_NS_NCAP, sim->cfg.block_count);
    nvme_le64_put(buf + NVME_ID_NS_NUSE, 0U);
    buf[NVME_ID_NS_NLBAF] = 0U;
    buf[NVME_ID_NS_FLBAS] = 0U;
    uint32_t lba_format = ((uint32_t)log2_exponent(sim->cfg.block_size) & 0xFFU) << 16;
    nvme_le32_put(buf + NVME_ID_NS_LBAF, lba_format);
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_sim_build_ns_list(const nvme_sim_controller_t *sim,
                                           uint8_t buf[NVME_IDENTIFY_SIZE])
{
    if (!sim || !buf) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    sim_zero(buf, NVME_IDENTIFY_SIZE);
    nvme_le32_put(buf, sim->cfg.nsid);
    return NVME_QUEUE_OK;
}

static uint32_t sim_alloc_pending(nvme_sim_controller_t *sim)
{
    uint32_t i;
    for (i = 0U; i < NVME_SIM_MAX_PENDING; ++i) {
        if (!sim->pending[i].used) {
            sim_zero(&sim->pending[i], sizeof(sim->pending[i]));
            sim->pending[i].used = true;
            return i;
        }
    }
    return NVME_SIM_MAX_PENDING;
}

static nvme_cmd_caps_t sim_caps(const nvme_sim_controller_t *sim)
{
    nvme_cmd_caps_t caps;
    caps.supported_commands = NVME_CMD_CAP_ALL_ADMIN |
                              NVME_CMD_CAP_NVM_READ |
                              NVME_CMD_CAP_NVM_WRITE;
    if (sim->cfg.flush_supported) {
        caps.supported_commands |= NVME_CMD_CAP_NVM_FLUSH;
    }
    caps.max_transfer_bytes = sim->cfg.max_transfer_bytes;
    caps.min_page_size = sim->cfg.page_size;
    caps.max_queue_depth = sim->cfg.max_queue_depth;
    return caps;
}

typedef struct sim_exec_result {
    uint32_t result;
    uint8_t sct;
    uint8_t sc;
} sim_exec_result_t;

static sim_exec_result_t sim_ok_result(void)
{
    sim_exec_result_t r;
    r.result = 0U;
    r.sct = NVME_SCT_GENERIC;
    r.sc = NVME_SC_SUCCESS;
    return r;
}

static sim_exec_result_t sim_err_result(uint8_t sct, uint8_t sc)
{
    sim_exec_result_t r;
    r.result = 0U;
    r.sct = sct;
    r.sc = sc;
    return r;
}

static bool sim_backend_failure_active(nvme_sim_controller_t *sim,
                                       uint8_t *sct, uint8_t *sc)
{
    if (sim->injected_failures_remaining > 0U) {
        sim->injected_failures_remaining--;
        *sct = sim->injected_failure_sct;
        *sc = sim->injected_failure_sc;
        return true;
    }
    if (sim->backend_failure) {
        *sct = sim->backend_failure_sct;
        *sc = sim->backend_failure_sc;
        return true;
    }
    return false;
}

static sim_exec_result_t sim_exec_admin(nvme_sim_controller_t *sim,
                                        const nvme_command_t *cmd)
{
    uint8_t cns = (uint8_t)(cmd->cdw10 & 0xFFU);
    if (cmd->opcode == NVME_OP_ADMIN_IDENTIFY) {
        uint8_t buf[NVME_IDENTIFY_SIZE];
        if (cns == NVME_CNS_CONTROLLER) {
            (void)nvme_sim_build_controller_identify(sim, buf);
        } else if (cns == NVME_CNS_NAMESPACE) {
            if (cmd->nsid != sim->cfg.nsid) {
                return sim_err_result(NVME_SCT_GENERIC, NVME_SC_INVALID_NAMESPACE);
            }
            (void)nvme_sim_build_namespace_identify(sim, buf);
        } else {
            (void)nvme_sim_build_ns_list(sim, buf);
        }
        if (!sim_dma_access(sim, cmd->prp1, cmd->prp2, NVME_IDENTIFY_SIZE,
                            buf, true)) {
            return sim_err_result(NVME_SCT_GENERIC, NVME_SC_DATA_TRANSFER_ERROR);
        }
        sim->identify_count++;
        return sim_ok_result();
    }
    if (cmd->opcode == NVME_OP_ADMIN_CREATE_CQ ||
        cmd->opcode == NVME_OP_ADMIN_CREATE_SQ) {
        uint16_t qid = (uint16_t)(cmd->cdw10 & 0xFFFFU);
        if (qid >= sim->cfg.max_queues) {
            return sim_err_result(NVME_SCT_GENERIC, NVME_SC_INVALID_FIELD);
        }
        bool *present = (cmd->opcode == NVME_OP_ADMIN_CREATE_CQ)
                            ? &sim->cq_present[qid]
                            : &sim->sq_present[qid];
        if (*present) {
            return sim_err_result(NVME_SCT_GENERIC, NVME_SC_INVALID_FIELD);
        }
        *present = true;
        return sim_ok_result();
    }
    if (cmd->opcode == NVME_OP_ADMIN_DELETE_CQ ||
        cmd->opcode == NVME_OP_ADMIN_DELETE_SQ) {
        uint16_t qid = (uint16_t)(cmd->cdw10 & 0xFFFFU);
        if (qid == 0U || qid >= sim->cfg.max_queues) {
            return sim_err_result(NVME_SCT_GENERIC, NVME_SC_INVALID_FIELD);
        }
        bool *present = (cmd->opcode == NVME_OP_ADMIN_DELETE_CQ)
                            ? &sim->cq_present[qid]
                            : &sim->sq_present[qid];
        if (!*present) {
            return sim_err_result(NVME_SCT_GENERIC, NVME_SC_INVALID_FIELD);
        }
        *present = false;
        return sim_ok_result();
    }
    return sim_err_result(NVME_SCT_GENERIC, NVME_SC_INVALID_OPCODE);
}

static sim_exec_result_t sim_exec_nvm(nvme_sim_controller_t *sim,
                                      const nvme_command_t *cmd)
{
    if (cmd->nsid != sim->cfg.nsid) {
        return sim_err_result(NVME_SCT_GENERIC, NVME_SC_INVALID_NAMESPACE);
    }
    if (cmd->opcode == NVME_OP_NVM_FLUSH) {
        if (!sim->cfg.flush_supported) {
            return sim_err_result(NVME_SCT_GENERIC, NVME_SC_INVALID_OPCODE);
        }
        uint8_t sct, sc;
        if (sim_backend_failure_active(sim, &sct, &sc)) {
            return sim_err_result(sct, sc);
        }
        sim->flush_count++;
        return sim_ok_result();
    }
    if (cmd->opcode != NVME_OP_NVM_READ && cmd->opcode != NVME_OP_NVM_WRITE) {
        return sim_err_result(NVME_SCT_GENERIC, NVME_SC_INVALID_OPCODE);
    }
    uint64_t slba = (uint64_t)cmd->cdw10 | ((uint64_t)cmd->cdw11 << 32);
    uint32_t blocks = (uint32_t)(cmd->cdw12 & 0xFFFFU) + 1U;
    if (slba >= sim->cfg.block_count ||
        (uint64_t)blocks > sim->cfg.block_count - slba) {
        return sim_err_result(NVME_SCT_COMMAND_SPECIFIC, NVME_SC_LBA_OUT_OF_RANGE);
    }
    uint64_t byte_len = (uint64_t)blocks * (uint64_t)sim->cfg.block_size;
    if (byte_len > 0xFFFFFFFFULL) {
        return sim_err_result(NVME_SCT_COMMAND_SPECIFIC, NVME_SC_CAPACITY_EXCEEDED);
    }
    if (sim->cfg.max_transfer_bytes != 0U &&
        byte_len > (uint64_t)sim->cfg.max_transfer_bytes) {
        return sim_err_result(NVME_SCT_COMMAND_SPECIFIC, NVME_SC_CAPACITY_EXCEEDED);
    }
    if (cmd->opcode == NVME_OP_NVM_WRITE && sim->cfg.read_only) {
        return sim_err_result(NVME_SCT_COMMAND_SPECIFIC, NVME_SC_WRITE_PROTECTED);
    }
    if (nvme_prp_validate(cmd->prp1, cmd->prp2, (uint32_t)byte_len,
                          sim->cfg.page_size) != NVME_CODEC_OK) {
        return sim_err_result(NVME_SCT_GENERIC, NVME_SC_DATA_TRANSFER_ERROR);
    }
    uint8_t sct, sc;
    if (sim_backend_failure_active(sim, &sct, &sc)) {
        return sim_err_result(sct, sc);
    }
    uint64_t byte_off = slba * (uint64_t)sim->cfg.block_size;
    if (byte_off + byte_len > (uint64_t)sim->storage_bytes) {
        return sim_err_result(NVME_SCT_COMMAND_SPECIFIC, NVME_SC_CAPACITY_EXCEEDED);
    }
    if (cmd->opcode == NVME_OP_NVM_READ) {
        if (!sim_dma_access(sim, cmd->prp1, cmd->prp2, (uint32_t)byte_len,
                            sim->storage + byte_off, true)) {
            return sim_err_result(NVME_SCT_GENERIC, NVME_SC_DATA_TRANSFER_ERROR);
        }
        sim->read_count++;
    } else {
        if (!sim_dma_access(sim, cmd->prp1, cmd->prp2, (uint32_t)byte_len,
                            sim->storage + byte_off, false)) {
            return sim_err_result(NVME_SCT_GENERIC, NVME_SC_DATA_TRANSFER_ERROR);
        }
        sim->write_count++;
    }
    return sim_ok_result();
}

static sim_exec_result_t sim_exec_command(nvme_sim_controller_t *sim,
                                          const nvme_command_t *cmd,
                                          uint32_t qid)
{
    nvme_cmd_caps_t caps = sim_caps(sim);
    if (qid == 0U) {
        nvme_codec_status_t st =
            nvme_cmd_validate_ctx(cmd, &caps, sim->cfg.page_size, true);
        if (st != NVME_CODEC_OK) {
            if (st == NVME_CODEC_UNSUPPORTED) {
                return sim_err_result(NVME_SCT_GENERIC, NVME_SC_INVALID_OPCODE);
            }
            return sim_err_result(NVME_SCT_GENERIC, NVME_SC_INVALID_FIELD);
        }
        return sim_exec_admin(sim, cmd);
    }
    nvme_codec_status_t st = nvme_cmd_validate_ctx(cmd, &caps, sim->cfg.page_size, false);
    if (st != NVME_CODEC_OK) {
        if (st == NVME_CODEC_UNSUPPORTED) {
            return sim_err_result(NVME_SCT_GENERIC, NVME_SC_INVALID_OPCODE);
        }
        if (st == NVME_CODEC_OUT_OF_RANGE) {
            return sim_err_result(NVME_SCT_COMMAND_SPECIFIC, NVME_SC_CAPACITY_EXCEEDED);
        }
        return sim_err_result(NVME_SCT_GENERIC, NVME_SC_INVALID_FIELD);
    }
    return sim_exec_nvm(sim, cmd);
}

static void sim_schedule_completion(nvme_sim_controller_t *sim, uint32_t qid,
                                    uint16_t cid, sim_exec_result_t r)
{
    uint32_t slot = sim_alloc_pending(sim);
    if (slot >= NVME_SIM_MAX_PENDING) {
        return;
    }
    uint64_t delay;
    if (sim->has_next_delay) {
        delay = sim->next_delay_ns;
        sim->has_next_delay = false;
    } else {
        delay = sim->default_delay_ns;
    }
    uint64_t due = sim->now_ns + delay;
    if (due < sim->now_ns) {
        due = UINT64_MAX;
    }
    nvme_sim_op_t *op = &sim->pending[slot];
    op->used = true;
    op->post_blocked = false;
    op->qid = qid;
    op->cid = cid;
    op->due_ns = due;
    op->result = r.result;
    op->sct = r.sct;
    op->sc = r.sc;
}

nvme_queue_result_t nvme_sim_process(nvme_sim_controller_t *sim)
{
    if (!sim) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (sim->removed) {
        return NVME_QUEUE_ERR_DEVICE_REMOVED;
    }
    if (!sim->ready || sim->resetting) {
        return NVME_QUEUE_ERR_BAD_STATE;
    }

    uint32_t i;
    for (i = 0U; i < NVME_SIM_MAX_PENDING; ++i) {
        sim->pending[i].post_blocked = false;
    }

    for (;;) {
        bool progress = false;

        /* Fetch submissions while there is room to track them. */
        uint32_t fetched_this_pass = 0U;
        uint32_t qn = sim->cfg.max_queues;
        if (qn > NVME_SIM_MAX_QUEUES) {
            qn = NVME_SIM_MAX_QUEUES;
        }
        for (;;) {
            bool fetched_any = false;
            uint32_t k;
            for (k = 0U; k < qn; ++k) {
                uint32_t qi = (sim->next_queue_cursor + k) % qn;
                nvme_queue_t *q = sim->queues[qi];
                if (!q) {
                    continue;
                }
                if (nvme_sim_pending_count(sim) >= NVME_SIM_MAX_PENDING) {
                    fetched_any = false;
                    break;
                }
                nvme_command_t cmd;
                nvme_queue_result_t fr = nvme_queue_device_fetch_sq(q, &cmd);
                if (fr != NVME_QUEUE_OK) {
                    continue;
                }
                sim_exec_result_t r = sim_exec_command(sim, &cmd, q->qid);
                sim_schedule_completion(sim, q->qid, cmd.command_id, r);
                fetched_any = true;
                fetched_this_pass++;
                progress = true;
            }
            if (!fetched_any || fetched_this_pass > 65536U) {
                break;
            }
            sim->next_queue_cursor = (sim->next_queue_cursor + 1U) % qn;
        }

        /* Complete the earliest due operation. Out-of-order delays naturally
         * complete later-fetched commands before earlier ones. */
        int chosen = -1;
        uint64_t best_due = 0U;
        for (i = 0U; i < NVME_SIM_MAX_PENDING; ++i) {
            nvme_sim_op_t *op = &sim->pending[i];
            if (!op->used || op->post_blocked || op->due_ns > sim->now_ns) {
                continue;
            }
            if (chosen < 0 || op->due_ns < best_due) {
                chosen = (int)i;
                best_due = op->due_ns;
            }
        }
        if (chosen >= 0) {
            nvme_sim_op_t *op = &sim->pending[chosen];
            nvme_queue_t *q = sim_find_queue(sim, op->qid);
            if (!q) {
                op->used = false;
                progress = true;
                continue;
            }
            nvme_queue_result_t pr =
                nvme_queue_device_complete(q, op->cid, op->result, op->sct, op->sc);
            if (pr == NVME_QUEUE_OK) {
                op->used = false;
                progress = true;
            } else if (pr == NVME_QUEUE_ERR_FULL) {
                op->post_blocked = true;
            } else {
                op->used = false;
                progress = true;
            }
        }
        if (!progress) {
            break;
        }
    }
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_sim_advance(nvme_sim_controller_t *sim, uint64_t delta_ns)
{
    if (!sim) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (sim->removed) {
        return NVME_QUEUE_ERR_DEVICE_REMOVED;
    }
    if (sim->now_ns > UINT64_MAX - delta_ns) {
        sim->now_ns = UINT64_MAX;
    } else {
        sim->now_ns += delta_ns;
    }
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_sim_set_default_delay(nvme_sim_controller_t *sim,
                                               uint64_t delay_ns)
{
    if (!sim) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    sim->default_delay_ns = delay_ns;
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_sim_set_next_delay(nvme_sim_controller_t *sim,
                                            uint64_t delay_ns)
{
    if (!sim) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    sim->next_delay_ns = delay_ns;
    sim->has_next_delay = true;
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_sim_set_backend_failure(nvme_sim_controller_t *sim,
                                                 bool enabled, uint8_t sct,
                                                 uint8_t sc)
{
    if (!sim) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    sim->backend_failure = enabled;
    sim->backend_failure_sct = sct;
    sim->backend_failure_sc = sc;
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_sim_inject_failures(nvme_sim_controller_t *sim,
                                             uint32_t count, uint8_t sct,
                                             uint8_t sc)
{
    if (!sim) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    sim->injected_failures_remaining = count;
    sim->injected_failure_sct = sct;
    sim->injected_failure_sc = sc;
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_sim_inject_cqe(nvme_sim_controller_t *sim, uint32_t qid,
                                        const nvme_completion_t *cqe)
{
    if (!sim || !cqe) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (sim->removed) {
        return NVME_QUEUE_ERR_DEVICE_REMOVED;
    }
    nvme_queue_t *q = sim_find_queue(sim, qid);
    if (!q) {
        return NVME_QUEUE_ERR_NOT_FOUND;
    }
    return nvme_queue_device_post_cq(q, cqe);
}

nvme_queue_result_t nvme_sim_inject_invalid_completion(nvme_sim_controller_t *sim,
                                                       uint32_t qid,
                                                       uint16_t cid,
                                                       uint8_t sct, uint8_t sc)
{
    nvme_queue_t *q = NULL;
    if (sim) {
        q = sim_find_queue(sim, qid);
    }
    nvme_completion_t cqe;
    sim_zero(&cqe, sizeof(cqe));
    cqe.sq_id = (uint16_t)qid;
    cqe.sq_head = q ? q->sq_head : 0U;
    cqe.command_id = cid;
    cqe.status_field = nvme_status_make(sct, sc, false);
    return nvme_sim_inject_cqe(sim, qid, &cqe);
}

nvme_queue_result_t nvme_sim_reset(nvme_sim_controller_t *sim)
{
    if (!sim) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (sim->removed) {
        return NVME_QUEUE_ERR_DEVICE_REMOVED;
    }
    sim->resetting = true;
    sim->ready = false;
    uint32_t i;
    for (i = 0U; i < NVME_SIM_MAX_PENDING; ++i) {
        sim->pending[i].used = false;
        sim->pending[i].post_blocked = false;
    }
    for (i = 0U; i < sim->cfg.max_queues && i < NVME_SIM_MAX_QUEUES; ++i) {
        nvme_queue_t *q = sim->queues[i];
        if (!q) {
            continue;
        }
        (void)nvme_queue_quiesce(q);
        (void)nvme_queue_device_reset(q);
    }
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_sim_reset_complete(nvme_sim_controller_t *sim)
{
    if (!sim) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (sim->removed) {
        return NVME_QUEUE_ERR_DEVICE_REMOVED;
    }
    if (!sim->resetting) {
        return NVME_QUEUE_ERR_BAD_STATE;
    }
    uint32_t i;
    for (i = 0U; i < sim->cfg.max_queues && i < NVME_SIM_MAX_QUEUES; ++i) {
        nvme_queue_t *q = sim->queues[i];
        if (q && q->state == NVME_QUEUE_STATE_QUIESCED) {
            return NVME_QUEUE_ERR_BUSY;
        }
    }
    sim->resetting = false;
    sim->ready = true;
    return NVME_QUEUE_OK;
}

nvme_queue_result_t nvme_sim_remove(nvme_sim_controller_t *sim)
{
    if (!sim) {
        return NVME_QUEUE_ERR_INVALID_ARGUMENT;
    }
    if (sim->removed) {
        return NVME_QUEUE_ERR_DEVICE_REMOVED;
    }
    sim->removed = true;
    sim->ready = false;
    sim->resetting = false;
    uint32_t i;
    for (i = 0U; i < NVME_SIM_MAX_PENDING; ++i) {
        sim->pending[i].used = false;
        sim->pending[i].post_blocked = false;
    }
    for (i = 0U; i < sim->cfg.max_queues && i < NVME_SIM_MAX_QUEUES; ++i) {
        nvme_queue_t *q = sim->queues[i];
        if (!q) {
            continue;
        }
        if (q->state != NVME_QUEUE_STATE_REMOVED &&
            q->state != NVME_QUEUE_STATE_FREE) {
            (void)nvme_queue_remove(q);
        }
    }
    return NVME_QUEUE_OK;
}

uint32_t nvme_sim_pending_count(const nvme_sim_controller_t *sim)
{
    if (!sim) {
        return 0U;
    }
    uint32_t i;
    uint32_t count = 0U;
    for (i = 0U; i < NVME_SIM_MAX_PENDING; ++i) {
        if (sim->pending[i].used) {
            ++count;
        }
    }
    return count;
}

bool nvme_sim_is_ready(const nvme_sim_controller_t *sim)
{
    return sim && sim->ready && !sim->resetting && !sim->removed;
}
