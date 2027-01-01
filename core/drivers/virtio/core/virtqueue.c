#include "virtqueue.h"

#define VIRTQ_NO_DESC 0xFFFFU

static bool vq_power_of_two(uint32_t value) {
    return value != 0U && (value & (value - 1U)) == 0U;
}

static bool vq_has_storage(const bh_virtqueue_t *vq) {
    return vq != NULL && vq->desc != NULL && vq->avail != NULL && vq->used != NULL &&
           vq->queue_size != 0U && vq->queue_size <= VIRTIO_RING_SIZE &&
           vq_power_of_two(vq->queue_size);
}

static bool vq_usable(const bh_virtqueue_t *vq) {
    return vq_has_storage(vq) && !vq->corrupt;
}

static void vq_mark_corrupt(bh_virtqueue_t *vq) {
    if (vq != NULL) {
        vq->corrupt = true;
        if (vq->invalid_completions != UINT32_MAX) {
            vq->invalid_completions++;
        }
    }
}

void bh_virtqueue_init(bh_virtqueue_t *vq,
                       uint32_t queue_size,
                       bh_virtq_desc_t *desc,
                       bh_virtq_avail_t *avail,
                       bh_virtq_used_t *used) {
    if (vq == NULL) {
        return;
    }
    __builtin_memset(vq, 0, sizeof(*vq));
    if (desc == NULL || avail == NULL || used == NULL ||
        queue_size == 0U || queue_size > VIRTIO_RING_SIZE ||
        !vq_power_of_two(queue_size)) {
        vq->corrupt = true;
        return;
    }

    vq->queue_size = queue_size;
    vq->desc = desc;
    vq->avail = avail;
    vq->used = used;

    __builtin_memset(desc, 0, sizeof(*desc) * queue_size);
    __builtin_memset(avail, 0, sizeof(*avail));
    __builtin_memset(used, 0, sizeof(*used));

    for (uint32_t i = 0U; i < queue_size - 1U; i++) {
        desc[i].next = (uint16_t)(i + 1U);
    }
    desc[queue_size - 1U].next = VIRTQ_NO_DESC;

    vq->free_head = 0U;
    vq->num_free = (uint16_t)queue_size;
    vq->last_used_idx = 0U;
    vq->corrupt = false;
    vq->invalid_completions = 0U;
}

static int vq_add(bh_virtqueue_t *vq, uint64_t addr, uint32_t len, uint16_t flags,
                  uint16_t *out_desc_idx) {
    if (!vq_usable(vq) || addr == 0U || len == 0U) {
        return -1;
    }
    if (vq->num_free == 0U) {
        return -2;
    }
    if (vq->free_head >= vq->queue_size ||
        vq->in_use[vq->free_head] || vq->completed[vq->free_head]) {
        vq_mark_corrupt(vq);
        return -3;
    }

    uint16_t desc_idx = vq->free_head;
    vq->free_head = vq->desc[desc_idx].next;
    vq->num_free--;

    bh_virtq_desc_t *desc = &vq->desc[desc_idx];
    desc->addr = addr;
    desc->len = len;
    desc->flags = flags;
    desc->next = VIRTQ_NO_DESC;

    vq->in_use[desc_idx] = 1U;
    vq->completed[desc_idx] = 0U;

    uint16_t avail_idx = vq->avail->idx;
    vq->avail->ring[avail_idx % vq->queue_size] = desc_idx;
    __atomic_store_n(&vq->avail->idx, (uint16_t)(avail_idx + 1U), __ATOMIC_RELEASE);

    if (out_desc_idx != NULL) {
        *out_desc_idx = desc_idx;
    }
    return 0;
}

int bh_virtqueue_add_rx_dma(bh_virtqueue_t *vq, uint64_t dma_addr, uint32_t len,
                            uint16_t *out_desc_idx) {
    return vq_add(vq, dma_addr, len, VIRTQ_DESC_F_WRITE, out_desc_idx);
}

int bh_virtqueue_add_tx_dma(bh_virtqueue_t *vq, uint64_t dma_addr, uint32_t len,
                            uint16_t *out_desc_idx) {
    return vq_add(vq, dma_addr, len, 0U, out_desc_idx);
}

int bh_virtqueue_add_rx_buffer(bh_virtqueue_t *vq, void *buf, uint32_t len,
                               uint16_t *out_desc_idx) {
    if (buf == NULL) {
        return -1;
    }
    return bh_virtqueue_add_rx_dma(vq, (uint64_t)(uintptr_t)buf, len, out_desc_idx);
}

