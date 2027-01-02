/* SPDX-License-Identifier: MIT */
#ifndef BHARATOS_NVME_PROTOCOL_H
#define BHARATOS_NVME_PROTOCOL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Portable NVMe command/completion codecs.
 *
 * This header contains wire-format definitions and pure functions only. It has
 * no dependency on MMIO, PCI, DMA mapping, interrupts, or a host C library.
 * Device-visible addresses (PRP1/PRP2 and completion queue addresses) are
 * 64-bit DMA addresses. CPU pointers stay in caller-owned descriptors and are
 * never written into a submission queue entry by this layer.
 */

#define NVME_SQE_SIZE            64U
#define NVME_CQE_SIZE            16U
#define NVME_IDENTIFY_SIZE       4096U
#define NVME_MAX_LBA_FORMATS     64U
#define NVME_MAX_QUEUE_DEPTH     65535U /* 16-bit CID space, 1..depth */
#define NVME_MAX_TRANSFER_BLOCKS 65536U /* NLB is 0-based 16-bit */
#define NVME_DMA_PAGE_MIN        4096U
#define NVME_DMA_PAGE_MAX        65536U

/* Admin command opcodes (NVMe command set, Admin Queue). */
#define NVME_OP_ADMIN_DELETE_SQ  0x00U
#define NVME_OP_ADMIN_CREATE_SQ  0x01U
#define NVME_OP_ADMIN_DELETE_CQ  0x04U
#define NVME_OP_ADMIN_CREATE_CQ  0x05U
#define NVME_OP_ADMIN_IDENTIFY   0x06U

/* NVM command opcodes (I/O Queue). */
#define NVME_OP_NVM_FLUSH        0x00U
#define NVME_OP_NVM_WRITE        0x01U
#define NVME_OP_NVM_READ         0x02U

/* Identify CNS values. */
#define NVME_CNS_NAMESPACE       0x00U
#define NVME_CNS_CONTROLLER      0x01U
#define NVME_CNS_ACTIVE_NS_LIST  0x02U

/* Generic command status codes. */
#define NVME_SC_SUCCESS                  0x00U
#define NVME_SC_INVALID_OPCODE           0x01U
#define NVME_SC_INVALID_FIELD            0x02U
#define NVME_SC_COMMAND_ID_CONFLICT      0x03U
#define NVME_SC_DATA_TRANSFER_ERROR      0x04U
#define NVME_SC_POWER_LOSS_NOTIFICATION  0x05U
#define NVME_SC_INTERNAL_ERROR           0x06U
#define NVME_SC_ABORTED_BY_REQUEST       0x07U
#define NVME_SC_ABORTED_QUEUE_DELETION   0x08U
#define NVME_SC_INVALID_NAMESPACE        0x0BU
#define NVME_SC_ABORTED_DUE_TO_RESET     0x0CU

/* NVM command set specific status codes. */
#define NVME_SC_LBA_OUT_OF_RANGE         0x80U
#define NVME_SC_CAPACITY_EXCEEDED        0x81U
#define NVME_SC_NAMESPACE_NOT_READY      0x82U
#define NVME_SC_RESERVATION_CONFLICT     0x83U
#define NVME_SC_FORMAT_IN_PROGRESS       0x84U
#define NVME_SC_WRITE_PROTECTED          0x85U

/* Completion status code types. */
#define NVME_SCT_GENERIC                 0x0U
#define NVME_SCT_COMMAND_SPECIFIC        0x1U
#define NVME_SCT_MEDIA_ERROR             0x2U
#define NVME_SCT_PATH_RELATED            0x3U

/* Identify Controller offsets (NVMe 1.4+ Identify Controller, 4096 bytes). */
#define NVME_ID_CTRL_VID                 0U
#define NVME_ID_CTRL_SSVID               2U
#define NVME_ID_CTRL_SN                  4U
#define NVME_ID_CTRL_SN_LEN              20U
#define NVME_ID_CTRL_MN                  24U
#define NVME_ID_CTRL_MN_LEN              40U
#define NVME_ID_CTRL_FR                  64U
#define NVME_ID_CTRL_FR_LEN              8U
#define NVME_ID_CTRL_MDTS                77U
#define NVME_ID_CTRL_CNTLID              78U
#define NVME_ID_CTRL_VER                 80U
#define NVME_ID_CTRL_SQES                512U
#define NVME_ID_CTRL_CQES                513U
#define NVME_ID_CTRL_MAXCMD              514U
#define NVME_ID_CTRL_NN                  516U
#define NVME_ID_CTRL_ONCS                520U
#define NVME_ID_CTRL_FUSES               522U
#define NVME_ID_CTRL_FNA                 524U
#define NVME_ID_CTRL_VWC                 525U

