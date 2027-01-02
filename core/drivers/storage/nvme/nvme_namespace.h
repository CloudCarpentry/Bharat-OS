/* SPDX-License-Identifier: MIT */
#ifndef BHARATOS_NVME_NAMESPACE_H
#define BHARATOS_NVME_NAMESPACE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "nvme_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Bounded parsed Identify Controller information. */
typedef struct nvme_controller_info {
    uint16_t vid;
    uint16_t ssvid;
    uint32_t cntlid;
    char serial[21];
    char model[41];
    char firmware[9];
    uint8_t mdts;
    uint8_t min_sqes;
    uint8_t max_sqes;
    uint8_t min_cqes;
    uint8_t max_cqes;
    uint16_t maxcmd;
    uint32_t num_namespaces;
    uint16_t oncs;
    uint8_t vwc;
    bool compare_supported;
    bool write_uncorrectable_supported;
    bool dataset_management_supported;
    bool write_zeroes_supported;
    bool reservations_supported;
    bool timestamp_supported;
    bool volatile_write_cache_present;
    bool valid;
} nvme_controller_info_t;

typedef struct nvme_lba_format {
    uint16_t metadata_size;
    uint8_t lba_data_size; /* LBADS exponent */
    uint8_t relative_performance;
    uint32_t block_size;
    bool supported;
} nvme_lba_format_t;

typedef struct nvme_namespace_info {
    uint32_t nsid;
    uint64_t nsze;
    uint64_t ncap;
    uint64_t nuse;
    uint8_t nlbaf;
    uint8_t flbas;
    uint8_t active_lba_format;
    uint32_t logical_block_size;
    uint64_t capacity_bytes;
    uint32_t max_transfer_bytes; /* 0 means controller reports no limit */
    uint8_t lba_format_count;
    nvme_lba_format_t lba_formats[NVME_MAX_LBA_FORMATS];
    bool valid;
} nvme_namespace_info_t;

/*
 * Parse Identify Controller / Identify Namespace / Active Namespace List.
 * Buffers are at least 4096 bytes for Identify responses. Parsers reject short
 * buffers, reserved-bit misuse, unsupported active LBA geometry, arithmetic
 * overflow and malformed lists. All output fields are cleared on failure.
 */
nvme_codec_status_t nvme_parse_controller_identify(const uint8_t *buf,
                                                   size_t len,
                                                   nvme_controller_info_t *out);
nvme_codec_status_t nvme_parse_namespace_identify(const uint8_t *buf,
                                                  size_t len, uint32_t nsid,
                                                  const nvme_controller_info_t *ctrl,
                                                  uint32_t page_size,
                                                  nvme_namespace_info_t *out);
nvme_codec_status_t nvme_parse_ns_list(const uint8_t *buf, size_t len,
                                       uint32_t *out, size_t capacity,
                                       size_t *out_count);

/* Maximum data transfer size in bytes from controller MDTS and page size.
 * Returns 0 when MDTS is 0 (controller reports no limit). */
nvme_codec_status_t nvme_controller_max_transfer_bytes(const nvme_controller_info_t *ctrl,
                                                       uint32_t page_size,
                                                       uint32_t *out_bytes);

#ifdef __cplusplus
}
#endif

#endif /* BHARATOS_NVME_NAMESPACE_H */