int bh_virtqueue_add_tx_buffer(bh_virtqueue_t *vq, void *buf, uint32_t len,
                               uint16_t *out_desc_idx) {
    if (buf == NULL) {
        return -1;
    }
    return bh_virtqueue_add_tx_dma(vq, (uint64_t)(uintptr_t)buf, len, out_desc_idx);
}

bh_virtq_poll_result_t bh_virtqueue_poll_used_ex(bh_virtqueue_t *vq,
                                                 uint16_t *out_desc_idx,
                                                 uint32_t *out_len) {
    if (!vq_usable(vq)) {
        vq_mark_corrupt(vq);
        return BH_VIRTQ_POLL_INVALID;
    }

    uint16_t used_idx = __atomic_load_n(&vq->used->idx, __ATOMIC_ACQUIRE);
    uint16_t pending = (uint16_t)(used_idx - vq->last_used_idx);
    if (pending == 0U) {
        return BH_VIRTQ_POLL_EMPTY;
    }
    if (pending > vq->queue_size) {
        vq_mark_corrupt(vq);
        return BH_VIRTQ_POLL_INVALID;
    }

    uint32_t ring_slot = vq->last_used_idx % vq->queue_size;
    bh_virtq_used_elem_t *elem = &vq->used->ring[ring_slot];
    uint32_t raw_id = __atomic_load_n(&elem->id, __ATOMIC_RELAXED);
    uint32_t raw_len = __atomic_load_n(&elem->len, __ATOMIC_RELAXED);
    if (raw_id >= vq->queue_size) {
        vq_mark_corrupt(vq);
        return BH_VIRTQ_POLL_INVALID;
    }

    uint16_t desc_idx = (uint16_t)raw_id;
    if (!vq->in_use[desc_idx] || vq->completed[desc_idx]) {
        vq_mark_corrupt(vq);
        return BH_VIRTQ_POLL_INVALID;
    }

    vq->completed[desc_idx] = 1U;
    vq->last_used_idx = (uint16_t)(vq->last_used_idx + 1U);
    if (out_desc_idx != NULL) {
        *out_desc_idx = desc_idx;
    }
    if (out_len != NULL) {
        *out_len = raw_len;
    }
    return BH_VIRTQ_POLL_OK;
}

bool bh_virtqueue_poll_used(bh_virtqueue_t *vq, uint16_t *out_desc_idx, uint32_t *out_len) {
    return bh_virtqueue_poll_used_ex(vq, out_desc_idx, out_len) == BH_VIRTQ_POLL_OK;
}

static int vq_release_descriptor(bh_virtqueue_t *vq, uint16_t desc_idx,
                                 bool require_completed) {
    if (!vq_has_storage(vq) || desc_idx >= vq->queue_size) {
        return -1;
    }
    if (!vq->in_use[desc_idx] ||
        (require_completed && !vq->completed[desc_idx])) {
        return -2;
    }
    if (vq->num_free >= vq->queue_size) {
        vq_mark_corrupt(vq);
        return -3;
    }

    vq->in_use[desc_idx] = 0U;
    vq->completed[desc_idx] = 0U;
    bh_virtq_desc_t *desc = &vq->desc[desc_idx];
    desc->addr = 0U;
    desc->len = 0U;
    desc->flags = 0U;
    desc->next = vq->free_head;
    vq->free_head = desc_idx;
    vq->num_free++;
    return 0;
}

int bh_virtqueue_free_descriptor_checked(bh_virtqueue_t *vq, uint16_t desc_idx) {
    /* TX-style release requires a validated used completion. */
    return vq_release_descriptor(vq, desc_idx, true);
}

void bh_virtqueue_free_descriptor(bh_virtqueue_t *vq, uint16_t desc_idx) {
    /* Compatibility release also supports reclaiming an outstanding RX
     * buffer (for example during error/teardown recovery) without a used
     * completion. Duplicate or out-of-range frees are ignored. */
    (void)vq_release_descriptor(vq, desc_idx, false);
}

bool bh_virtqueue_is_corrupt(const bh_virtqueue_t *vq) {
    return vq == NULL || vq->corrupt;
}

uint32_t bh_virtqueue_pending(const bh_virtqueue_t *vq) {
    if (!vq_has_storage(vq)) {
        return 0U;
    }
    return (uint32_t)vq->queue_size - (uint32_t)vq->num_free;
}