/* Identify Namespace offsets (NVMe 1.4+ Identify Namespace, 4096 bytes). */
#define NVME_ID_NS_NSZE                  0U
#define NVME_ID_NS_NCAP                  8U
#define NVME_ID_NS_NUSE                  16U
#define NVME_ID_NS_NSFEAT                24U
#define NVME_ID_NS_NLBAF                 25U
#define NVME_ID_NS_FLBAS                 26U
#define NVME_ID_NS_MC                    27U
#define NVME_ID_NS_DPC                   28U
#define NVME_ID_NS_DPS                   29U
#define NVME_ID_NS_NMIC                  30U
#define NVME_ID_NS_RESCAP                31U
#define NVME_ID_NS_FPI                   32U
#define NVME_ID_NS_DLFEAT                33U
#define NVME_ID_NS_LBAF                  128U

/* Identify Controller capability bits. */
#define NVME_ONCS_COMPARE                (1U << 0)
#define NVME_ONCS_WRITE_UNCORRECTABLE    (1U << 1)
#define NVME_ONCS_DATASET_MANAGEMENT     (1U << 2)
#define NVME_ONCS_WRITE_ZEROES           (1U << 3)
#define NVME_ONCS_SAVE_SELECT_FEATURES   (1U << 4)
#define NVME_ONCS_RESERVATIONS           (1U << 5)
#define NVME_ONCS_TIMESTAMP              (1U << 6)

/* Command capability mask used by nvme_cmd_validate(). */
#define NVME_CMD_CAP_IDENTIFY_CTRL       (1U << 0)
#define NVME_CMD_CAP_IDENTIFY_NS         (1U << 1)
#define NVME_CMD_CAP_IDENTIFY_NS_LIST    (1U << 2)
#define NVME_CMD_CAP_CREATE_SQ           (1U << 3)
#define NVME_CMD_CAP_DELETE_SQ           (1U << 4)
#define NVME_CMD_CAP_CREATE_CQ           (1U << 5)
#define NVME_CMD_CAP_DELETE_CQ           (1U << 6)
#define NVME_CMD_CAP_NVM_READ            (1U << 7)
#define NVME_CMD_CAP_NVM_WRITE           (1U << 8)
#define NVME_CMD_CAP_NVM_FLUSH           (1U << 9)

#define NVME_CMD_CAP_ALL_ADMIN \
    (NVME_CMD_CAP_IDENTIFY_CTRL | NVME_CMD_CAP_IDENTIFY_NS | \
     NVME_CMD_CAP_IDENTIFY_NS_LIST | NVME_CMD_CAP_CREATE_SQ | \
     NVME_CMD_CAP_DELETE_SQ | NVME_CMD_CAP_CREATE_CQ | \
     NVME_CMD_CAP_DELETE_CQ)

#define NVME_CMD_CAP_ALL_NVM \
    (NVME_CMD_CAP_NVM_READ | NVME_CMD_CAP_NVM_WRITE | NVME_CMD_CAP_NVM_FLUSH)

typedef enum nvme_codec_status {
    NVME_CODEC_OK = 0,
    NVME_CODEC_INVALID_ARGUMENT,
    NVME_CODEC_UNSUPPORTED,
    NVME_CODEC_OUT_OF_RANGE,
    NVME_CODEC_OVERFLOW
} nvme_codec_status_t;

/* Decoded 64-byte Submission Queue Entry. */
typedef struct nvme_command {
    uint8_t opcode;
    uint8_t flags;          /* FUSE[1:0], reserved[5:2], PSDT[7:6] */
    uint16_t command_id;
    uint32_t nsid;
    uint32_t cdw2;
    uint32_t cdw3;
    uint64_t metadata_ptr;
    uint64_t prp1;          /* device-visible DMA address */
    uint64_t prp2;          /* device-visible DMA address */
    uint32_t cdw10;
    uint32_t cdw11;
    uint32_t cdw12;
    uint32_t cdw13;
    uint32_t cdw14;
    uint32_t cdw15;
} nvme_command_t;

/* Decoded 16-byte Completion Queue Entry. */
typedef struct nvme_completion {
    uint32_t result;
    uint16_t sq_head;
    uint16_t sq_id;
    uint16_t command_id;
    uint16_t status_field;  /* bit0 phase, [8:1] SC, [11:9] SCT, bit15 DNR */
} nvme_completion_t;

/*
 * Portable command validation capability description. A zero max_transfer_bytes
 * means "no controller-defined limit"; min_page_size is the DMA memory page
 * size used for PRP boundary checks.
 */
typedef struct nvme_cmd_caps {
    uint32_t supported_commands;
    uint32_t max_transfer_bytes;
    uint32_t min_page_size;
    uint32_t max_queue_depth;
} nvme_cmd_caps_t;

/*
 * Host-side data descriptor. The CPU buffer is kept here and is never placed in
 * a command. prp1/prp2 are device-visible DMA addresses supplied by the future
 * DMA mapping layer.
 */
