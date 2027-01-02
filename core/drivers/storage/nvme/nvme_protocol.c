/* SPDX-License-Identifier: MIT */
#include "nvme_protocol.h"

uint16_t nvme_le16_get(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

uint32_t nvme_le32_get(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

uint64_t nvme_le64_get(const uint8_t *p)
{
    return (uint64_t)nvme_le32_get(p) |
           ((uint64_t)nvme_le32_get(p + 4) << 32);
}

void nvme_le16_put(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

void nvme_le32_put(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

void nvme_le64_put(uint8_t *p, uint64_t v)
{
    nvme_le32_put(p, (uint32_t)(v & 0xFFFFFFFFULL));
    nvme_le32_put(p + 4, (uint32_t)((v >> 32) & 0xFFFFFFFFULL));
}

uint16_t nvme_status_make(uint8_t sct, uint8_t sc, bool dnr)
{
    uint16_t v = 0U;
    v |= (uint16_t)(((uint16_t)(sct & 0x7U)) << 9);
    v |= (uint16_t)(((uint16_t)(sc & 0xFFU)) << 1);
    if (dnr) {
        v |= (uint16_t)0x8000U;
    }
    return v;
}

uint8_t nvme_cqe_phase(const nvme_completion_t *cqe)
{
    return (uint8_t)(cqe->status_field & 1U);
}

uint8_t nvme_cqe_status_code(const nvme_completion_t *cqe)
{
    return (uint8_t)((cqe->status_field >> 1) & 0xFFU);
}

uint8_t nvme_cqe_status_type(const nvme_completion_t *cqe)
{
    return (uint8_t)((cqe->status_field >> 9) & 0x7U);
}

bool nvme_cqe_dnr(const nvme_completion_t *cqe)
{
    return (cqe->status_field & 0x8000U) != 0U;
}

uint16_t nvme_cqe_with_phase(const nvme_completion_t *cqe, uint8_t phase)
{
    return (uint16_t)((cqe->status_field & (uint16_t)0xFFFEU) |
                      (uint16_t)(phase & 1U));
}

void nvme_cmd_encode(const nvme_command_t *cmd, uint8_t out[NVME_SQE_SIZE])
{
    if (!cmd || !out) {
        return;
    }
    uint32_t i;
    for (i = 0U; i < NVME_SQE_SIZE; ++i) {
        out[i] = 0U;
    }
    out[0] = cmd->opcode;
    out[1] = cmd->flags;
    nvme_le16_put(out + 2, cmd->command_id);
    nvme_le32_put(out + 4, cmd->nsid);
    nvme_le32_put(out + 8, cmd->cdw2);
    nvme_le32_put(out + 12, cmd->cdw3);
    nvme_le64_put(out + 16, cmd->metadata_ptr);
    nvme_le64_put(out + 24, cmd->prp1);
    nvme_le64_put(out + 32, cmd->prp2);
    nvme_le32_put(out + 40, cmd->cdw10);
    nvme_le32_put(out + 44, cmd->cdw11);
    nvme_le32_put(out + 48, cmd->cdw12);
    nvme_le32_put(out + 52, cmd->cdw13);
    nvme_le32_put(out + 56, cmd->cdw14);
    nvme_le32_put(out + 60, cmd->cdw15);
}

void nvme_cmd_decode(const uint8_t in[NVME_SQE_SIZE], nvme_command_t *cmd)
{
    if (!in || !cmd) {
        return;
    }
    cmd->opcode = in[0];
    cmd->flags = in[1];
    cmd->command_id = nvme_le16_get(in + 2);
    cmd->nsid = nvme_le32_get(in + 4);
    cmd->cdw2 = nvme_le32_get(in + 8);
    cmd->cdw3 = nvme_le32_get(in + 12);
    cmd->metadata_ptr = nvme_le64_get(in + 16);
    cmd->prp1 = nvme_le64_get(in + 24);
    cmd->prp2 = nvme_le64_get(in + 32);
    cmd->cdw10 = nvme_le32_get(in + 40);
    cmd->cdw11 = nvme_le32_get(in + 44);
    cmd->cdw12 = nvme_le32_get(in + 48);
    cmd->cdw13 = nvme_le32_get(in + 52);
    cmd->cdw14 = nvme_le32_get(in + 56);
    cmd->cdw15 = nvme_le32_get(in + 60);
}

void nvme_cqe_encode(const nvme_completion_t *cqe, uint8_t out[NVME_CQE_SIZE])
{
    if (!cqe || !out) {
        return;
    }
    uint32_t i;
    for (i = 0U; i < NVME_CQE_SIZE; ++i) {
        out[i] = 0U;
    }
    nvme_le32_put(out + 0, cqe->result);
    nvme_le16_put(out + 8, cqe->sq_head);
    nvme_le16_put(out + 10, cqe->sq_id);
    nvme_le16_put(out + 12, cqe->command_id);
    nvme_le16_put(out + 14, cqe->status_field);
}

void nvme_cqe_decode(const uint8_t in[NVME_CQE_SIZE], nvme_completion_t *cqe)
{
    if (!in || !cqe) {
        return;
    }
    cqe->result = nvme_le32_get(in + 0);
    cqe->sq_head = nvme_le16_get(in + 8);
    cqe->sq_id = nvme_le16_get(in + 10);
    cqe->command_id = nvme_le16_get(in + 12);
    cqe->status_field = nvme_le16_get(in + 14);
}

static nvme_codec_status_t zero_command(uint16_t cid, uint8_t opcode,
                                        nvme_command_t *out)
{
    if (!out) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    out->opcode = opcode;
    out->flags = 0U;
    out->command_id = cid;
    out->nsid = 0U;
    out->cdw2 = 0U;
    out->cdw3 = 0U;
    out->metadata_ptr = 0U;
    out->prp1 = 0U;
    out->prp2 = 0U;
    out->cdw10 = 0U;
    out->cdw11 = 0U;
    out->cdw12 = 0U;
    out->cdw13 = 0U;
    out->cdw14 = 0U;
    out->cdw15 = 0U;
    return NVME_CODEC_OK;
}

nvme_codec_status_t nvme_cmd_identify(uint16_t cid, uint32_t nsid, uint8_t cns,
                                      uint64_t prp1, uint64_t prp2,
                                      nvme_command_t *out)
{
    nvme_codec_status_t st = zero_command(cid, NVME_OP_ADMIN_IDENTIFY, out);
    if (st != NVME_CODEC_OK) {
        return st;
    }
    if (cns == NVME_CNS_CONTROLLER) {
        if (nsid != 0U) {
            return NVME_CODEC_INVALID_ARGUMENT;
        }
    } else if (cns == NVME_CNS_NAMESPACE) {
        if (nsid == 0U || nsid == 0xFFFFFFFFU) {
            return NVME_CODEC_INVALID_ARGUMENT;
        }
    } else if (cns == NVME_CNS_ACTIVE_NS_LIST) {
        if (nsid != 0U) {
            return NVME_CODEC_INVALID_ARGUMENT;
        }
    } else {
        return NVME_CODEC_UNSUPPORTED;
    }
    if (prp1 == 0U) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    out->nsid = nsid;
    out->prp1 = prp1;
    out->prp2 = prp2;
    out->cdw10 = (uint32_t)cns;
    return NVME_CODEC_OK;
}

nvme_codec_status_t nvme_cmd_create_cq(uint16_t cid, uint16_t qid, uint16_t qsize,
                                       uint16_t irq_vector, bool pci_contiguous,
                                       bool irq_enable, nvme_command_t *out)
{
    nvme_codec_status_t st = zero_command(cid, NVME_OP_ADMIN_CREATE_CQ, out);
    if (st != NVME_CODEC_OK) {
        return st;
    }
    if (qid == 0U || qsize == 0U) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    out->prp1 = 0U;
    out->cdw10 = (uint32_t)qid | ((uint32_t)qsize << 16);
    out->cdw11 = (pci_contiguous ? 1U : 0U) |
                 (irq_enable ? 2U : 0U) |
                 ((uint32_t)irq_vector << 16);
    return NVME_CODEC_OK;
}

nvme_codec_status_t nvme_cmd_delete_cq(uint16_t cid, uint16_t qid,
                                       nvme_command_t *out)
{
    nvme_codec_status_t st = zero_command(cid, NVME_OP_ADMIN_DELETE_CQ, out);
    if (st != NVME_CODEC_OK) {
        return st;
    }
    if (qid == 0U) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    out->cdw10 = (uint32_t)qid;
    return NVME_CODEC_OK;
}

nvme_codec_status_t nvme_cmd_create_sq(uint16_t cid, uint16_t qid, uint16_t qsize,
                                       uint16_t cqid, uint8_t priority,
                                       bool pci_contiguous, nvme_command_t *out)
{
    nvme_codec_status_t st = zero_command(cid, NVME_OP_ADMIN_CREATE_SQ, out);
    if (st != NVME_CODEC_OK) {
        return st;
    }
    if (qid == 0U || qsize == 0U || cqid == 0U || priority > 3U) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    out->cdw10 = (uint32_t)qid | ((uint32_t)qsize << 16);
    out->cdw11 = (pci_contiguous ? 1U : 0U) |
                 (((uint32_t)priority & 0x3U) << 1) |
                 ((uint32_t)cqid << 16);
    return NVME_CODEC_OK;
}

nvme_codec_status_t nvme_cmd_delete_sq(uint16_t cid, uint16_t qid,
                                       nvme_command_t *out)
{
    nvme_codec_status_t st = zero_command(cid, NVME_OP_ADMIN_DELETE_SQ, out);
    if (st != NVME_CODEC_OK) {
        return st;
    }
    if (qid == 0U) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    out->cdw10 = (uint32_t)qid;
    return NVME_CODEC_OK;
}

static nvme_codec_status_t nvm_rw(uint16_t cid, uint8_t opcode, uint32_t nsid,
                                  uint64_t slba, uint32_t nlb, uint64_t prp1,
                                  uint64_t prp2, nvme_command_t *out)
{
    nvme_codec_status_t st = zero_command(cid, opcode, out);
    if (st != NVME_CODEC_OK) {
        return st;
    }
    if (nsid == 0U || nsid == 0xFFFFFFFFU || nlb == 0U ||
        nlb > NVME_MAX_TRANSFER_BLOCKS) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    out->nsid = nsid;
    out->prp1 = prp1;
    out->prp2 = prp2;
    out->cdw10 = (uint32_t)(slba & 0xFFFFFFFFULL);
    out->cdw11 = (uint32_t)((slba >> 32) & 0xFFFFFFFFULL);
    out->cdw12 = (uint32_t)((nlb - 1U) & 0xFFFFU);
    return NVME_CODEC_OK;
}

nvme_codec_status_t nvme_cmd_nvm_read(uint16_t cid, uint32_t nsid, uint64_t slba,
                                      uint32_t nlb, uint64_t prp1, uint64_t prp2,
                                      nvme_command_t *out)
{
    return nvm_rw(cid, NVME_OP_NVM_READ, nsid, slba, nlb, prp1, prp2, out);
}

nvme_codec_status_t nvme_cmd_nvm_write(uint16_t cid, uint32_t nsid, uint64_t slba,
                                       uint32_t nlb, uint64_t prp1, uint64_t prp2,
                                       nvme_command_t *out)
{
    return nvm_rw(cid, NVME_OP_NVM_WRITE, nsid, slba, nlb, prp1, prp2, out);
}

nvme_codec_status_t nvme_cmd_flush(uint16_t cid, uint32_t nsid,
                                   nvme_command_t *out)
{
    nvme_codec_status_t st = zero_command(cid, NVME_OP_NVM_FLUSH, out);
    if (st != NVME_CODEC_OK) {
        return st;
    }
    if (nsid == 0U) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    out->nsid = nsid;
    return NVME_CODEC_OK;
}

static bool is_power_of_two(uint32_t v)
{
    return v != 0U && (v & (v - 1U)) == 0U;
}

nvme_codec_status_t nvme_prp_validate(uint64_t prp1, uint64_t prp2,
                                      uint32_t length, uint32_t page_size)
{
    if (!is_power_of_two(page_size) ||
        page_size < NVME_DMA_PAGE_MIN || page_size > NVME_DMA_PAGE_MAX) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    if (prp1 == 0U || length == 0U) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    uint64_t offset = prp1 & (uint64_t)(page_size - 1U);
    uint64_t first = (uint64_t)page_size - offset;
    if ((uint64_t)length <= first) {
        return NVME_CODEC_OK;
    }
    uint64_t remaining = (uint64_t)length - first;
    if (remaining > (uint64_t)page_size) {
        return NVME_CODEC_OUT_OF_RANGE;
    }
    if (prp2 == 0U) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    if ((prp2 & (uint64_t)(page_size - 1U)) != 0U) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    return NVME_CODEC_OK;
}

nvme_codec_status_t nvme_data_descriptor_init(nvme_data_descriptor_t *desc,
                                              void *cpu_buffer, uint64_t prp1,
                                              uint64_t prp2, uint32_t length,
                                              uint32_t page_size)
{
    if (!desc || !cpu_buffer) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    nvme_codec_status_t st = nvme_prp_validate(prp1, prp2, length, page_size);
    if (st != NVME_CODEC_OK) {
        return st;
    }
    desc->cpu_buffer = cpu_buffer;
    desc->length = length;
    desc->prp1 = prp1;
    desc->prp2 = prp2;
    desc->mapped = true;
    return NVME_CODEC_OK;
}

nvme_codec_status_t nvme_cmd_apply_descriptor(nvme_command_t *cmd,
                                              const nvme_data_descriptor_t *desc)
{
    if (!cmd || !desc || !desc->mapped || desc->length == 0U) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    cmd->prp1 = desc->prp1;
    cmd->prp2 = desc->prp2;
    return NVME_CODEC_OK;
}

static bool is_supported_admin_opcode(uint8_t opcode, uint32_t *required_cap)
{
    switch (opcode) {
        case NVME_OP_ADMIN_IDENTIFY:
            *required_cap = NVME_CMD_CAP_IDENTIFY_CTRL |
                            NVME_CMD_CAP_IDENTIFY_NS |
                            NVME_CMD_CAP_IDENTIFY_NS_LIST;
            return true;
        case NVME_OP_ADMIN_CREATE_SQ:
            *required_cap = NVME_CMD_CAP_CREATE_SQ;
            return true;
        case NVME_OP_ADMIN_DELETE_SQ:
            *required_cap = NVME_CMD_CAP_DELETE_SQ;
            return true;
        case NVME_OP_ADMIN_CREATE_CQ:
            *required_cap = NVME_CMD_CAP_CREATE_CQ;
            return true;
        case NVME_OP_ADMIN_DELETE_CQ:
            *required_cap = NVME_CMD_CAP_DELETE_CQ;
            return true;
        default:
            return false;
    }
}

static bool is_supported_nvm_opcode(uint8_t opcode, uint32_t *required_cap)
{
    switch (opcode) {
        case NVME_OP_NVM_READ:
            *required_cap = NVME_CMD_CAP_NVM_READ;
            return true;
        case NVME_OP_NVM_WRITE:
            *required_cap = NVME_CMD_CAP_NVM_WRITE;
            return true;
        case NVME_OP_NVM_FLUSH:
            *required_cap = NVME_CMD_CAP_NVM_FLUSH;
            return true;
        default:
            return false;
    }
}

static bool infer_admin_context(const nvme_command_t *cmd)
{
    switch (cmd->opcode) {
        case NVME_OP_ADMIN_IDENTIFY:
        case NVME_OP_ADMIN_CREATE_CQ:
        case NVME_OP_ADMIN_DELETE_CQ:
            return true;
        case NVME_OP_NVM_READ:
            return false;
        case NVME_OP_NVM_FLUSH:
        case NVME_OP_NVM_WRITE:
            /* Shared opcodes: admin requests use NSID 0. */
            return cmd->nsid == 0U;
        default:
            return cmd->nsid == 0U;
    }
}

nvme_codec_status_t nvme_cmd_validate_basic_ctx(const nvme_command_t *cmd,
                                                bool admin_queue)
{
    if (!cmd) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    /* FUSE[1:0] and reserved flag bits[5:2] are not supported. PSDT[7:6] must
     * select PRP (0); SGL is handled by a later integration layer. */
    if (cmd->flags != 0U) {
        return NVME_CODEC_UNSUPPORTED;
    }
    if (cmd->metadata_ptr != 0U) {
        return NVME_CODEC_UNSUPPORTED;
    }

    if (admin_queue) {
        switch (cmd->opcode) {
            case NVME_OP_ADMIN_IDENTIFY: {
                uint8_t cns = (uint8_t)(cmd->cdw10 & 0xFFU);
                if ((cmd->cdw10 & 0xFFFFFF00U) != 0U) {
                    return NVME_CODEC_INVALID_ARGUMENT;
                }
                if (cmd->cdw2 != 0U || cmd->cdw3 != 0U ||
                    cmd->cdw11 != 0U || cmd->cdw12 != 0U ||
                    cmd->cdw13 != 0U || cmd->cdw14 != 0U || cmd->cdw15 != 0U) {
                    return NVME_CODEC_INVALID_ARGUMENT;
                }
                if (cns == NVME_CNS_CONTROLLER) {
                    if (cmd->nsid != 0U) return NVME_CODEC_INVALID_ARGUMENT;
                } else if (cns == NVME_CNS_NAMESPACE) {
                    if (cmd->nsid == 0U || cmd->nsid == 0xFFFFFFFFU) {
                        return NVME_CODEC_INVALID_ARGUMENT;
                    }
                } else if (cns == NVME_CNS_ACTIVE_NS_LIST) {
                    if (cmd->nsid != 0U) return NVME_CODEC_INVALID_ARGUMENT;
                } else {
                    return NVME_CODEC_UNSUPPORTED;
                }
                if (cmd->prp1 == 0U) return NVME_CODEC_INVALID_ARGUMENT;
                return NVME_CODEC_OK;
            }
            case NVME_OP_ADMIN_CREATE_CQ: {
                uint16_t qid = (uint16_t)(cmd->cdw10 & 0xFFFFU);
                uint16_t qsize = (uint16_t)((cmd->cdw10 >> 16) & 0xFFFFU);
                if (qid == 0U || qsize == 0U) return NVME_CODEC_INVALID_ARGUMENT;
                if (cmd->nsid != 0U || cmd->cdw2 != 0U || cmd->cdw3 != 0U ||
                    cmd->cdw12 != 0U || cmd->cdw13 != 0U ||
                    cmd->cdw14 != 0U || cmd->cdw15 != 0U) {
                    return NVME_CODEC_INVALID_ARGUMENT;
                }
                if ((cmd->cdw11 & 0xFFFCU) != 0U) {
                    return NVME_CODEC_INVALID_ARGUMENT;
                }
                return NVME_CODEC_OK;
            }
            case NVME_OP_ADMIN_DELETE_CQ:
            case NVME_OP_ADMIN_DELETE_SQ: {
                if ((uint16_t)(cmd->cdw10 & 0xFFFFU) == 0U ||
                    (cmd->cdw10 & 0xFFFF0000U) != 0U) {
                    return NVME_CODEC_INVALID_ARGUMENT;
                }
                if (cmd->nsid != 0U || cmd->cdw2 != 0U || cmd->cdw3 != 0U ||
                    cmd->cdw11 != 0U || cmd->cdw12 != 0U ||
                    cmd->cdw13 != 0U || cmd->cdw14 != 0U || cmd->cdw15 != 0U) {
                    return NVME_CODEC_INVALID_ARGUMENT;
                }
                return NVME_CODEC_OK;
            }
            case NVME_OP_ADMIN_CREATE_SQ: {
                uint16_t qid = (uint16_t)(cmd->cdw10 & 0xFFFFU);
                uint16_t qsize = (uint16_t)((cmd->cdw10 >> 16) & 0xFFFFU);
                uint8_t priority = (uint8_t)((cmd->cdw11 >> 1) & 0x3U);
                uint16_t cqid = (uint16_t)((cmd->cdw11 >> 16) & 0xFFFFU);
                if (qid == 0U || qsize == 0U || cqid == 0U || priority > 3U) {
                    return NVME_CODEC_INVALID_ARGUMENT;
                }
                if ((cmd->cdw11 & 0xFFF8U) != 0U) {
                    return NVME_CODEC_INVALID_ARGUMENT;
                }
                if (cmd->nsid != 0U || cmd->cdw2 != 0U || cmd->cdw3 != 0U ||
                    cmd->cdw12 != 0U || cmd->cdw13 != 0U ||
                    cmd->cdw14 != 0U || cmd->cdw15 != 0U) {
                    return NVME_CODEC_INVALID_ARGUMENT;
                }
                return NVME_CODEC_OK;
            }
            default:
                return NVME_CODEC_UNSUPPORTED;
        }
    }

    switch (cmd->opcode) {
        case NVME_OP_NVM_READ:
        case NVME_OP_NVM_WRITE: {
            if (cmd->nsid == 0U || cmd->nsid == 0xFFFFFFFFU) {
                return NVME_CODEC_INVALID_ARGUMENT;
            }
            if ((cmd->cdw12 & 0xFFFF0000U) != 0U ||
                cmd->cdw2 != 0U || cmd->cdw3 != 0U ||
                cmd->cdw13 != 0U || cmd->cdw14 != 0U || cmd->cdw15 != 0U) {
                return NVME_CODEC_INVALID_ARGUMENT;
            }
            if (cmd->prp1 == 0U) {
                return NVME_CODEC_INVALID_ARGUMENT;
            }
            return NVME_CODEC_OK;
        }
        case NVME_OP_NVM_FLUSH:
            if (cmd->nsid == 0U) return NVME_CODEC_INVALID_ARGUMENT;
            if (cmd->cdw2 != 0U || cmd->cdw3 != 0U ||
                cmd->cdw10 != 0U || cmd->cdw11 != 0U ||
                cmd->cdw12 != 0U || cmd->cdw13 != 0U ||
                cmd->cdw14 != 0U || cmd->cdw15 != 0U) {
                return NVME_CODEC_INVALID_ARGUMENT;
            }
            return NVME_CODEC_OK;
        default:
            return NVME_CODEC_UNSUPPORTED;
    }
}

nvme_codec_status_t nvme_cmd_validate_basic(const nvme_command_t *cmd)
{
    if (!cmd) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    return nvme_cmd_validate_basic_ctx(cmd, infer_admin_context(cmd));
}

nvme_codec_status_t nvme_cmd_validate_ctx(const nvme_command_t *cmd,
                                          const nvme_cmd_caps_t *caps,
                                          uint32_t page_size,
                                          bool admin_queue)
{
    nvme_codec_status_t st = nvme_cmd_validate_basic_ctx(cmd, admin_queue);
    if (st != NVME_CODEC_OK) {
        return st;
    }
    uint32_t cap = 0U;
    if (admin_queue) {
        if (!is_supported_admin_opcode(cmd->opcode, &cap)) {
            return NVME_CODEC_UNSUPPORTED;
        }
    } else {
        if (!is_supported_nvm_opcode(cmd->opcode, &cap)) {
            return NVME_CODEC_UNSUPPORTED;
        }
    }
    if (caps) {
        if (admin_queue && cmd->opcode == NVME_OP_ADMIN_IDENTIFY) {
            uint8_t cns = (uint8_t)(cmd->cdw10 & 0xFFU);
            uint32_t bit = (cns == NVME_CNS_CONTROLLER)
                               ? NVME_CMD_CAP_IDENTIFY_CTRL
                               : ((cns == NVME_CNS_NAMESPACE)
                                      ? NVME_CMD_CAP_IDENTIFY_NS
                                      : NVME_CMD_CAP_IDENTIFY_NS_LIST);
            if ((caps->supported_commands & bit) == 0U) {
                return NVME_CODEC_UNSUPPORTED;
            }
        } else if ((caps->supported_commands & cap) == 0U) {
            return NVME_CODEC_UNSUPPORTED;
        }
        if (admin_queue &&
            (cmd->opcode == NVME_OP_ADMIN_CREATE_SQ ||
             cmd->opcode == NVME_OP_ADMIN_CREATE_CQ)) {
            uint32_t depth = (uint32_t)((cmd->cdw10 >> 16) & 0xFFFFU) + 1U;
            if (caps->max_queue_depth != 0U && depth > caps->max_queue_depth) {
                return NVME_CODEC_OUT_OF_RANGE;
            }
        }
    }

    uint32_t psize = page_size;
    if (psize == 0U && caps != NULL) {
        psize = caps->min_page_size;
    }

    if (admin_queue && cmd->opcode == NVME_OP_ADMIN_IDENTIFY) {
        st = nvme_prp_validate(cmd->prp1, cmd->prp2, NVME_IDENTIFY_SIZE, psize);
        if (st != NVME_CODEC_OK) {
            return st;
        }
    } else if (!admin_queue &&
               (cmd->opcode == NVME_OP_NVM_READ ||
                cmd->opcode == NVME_OP_NVM_WRITE)) {
        uint32_t nlb = (uint32_t)(cmd->cdw12 & 0xFFFFU) + 1U;
        if (cmd->prp1 == 0U) {
            return NVME_CODEC_INVALID_ARGUMENT;
        }
        if (cmd->prp2 != 0U) {
            if (psize == 0U || !is_power_of_two(psize) ||
                (cmd->prp2 & (uint64_t)(psize - 1U)) != 0U) {
                return NVME_CODEC_INVALID_ARGUMENT;
            }
        }
        if (caps && caps->max_transfer_bytes != 0U) {
            /* NLB is at least one block; the small block size bound is 512. */
            uint64_t min_bytes = (uint64_t)nlb * 512ULL;
            if (min_bytes > (uint64_t)caps->max_transfer_bytes) {
                return NVME_CODEC_OUT_OF_RANGE;
            }
        }
    }
    return NVME_CODEC_OK;
}

nvme_codec_status_t nvme_cmd_validate(const nvme_command_t *cmd,
                                      const nvme_cmd_caps_t *caps,
                                      uint32_t page_size)
{
    if (!cmd) {
        return NVME_CODEC_INVALID_ARGUMENT;
    }
    return nvme_cmd_validate_ctx(cmd, caps, page_size, infer_admin_context(cmd));
}
