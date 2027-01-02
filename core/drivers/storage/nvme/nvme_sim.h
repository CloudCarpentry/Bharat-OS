/* SPDX-License-Identifier: MIT */
#ifndef BHARATOS_NVME_SIM_H
#define BHARATOS_NVME_SIM_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "nvme_protocol.h"
#include "nvme_namespace.h"
#include "nvme_queue.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Host-only deterministic NVMe controller model.
 *
 * This model is a software test double. It is intentionally not part of the
 * production driver library. It supports admin Identify, create/delete queue
 * acknowledgement, NVM read/write/flush against caller-owned simulated storage,
 * multiple queues, delayed and out-of-order completion, injected completion or
 * backend errors, reset, and removal.
 *
 * Device-visible DMA addresses are resolved through explicitly registered host
 * regions. The model never casts a CPU pointer into a device address.
 */

#define NVME_SIM_MAX_QUEUES  32U
#define NVME_SIM_MAX_DMA_REGIONS 16U
#define NVME_SIM_MAX_PENDING 512U

typedef struct nvme_sim_config {
    uint32_t nsid;
    uint32_t block_size;
    uint64_t block_count;
    uint32_t max_transfer_bytes; /* 0 = no model limit */
    uint32_t page_size;          /* DMA page size, 4096..65536 */
    uint32_t max_queue_depth;    /* 2..NVME_MAX_QUEUE_DEPTH */
    uint32_t max_queues;         /* 2..NVME_SIM_MAX_QUEUES */
    bool read_only;
    bool flush_supported;
    char serial[21];
    char model[41];
    char firmware[9];
} nvme_sim_config_t;

typedef struct nvme_sim_dma_region {
    bool used;
    uint64_t device_base;
    void *host;
    uint32_t length;
} nvme_sim_dma_region_t;

typedef struct nvme_sim_op {
    bool used;
    bool post_blocked;
    uint32_t qid;
    uint16_t cid;
    uint64_t due_ns;
    uint32_t result;
    uint8_t sct;
    uint8_t sc;
} nvme_sim_op_t;

typedef struct nvme_sim_controller {
    nvme_sim_config_t cfg;
    uint8_t *storage;
    size_t storage_bytes;
    uint64_t now_ns;
    uint64_t next_delay_ns;
    bool has_next_delay;
    uint64_t default_delay_ns;
    bool ready;
    bool resetting;
    bool removed;
    nvme_queue_t *queues[NVME_SIM_MAX_QUEUES];
    bool cq_present[NVME_SIM_MAX_QUEUES];
    bool sq_present[NVME_SIM_MAX_QUEUES];
    nvme_sim_dma_region_t dma_regions[NVME_SIM_MAX_DMA_REGIONS];
    nvme_sim_op_t pending[NVME_SIM_MAX_PENDING];
    uint32_t next_queue_cursor;
    uint32_t flush_count;
    uint32_t read_count;
    uint32_t write_count;
    uint32_t identify_count;
    bool backend_failure;
    uint8_t backend_failure_sct;
    uint8_t backend_failure_sc;
    uint32_t injected_failures_remaining;
    uint8_t injected_failure_sct;
    uint8_t injected_failure_sc;
} nvme_sim_controller_t;

nvme_queue_result_t nvme_sim_init(nvme_sim_controller_t *sim,
                                  const nvme_sim_config_t *cfg,
                                  uint8_t *storage, size_t storage_bytes);
nvme_queue_result_t nvme_sim_add_dma_region(nvme_sim_controller_t *sim,
                                            uint64_t device_base, void *host,
                                            uint32_t length);
nvme_queue_result_t nvme_sim_attach_queue(nvme_sim_controller_t *sim,
                                          nvme_queue_t *q);
nvme_queue_result_t nvme_sim_detach_queue(nvme_sim_controller_t *sim,
                                          uint32_t qid);

/* Build deterministic Identify payloads for fixtures and admin commands. */
nvme_queue_result_t nvme_sim_build_controller_identify(const nvme_sim_controller_t *sim,
                                                       uint8_t buf[NVME_IDENTIFY_SIZE]);
nvme_queue_result_t nvme_sim_build_namespace_identify(const nvme_sim_controller_t *sim,
                                                      uint8_t buf[NVME_IDENTIFY_SIZE]);
nvme_queue_result_t nvme_sim_build_ns_list(const nvme_sim_controller_t *sim,
                                           uint8_t buf[NVME_IDENTIFY_SIZE]);

/* Process queue submissions and due completions. */
nvme_queue_result_t nvme_sim_process(nvme_sim_controller_t *sim);
nvme_queue_result_t nvme_sim_advance(nvme_sim_controller_t *sim, uint64_t delta_ns);
nvme_queue_result_t nvme_sim_set_default_delay(nvme_sim_controller_t *sim,
                                               uint64_t delay_ns);
nvme_queue_result_t nvme_sim_set_next_delay(nvme_sim_controller_t *sim,
                                            uint64_t delay_ns);

/* Fault injection. */
nvme_queue_result_t nvme_sim_set_backend_failure(nvme_sim_controller_t *sim,
                                                 bool enabled, uint8_t sct,
                                                 uint8_t sc);
nvme_queue_result_t nvme_sim_inject_failures(nvme_sim_controller_t *sim,
                                             uint32_t count, uint8_t sct,
                                             uint8_t sc);
nvme_queue_result_t nvme_sim_inject_cqe(nvme_sim_controller_t *sim, uint32_t qid,
                                        const nvme_completion_t *cqe);
nvme_queue_result_t nvme_sim_inject_invalid_completion(nvme_sim_controller_t *sim,
                                                       uint32_t qid,
                                                       uint16_t cid,
                                                       uint8_t sct, uint8_t sc);

/* Lifecycle. */
nvme_queue_result_t nvme_sim_reset(nvme_sim_controller_t *sim);
nvme_queue_result_t nvme_sim_reset_complete(nvme_sim_controller_t *sim);
nvme_queue_result_t nvme_sim_remove(nvme_sim_controller_t *sim);

uint32_t nvme_sim_pending_count(const nvme_sim_controller_t *sim);
bool nvme_sim_is_ready(const nvme_sim_controller_t *sim);

#ifdef __cplusplus
}
#endif

#endif /* BHARATOS_NVME_SIM_H */