typedef struct nvme_data_descriptor {
    void *cpu_buffer;
    uint32_t length;
    uint64_t prp1;
    uint64_t prp2;
    bool mapped;
} nvme_data_descriptor_t;

/* Little-endian wire helpers. */
uint16_t nvme_le16_get(const uint8_t *p);
uint32_t nvme_le32_get(const uint8_t *p);
uint64_t nvme_le64_get(const uint8_t *p);
void nvme_le16_put(uint8_t *p, uint16_t v);
void nvme_le32_put(uint8_t *p, uint32_t v);
void nvme_le64_put(uint8_t *p, uint64_t v);

/* Completion status helpers. */
uint16_t nvme_status_make(uint8_t sct, uint8_t sc, bool dnr);
uint8_t nvme_cqe_phase(const nvme_completion_t *cqe);
uint8_t nvme_cqe_status_code(const nvme_completion_t *cqe);
uint8_t nvme_cqe_status_type(const nvme_completion_t *cqe);
bool nvme_cqe_dnr(const nvme_completion_t *cqe);
uint16_t nvme_cqe_with_phase(const nvme_completion_t *cqe, uint8_t phase);

/* Submission/completion entry codecs. */
void nvme_cmd_encode(const nvme_command_t *cmd, uint8_t out[NVME_SQE_SIZE]);
void nvme_cmd_decode(const uint8_t in[NVME_SQE_SIZE], nvme_command_t *cmd);
void nvme_cqe_encode(const nvme_completion_t *cqe, uint8_t out[NVME_CQE_SIZE]);
void nvme_cqe_decode(const uint8_t in[NVME_CQE_SIZE], nvme_completion_t *cqe);

/* Command constructors. Return NVME_CODEC_OK or an argument/range error. */
nvme_codec_status_t nvme_cmd_identify(uint16_t cid, uint32_t nsid, uint8_t cns,
                                      uint64_t prp1, uint64_t prp2,
                                      nvme_command_t *out);
nvme_codec_status_t nvme_cmd_create_cq(uint16_t cid, uint16_t qid, uint16_t qsize,
                                       uint16_t irq_vector, bool pci_contiguous,
                                       bool irq_enable, nvme_command_t *out);
nvme_codec_status_t nvme_cmd_delete_cq(uint16_t cid, uint16_t qid,
                                       nvme_command_t *out);
nvme_codec_status_t nvme_cmd_create_sq(uint16_t cid, uint16_t qid, uint16_t qsize,
                                       uint16_t cqid, uint8_t priority,
                                       bool pci_contiguous, nvme_command_t *out);
nvme_codec_status_t nvme_cmd_delete_sq(uint16_t cid, uint16_t qid,
                                       nvme_command_t *out);
nvme_codec_status_t nvme_cmd_nvm_read(uint16_t cid, uint32_t nsid, uint64_t slba,
                                      uint32_t nlb, uint64_t prp1, uint64_t prp2,
                                      nvme_command_t *out);
nvme_codec_status_t nvme_cmd_nvm_write(uint16_t cid, uint32_t nsid, uint64_t slba,
                                       uint32_t nlb, uint64_t prp1, uint64_t prp2,
                                       nvme_command_t *out);
nvme_codec_status_t nvme_cmd_flush(uint16_t cid, uint32_t nsid,
                                   nvme_command_t *out);

/* Validate command fields, reserved bits, caps and PRP boundaries.
 * Admin and NVM opcode spaces overlap (0x00..0x02), so callers that know the
 * queue context should use the _ctx variants. The non-_ctx functions infer a
 * context from opcode fields (nsid zero => admin for shared opcodes). */
nvme_codec_status_t nvme_cmd_validate(const nvme_command_t *cmd,
                                      const nvme_cmd_caps_t *caps,
                                      uint32_t page_size);
nvme_codec_status_t nvme_cmd_validate_basic(const nvme_command_t *cmd);
nvme_codec_status_t nvme_cmd_validate_basic_ctx(const nvme_command_t *cmd,
                                                bool admin_queue);
nvme_codec_status_t nvme_cmd_validate_ctx(const nvme_command_t *cmd,
                                          const nvme_cmd_caps_t *caps,
                                          uint32_t page_size,
                                          bool admin_queue);

/* Bounded PRP validation for at most two pages (no PRP list). */
nvme_codec_status_t nvme_prp_validate(uint64_t prp1, uint64_t prp2,
                                      uint32_t length, uint32_t page_size);
nvme_codec_status_t nvme_data_descriptor_init(nvme_data_descriptor_t *desc,
                                              void *cpu_buffer, uint64_t prp1,
                                              uint64_t prp2, uint32_t length,
                                              uint32_t page_size);
nvme_codec_status_t nvme_cmd_apply_descriptor(nvme_command_t *cmd,
                                              const nvme_data_descriptor_t *desc);

#ifdef __cplusplus
}
#endif

#endif /* BHARATOS_NVME_PROTOCOL_H */
