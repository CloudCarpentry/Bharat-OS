#ifndef BHARAT_VIRTIO_CORE_VIRTQUEUE_H
#define BHARAT_VIRTIO_CORE_VIRTQUEUE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define VIRTIO_RING_SIZE 64

#define VIRTQ_DESC_F_NEXT  1U
#define VIRTQ_DESC_F_WRITE 2U

typedef struct {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} bh_virtq_desc_t;

typedef struct {
    uint16_t flags;
    uint16_t idx;
    uint16_t ring[VIRTIO_RING_SIZE];
    uint16_t used_event;
} bh_virtq_avail_t;

typedef struct {
    uint32_t id;
    uint32_t len;
} bh_virtq_used_elem_t;

typedef struct {
    uint16_t flags;
    uint16_t idx;
    bh_virtq_used_elem_t ring[VIRTIO_RING_SIZE];
    uint16_t avail_event;
} bh_virtq_used_t;

typedef enum {
    BH_VIRTQ_POLL_EMPTY = 0,
    BH_VIRTQ_POLL_OK = 1,
    BH_VIRTQ_POLL_INVALID = -1,
} bh_virtq_poll_result_t;

typedef struct {
    uint32_t queue_size;
    bh_virtq_desc_t *desc;
    bh_virtq_avail_t *avail;
    bh_virtq_used_t *used;

    uint16_t last_used_idx;
    uint16_t free_head;
    uint16_t num_free;

    /* Driver-owned ownership tracking. A descriptor is in_use from add until
     * free, and completed between a valid used completion and free. This
     * rejects duplicate completions even if the caller has not freed yet. */
    uint8_t in_use[VIRTIO_RING_SIZE];
    uint8_t completed[VIRTIO_RING_SIZE];
    bool corrupt;
    uint32_t invalid_completions;
} bh_virtqueue_t;

/**
 * Initializes a virtqueue using the provided memory segments.
 * Fails closed (leaves the queue corrupt/empty) for a non-power-of-two or
 * oversized queue size.
 */
void bh_virtqueue_init(bh_virtqueue_t *vq,
                       uint32_t queue_size,
                       bh_virtq_desc_t *desc,
                       bh_virtq_avail_t *avail,
                       bh_virtq_used_t *used);

/**
 * Adds a host-writable (receive) buffer to the virtqueue.
 */
int bh_virtqueue_add_rx_buffer(bh_virtqueue_t *vq, void *buf, uint32_t len, uint16_t *out_desc_idx);

/**
 * Adds a host-readable (transmit) buffer to the virtqueue.
 */
int bh_virtqueue_add_tx_buffer(bh_virtqueue_t *vq, void *buf, uint32_t len, uint16_t *out_desc_idx);

/**
 * Adds an explicit device (DMA/IOVA) address. Drivers must use these variants
 * instead of passing CPU virtual addresses.
 */
int bh_virtqueue_add_rx_dma(bh_virtqueue_t *vq, uint64_t dma_addr, uint32_t len, uint16_t *out_desc_idx);
int bh_virtqueue_add_tx_dma(bh_virtqueue_t *vq, uint64_t dma_addr, uint32_t len, uint16_t *out_desc_idx);

/**
 * Polls the used ring for one newly completed descriptor.
 * Returns EMPTY when there is no completion, OK with a validated descriptor,
 * or INVALID when the device-reported completion is malformed or duplicated.
 * An INVALID result marks the queue corrupt and fails closed until reset.
 */
bh_virtq_poll_result_t bh_virtqueue_poll_used_ex(bh_virtqueue_t *vq,
                                                 uint16_t *out_desc_idx,
                                                 uint32_t *out_len);

/**
 * Compatibility wrapper. False means empty or invalid; use the _ex variant
 * when the caller must distinguish a corrupt device completion.
 */
bool bh_virtqueue_poll_used(bh_virtqueue_t *vq, uint16_t *out_desc_idx, uint32_t *out_len);

/**
 * Releases/frees a descriptor chain back to the virtqueue.
 * The compatibility wrapper ignores an invalid or duplicate free.
 */
int bh_virtqueue_free_descriptor_checked(bh_virtqueue_t *vq, uint16_t desc_idx);
void bh_virtqueue_free_descriptor(bh_virtqueue_t *vq, uint16_t desc_idx);

bool bh_virtqueue_is_corrupt(const bh_virtqueue_t *vq);
uint32_t bh_virtqueue_pending(const bh_virtqueue_t *vq);

#endif // BHARAT_VIRTIO_CORE_VIRTQUEUE_H
