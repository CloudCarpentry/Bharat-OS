/* SPDX-License-Identifier: MIT */
#ifndef BHARATOS_NVME_BLOCK_H
#define BHARATOS_NVME_BLOCK_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <bharat/io/block.h>
#include "nvme_protocol.h"
#include "nvme_namespace.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Portable NVMe block adapter foundation.
 *
 * Reuses the Bharat-OS block I/O request/status contract (bharat/io/block.h)
 * and prepared NVMe command encoding. It performs checked LBA/size/rw policy
 * checks and command preparation only. It does not perform DMA mapping, IOMMU
 * programming, queue submission, or hardware binding.
 */

typedef struct nvme_block_geometry {
    uint32_t nsid;
    uint32_t block_size;
    uint64_t block_count;
    uint32_t max_transfer_bytes;
    bool read_only;
    bool flush_supported;
    bool discard_supported;
} nvme_block_geometry_t;

typedef struct nvme_block_op {
    nvme_command_t command;
    uint64_t lba;
    uint32_t block_count;
    uint32_t byte_length;
    uint32_t nsid;
    io_request_id_t request_id;
    void *completion_cookie;
    uint32_t flags;
} nvme_block_op_t;

/* Populate geometry from a parsed namespace and local policy limits. A zero
 * max_transfer_cap keeps the namespace/controller limit; if both are zero the
 * default bound is NVME_DMA_PAGE_MAX. */
io_status_t nvme_block_geometry_from_ns(nvme_block_geometry_t *geo,
                                        const nvme_namespace_info_t *ns,
                                        uint32_t max_transfer_cap,
                                        bool read_only,
                                        bool flush_supported,
                                        bool discard_supported);

/* Validate a block request and prepare an NVMe command without DMA addresses.
 * The resulting command has CID 0 and PRP1/PRP2 zero until attach_dma. */
io_status_t nvme_block_prepare(const nvme_block_geometry_t *geo,
                               const io_request_t *req,
                               nvme_block_op_t *out_op);

/* Attach a validated device-visible data descriptor to a prepared op. */
io_status_t nvme_block_attach_dma(nvme_block_op_t *op,
                                  const nvme_data_descriptor_t *desc,
                                  uint32_t page_size);

/* Translate NVMe completion status to the Bharat-OS block I/O status. */
io_status_t nvme_status_to_io_status(uint8_t sct, uint8_t sc, bool dnr);

#ifdef __cplusplus
}
#endif

#endif /* BHARATOS_NVME_BLOCK_H */
