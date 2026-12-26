#include "virtio_blk_queue.h"
#include <stddef.h>

static uint64_t align_up_u64(uint64_t v, uint64_t align) {
    uint64_t mask = align - 1U;
    return (v + mask) & ~mask;
}

static void zero_bytes(void *ptr, size_t len) {
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0; i < len; ++i) {
        p[i] = 0U;
    }
}

static inline uint32_t mmio_read32(const bh_virtio_blk_t *dev, uint32_t off) {
    return dev->regs[off / 4U];
}

static inline void mmio_write32(bh_virtio_blk_t *dev, uint32_t off, uint32_t val) {
    dev->regs[off / 4U] = val;
}

static inline void io_barrier(void) {
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

static void compute_dma_layout(uint64_t *off_desc,
                               uint64_t *off_avail,
                               uint64_t *off_used,
                               uint64_t *off_hdrs,
                               uint64_t *off_status,
                               uint64_t *total_bytes) {
    uint64_t cur = 0U;

    cur = align_up_u64(cur, 16U);
    if (off_desc) *off_desc = cur;
    cur += (uint64_t)sizeof(bh_virtq_desc_t) * BH_VIRTIO_BLK_MAX_DESCS;

    cur = align_up_u64(cur, 2U);
    if (off_avail) *off_avail = cur;
    cur += (uint64_t)sizeof(bh_virtq_avail_t);

    cur = align_up_u64(cur, 4U);
    if (off_used) *off_used = cur;
    cur += (uint64_t)sizeof(bh_virtq_used_t);

    cur = align_up_u64(cur, 16U);
    if (off_hdrs) *off_hdrs = cur;
    cur += (uint64_t)sizeof(bh_virtio_blk_req_hdr_t) * BH_VIRTIO_BLK_MAX_QUEUE_SIZE;

    if (off_status) *off_status = cur;
    cur += BH_VIRTIO_BLK_MAX_QUEUE_SIZE;

    cur = align_up_u64(cur, 64U);
    if (total_bytes) *total_bytes = cur;
}

uint64_t bh_virtio_blk_dma_size(void) {
    uint64_t total = 0U;
    compute_dma_layout(NULL, NULL, NULL, NULL, NULL, &total);
    return total;
}

static io_status_t reset_device_with_deadline(bh_virtio_blk_t *dev) {
    if (!dev || !dev->regs || !dev->now) {
        return IO_STATUS_INVALID_ARGUMENT;
    }

    mmio_write32(dev, BH_VIRTIO_MMIO_STATUS, 0U);
    io_barrier();

    uint64_t start = dev->now();
    for (;;) {
        if (mmio_read32(dev, BH_VIRTIO_MMIO_STATUS) == 0U) {
            return IO_STATUS_OK;
        }
        uint64_t elapsed = dev->now() - start;
        if (elapsed >= BH_VIRTIO_BLK_RESET_NS) {
            return IO_STATUS_TIMEOUT;
        }
    }
}

static void init_free_descs(bh_virtio_blk_t *dev) {
    for (uint16_t i = 0U; i < dev->desc_count; ++i) {
        dev->desc[i].addr = 0U;
        dev->desc[i].len = 0U;
        dev->desc[i].flags = 0U;
        dev->desc[i].next = (uint16_t)(i + 1U);
    }
    dev->free_head = 0U;
    dev->free_count = dev->desc_count;
    dev->avail_idx = 0U;
    dev->last_used_idx = 0U;
    dev->avail->flags = 0U;
    dev->avail->idx = 0U;
    dev->used->flags = 0U;
    dev->used->idx = 0U;

    for (uint16_t i = 0U; i < BH_VIRTIO_BLK_MAX_QUEUE_SIZE; ++i) {
        dev->slots[i].in_flight = false;
        dev->slots[i].req_id = 0U;
        dev->slots[i].blocks = 0U;
        dev->slots[i].head_desc = 0U;
        dev->slots[i].desc_count = 0U;
        dev->slots[i].cookie = NULL;
    }
    for (uint16_t i = 0U; i < BH_VIRTIO_BLK_MAX_DESCS; ++i) {
        dev->slot_by_head[i] = BH_VIRTIO_BLK_MAX_QUEUE_SIZE;
    }
}

static uint16_t alloc_desc(bh_virtio_blk_t *dev) {
    uint16_t id = dev->free_head;
    dev->free_head = dev->desc[id].next;
    dev->free_count--;
    return id;
}

static void free_desc_chain(bh_virtio_blk_t *dev, uint16_t head, uint16_t count) {
    uint16_t cur = head;
    for (uint16_t i = 0U; i < count; ++i) {
        uint16_t next = dev->desc[cur].next;
        dev->desc[cur].addr = 0U;
        dev->desc[cur].len = 0U;
        dev->desc[cur].flags = 0U;
        dev->desc[cur].next = dev->free_head;
        dev->free_head = cur;
        dev->free_count++;
        cur = next;
    }
}

static int16_t alloc_slot(bh_virtio_blk_t *dev) {
    for (uint16_t i = 0U; i < BH_VIRTIO_BLK_MAX_QUEUE_SIZE; ++i) {
        if (!dev->slots[i].in_flight) {
            return (int16_t)i;
        }
    }
    return -1;
}

static uint64_t read_device_features(bh_virtio_blk_t *dev) {
    mmio_write32(dev, BH_VIRTIO_MMIO_DEVICE_FEATURES_SEL, 0U);
    uint64_t lo = mmio_read32(dev, BH_VIRTIO_MMIO_DEVICE_FEATURES);
    mmio_write32(dev, BH_VIRTIO_MMIO_DEVICE_FEATURES_SEL, 1U);
    uint64_t hi = mmio_read32(dev, BH_VIRTIO_MMIO_DEVICE_FEATURES);
    return lo | (hi << 32);
}

static void write_driver_features(bh_virtio_blk_t *dev, uint64_t features) {
    mmio_write32(dev, BH_VIRTIO_MMIO_DRIVER_FEATURES_SEL, 0U);
    mmio_write32(dev, BH_VIRTIO_MMIO_DRIVER_FEATURES, (uint32_t)(features & 0xFFFFFFFFULL));
    mmio_write32(dev, BH_VIRTIO_MMIO_DRIVER_FEATURES_SEL, 1U);
    mmio_write32(dev, BH_VIRTIO_MMIO_DRIVER_FEATURES, (uint32_t)(features >> 32));
}

io_status_t bh_virtio_blk_probe(bh_virtio_blk_t *dev,
                                const bh_virtio_blk_place_t *place,
                                io_device_id_t device_id) {
    if (!dev || !place || !place->registers || !place->dma || !place->now) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    if (place->registers_length < BH_VIRTIO_MMIO_MIN_LENGTH) {
        return IO_STATUS_INVALID_ARGUMENT;
    }

    uint64_t off_desc = 0U, off_avail = 0U, off_used = 0U;
    uint64_t off_hdrs = 0U, off_status = 0U, total = 0U;
    compute_dma_layout(&off_desc, &off_avail, &off_used, &off_hdrs, &off_status, &total);
    if (place->dma_length < total) {
        return IO_STATUS_INVALID_ARGUMENT;
    }

    zero_bytes(dev, sizeof(*dev));
    dev->regs = place->registers;
    dev->regs_len = place->registers_length;
    dev->dma = place->dma;
    dev->dma_phys = place->dma_address;
    dev->now = place->now;
    dev->device_id = device_id;

    if (mmio_read32(dev, BH_VIRTIO_MMIO_MAGIC_VALUE) != BH_VIRTIO_MMIO_MAGIC) {
        return IO_STATUS_NOT_SUPPORTED;
    }
    if (mmio_read32(dev, BH_VIRTIO_MMIO_VERSION) != BH_VIRTIO_MMIO_VERSION_MODERN) {
        return IO_STATUS_NOT_SUPPORTED;
    }
    if (mmio_read32(dev, BH_VIRTIO_MMIO_DEVICE_ID) != BH_VIRTIO_DEV_ID_BLOCK) {
        return IO_STATUS_NOT_SUPPORTED;
    }

    io_status_t st = reset_device_with_deadline(dev);
    if (st != IO_STATUS_OK) {
        return st;
    }

    uint32_t status = BH_VIRTIO_STATUS_ACKNOWLEDGE;
    mmio_write32(dev, BH_VIRTIO_MMIO_STATUS, status);
    status |= BH_VIRTIO_STATUS_DRIVER;
    mmio_write32(dev, BH_VIRTIO_MMIO_STATUS, status);

    uint64_t offered = read_device_features(dev);
    if ((offered & BH_VIRTIO_F_VERSION_1) == 0ULL) {
        mmio_write32(dev, BH_VIRTIO_MMIO_STATUS, status | BH_VIRTIO_STATUS_FAILED);
        return IO_STATUS_NOT_SUPPORTED;
    }

    uint64_t accepted = BH_VIRTIO_F_VERSION_1;
    if (offered & BH_VIRTIO_BLK_F_RO) {
        accepted |= BH_VIRTIO_BLK_F_RO;
        dev->read_only = true;
    }
    if (offered & BH_VIRTIO_BLK_F_FLUSH) {
        accepted |= BH_VIRTIO_BLK_F_FLUSH;
        dev->flush_supported = true;
    }
    if (offered & BH_VIRTIO_BLK_F_BLK_SIZE) {
        accepted |= BH_VIRTIO_BLK_F_BLK_SIZE;
    }
    if (offered & BH_VIRTIO_BLK_F_SEG_MAX) {
        accepted |= BH_VIRTIO_BLK_F_SEG_MAX;
    }

    write_driver_features(dev, accepted);
    status |= BH_VIRTIO_STATUS_FEATURES_OK;
    mmio_write32(dev, BH_VIRTIO_MMIO_STATUS, status);
    if ((mmio_read32(dev, BH_VIRTIO_MMIO_STATUS) & BH_VIRTIO_STATUS_FEATURES_OK) == 0U) {
        mmio_write32(dev, BH_VIRTIO_MMIO_STATUS, status | BH_VIRTIO_STATUS_FAILED);
        return IO_STATUS_NOT_SUPPORTED;
    }

    /* Read capacity (in 512-byte sectors) from config space offset 0x100 */
    uint64_t cap_lo = mmio_read32(dev, BH_VIRTIO_MMIO_CONFIG + 0x00U);
    uint64_t cap_hi = mmio_read32(dev, BH_VIRTIO_MMIO_CONFIG + 0x04U);
    uint64_t cap_sectors = cap_lo | (cap_hi << 32);
    if (cap_sectors == 0ULL || cap_sectors > (UINT64_MAX / BH_VIRTIO_BLK_SECTOR_SIZE)) {
        mmio_write32(dev, BH_VIRTIO_MMIO_STATUS, status | BH_VIRTIO_STATUS_FAILED);
        return IO_STATUS_IO_ERROR;
    }

    uint32_t blk_size = BH_VIRTIO_BLK_SECTOR_SIZE;
    if (accepted & BH_VIRTIO_BLK_F_BLK_SIZE) {
        uint32_t reported = mmio_read32(dev, BH_VIRTIO_MMIO_CONFIG + 0x14U);
        if (reported >= BH_VIRTIO_BLK_SECTOR_SIZE && (reported % BH_VIRTIO_BLK_SECTOR_SIZE) == 0U) {
            blk_size = reported;
        }
    }

    uint32_t seg_max = BH_VIRTIO_BLK_MAX_SEGMENTS;
    if (accepted & BH_VIRTIO_BLK_F_SEG_MAX) {
        uint32_t reported = mmio_read32(dev, BH_VIRTIO_MMIO_CONFIG + 0x0CU);
        if (reported > 0U && reported < seg_max) {
            seg_max = reported;
        }
    }

    /* Configure request queue 0 */
    mmio_write32(dev, BH_VIRTIO_MMIO_QUEUE_SEL, 0U);
    uint32_t qmax = mmio_read32(dev, BH_VIRTIO_MMIO_QUEUE_NUM_MAX);
    if (qmax < 3U) {
        mmio_write32(dev, BH_VIRTIO_MMIO_STATUS, status | BH_VIRTIO_STATUS_FAILED);
        return IO_STATUS_NOT_SUPPORTED;
    }
    uint16_t qsize = (qmax < BH_VIRTIO_BLK_MAX_DESCS) ? (uint16_t)qmax : BH_VIRTIO_BLK_MAX_DESCS;

    uint8_t *base = (uint8_t *)place->dma;
    zero_bytes(base, (size_t)total);

    dev->desc = (bh_virtq_desc_t *)(base + off_desc);
    dev->avail = (bh_virtq_avail_t *)(base + off_avail);
    dev->used = (bh_virtq_used_t *)(base + off_used);
    dev->headers = (bh_virtio_blk_req_hdr_t *)(base + off_hdrs);
    dev->statuses = (uint8_t *)(base + off_status);
    dev->desc_count = qsize;

    init_free_descs(dev);

    uint64_t desc_phys = place->dma_address + off_desc;
    uint64_t avail_phys = place->dma_address + off_avail;
    uint64_t used_phys = place->dma_address + off_used;

    mmio_write32(dev, BH_VIRTIO_MMIO_QUEUE_NUM, qsize);
    mmio_write32(dev, BH_VIRTIO_MMIO_QUEUE_DESC_LOW, (uint32_t)(desc_phys & 0xFFFFFFFFULL));
    mmio_write32(dev, BH_VIRTIO_MMIO_QUEUE_DESC_HIGH, (uint32_t)(desc_phys >> 32));
    mmio_write32(dev, BH_VIRTIO_MMIO_QUEUE_DRIVER_LOW, (uint32_t)(avail_phys & 0xFFFFFFFFULL));
    mmio_write32(dev, BH_VIRTIO_MMIO_QUEUE_DRIVER_HIGH, (uint32_t)(avail_phys >> 32));
    mmio_write32(dev, BH_VIRTIO_MMIO_QUEUE_DEVICE_LOW, (uint32_t)(used_phys & 0xFFFFFFFFULL));
    mmio_write32(dev, BH_VIRTIO_MMIO_QUEUE_DEVICE_HIGH, (uint32_t)(used_phys >> 32));

    dev->capacity_sectors = cap_sectors;
    dev->logical_block_size = blk_size;
    dev->max_segments = seg_max;
    dev->negotiated_features = accepted;
    dev->initialized = true;
    dev->started = false;
    dev->broken = false;
    return IO_STATUS_OK;
}

io_status_t bh_virtio_blk_start(bh_virtio_blk_t *dev) {
    if (!dev || !dev->initialized) {
        return IO_STATUS_NOT_READY;
    }
    if (dev->broken) {
        return IO_STATUS_IO_ERROR;
    }
    mmio_write32(dev, BH_VIRTIO_MMIO_QUEUE_READY, 1U);
    uint32_t status = mmio_read32(dev, BH_VIRTIO_MMIO_STATUS) | BH_VIRTIO_STATUS_DRIVER_OK;
    mmio_write32(dev, BH_VIRTIO_MMIO_STATUS, status);
    io_barrier();
    dev->started = true;
    return IO_STATUS_OK;
}

io_status_t bh_virtio_blk_stop(bh_virtio_blk_t *dev) {
    if (!dev || !dev->initialized) {
        return IO_STATUS_NOT_READY;
    }
    mmio_write32(dev, BH_VIRTIO_MMIO_QUEUE_READY, 0U);
    dev->started = false;
    return IO_STATUS_OK;
}

io_status_t bh_virtio_blk_reset(bh_virtio_blk_t *dev) {
    if (!dev || !dev->regs || !dev->now) {
        return IO_STATUS_NOT_READY;
    }
    io_status_t st = reset_device_with_deadline(dev);
    if (st != IO_STATUS_OK) {
        dev->broken = true;
        return st;
    }
    dev->started = false;
    dev->broken = false;
    if (dev->initialized) {
        init_free_descs(dev);
    }
    return IO_STATUS_OK;
}

io_status_t bh_virtio_blk_get_caps(const bh_virtio_blk_t *dev, io_device_caps_t *out_caps) {
    if (!out_caps) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    zero_bytes(out_caps, sizeof(*out_caps));
    out_caps->media_class = IO_MEDIA_SSD_SATA;
    out_caps->transport = IO_TRANSPORT_VIRTIO;
    out_caps->logical_block_size = BH_VIRTIO_BLK_SECTOR_SIZE;
    out_caps->physical_block_size = BH_VIRTIO_BLK_SECTOR_SIZE;
    out_caps->optimal_io_size = BH_VIRTIO_BLK_SECTOR_SIZE;

    if (!dev || !dev->initialized) {
        out_caps->capacity_bytes = 0ULL;
        return IO_STATUS_OK;
    }

    out_caps->logical_block_size = dev->logical_block_size;
    out_caps->physical_block_size = dev->logical_block_size;
    out_caps->optimal_io_size = dev->logical_block_size;
    out_caps->capacity_bytes = dev->capacity_sectors * BH_VIRTIO_BLK_SECTOR_SIZE;
    out_caps->max_transfer_bytes = dev->max_segments * 4096U;
    out_caps->max_segments = (uint16_t)dev->max_segments;
    out_caps->max_hw_queues = 1U;
    out_caps->max_queue_depth = BH_VIRTIO_BLK_MAX_QUEUE_SIZE;
    out_caps->read_only = dev->read_only;
    out_caps->dma_supported = true;
    out_caps->scatter_gather_supported = (dev->max_segments > 1U);
    out_caps->flush_supported = dev->flush_supported;
    out_caps->polling_supported = true;
    return IO_STATUS_OK;
}

static io_status_t enqueue_request(bh_virtio_blk_t *dev,
                                   uint32_t virtio_type,
                                   uint64_t sector,
                                   uint32_t blocks,
                                   const io_sg_entry_t *segments,
                                   uint16_t segment_count,
                                   io_request_id_t req_id,
                                   void *cookie) {
    uint16_t needed_descs = (uint16_t)(2U + segment_count);
    if (dev->free_count < needed_descs) {
        return IO_STATUS_QUEUE_FULL;
    }
    int16_t slot_idx = alloc_slot(dev);
    if (slot_idx < 0) {
        return IO_STATUS_QUEUE_FULL;
    }

    uint64_t off_hdrs = 0U, off_status = 0U;
    compute_dma_layout(NULL, NULL, NULL, &off_hdrs, &off_status, NULL);

    dev->headers[slot_idx].type = virtio_type;
    dev->headers[slot_idx].reserved = 0U;
    dev->headers[slot_idx].sector = sector;
    dev->statuses[slot_idx] = 0xFFU; /* Sentinel until device writes status */

    uint64_t hdr_phys = dev->dma_phys + off_hdrs +
                        ((uint64_t)slot_idx * sizeof(bh_virtio_blk_req_hdr_t));
    uint64_t status_phys = dev->dma_phys + off_status + (uint64_t)slot_idx;

    uint16_t head = alloc_desc(dev);
    uint16_t prev = head;
    dev->desc[head].addr = hdr_phys;
    dev->desc[head].len = (uint32_t)sizeof(bh_virtio_blk_req_hdr_t);
    dev->desc[head].flags = BH_VIRTQ_DESC_F_NEXT;

    for (uint16_t i = 0U; i < segment_count; ++i) {
        uint16_t d = alloc_desc(dev);
        dev->desc[prev].next = d;
        dev->desc[d].addr = segments[i].phys_addr;
        dev->desc[d].len = segments[i].length;
        dev->desc[d].flags = (uint16_t)(BH_VIRTQ_DESC_F_NEXT |
                             ((virtio_type == BH_VIRTIO_BLK_T_IN) ? BH_VIRTQ_DESC_F_WRITE : 0U));
        prev = d;
    }

    uint16_t status_desc = alloc_desc(dev);
    dev->desc[prev].next = status_desc;
    dev->desc[status_desc].addr = status_phys;
    dev->desc[status_desc].len = 1U;
    dev->desc[status_desc].flags = BH_VIRTQ_DESC_F_WRITE;
    dev->desc[status_desc].next = 0U;

    dev->slots[slot_idx].in_flight = true;
    dev->slots[slot_idx].req_id = req_id;
    dev->slots[slot_idx].blocks = blocks;
    dev->slots[slot_idx].head_desc = head;
    dev->slots[slot_idx].desc_count = needed_descs;
    dev->slots[slot_idx].cookie = cookie;
    dev->slot_by_head[head] = (uint16_t)slot_idx;

    uint16_t ring_pos = (uint16_t)(dev->avail_idx % dev->desc_count);
    dev->avail->ring[ring_pos] = head;
    io_barrier();
    dev->avail_idx++;
    dev->avail->idx = dev->avail_idx;
    io_barrier();
    mmio_write32(dev, BH_VIRTIO_MMIO_QUEUE_NOTIFY, 0U);
    return IO_STATUS_OK;
}

io_status_t bh_virtio_blk_flush(bh_virtio_blk_t *dev, io_request_id_t request_id) {
    if (!dev || !dev->initialized || !dev->started) {
        return IO_STATUS_NOT_READY;
    }
    if (dev->broken) {
        return IO_STATUS_IO_ERROR;
    }
    if (!dev->flush_supported) {
        return IO_STATUS_NOT_SUPPORTED;
    }
    return enqueue_request(dev, BH_VIRTIO_BLK_T_FLUSH, 0ULL, 0U, NULL, 0U, request_id, NULL);
}

io_status_t bh_virtio_blk_submit(bh_virtio_blk_t *dev, const io_request_t *request) {
    if (!dev || !dev->initialized || !dev->started) {
        return IO_STATUS_NOT_READY;
    }
    if (dev->broken) {
        return IO_STATUS_IO_ERROR;
    }
    if (!request) {
        return IO_STATUS_INVALID_ARGUMENT;
    }

    if (request->opcode == IO_OP_FLUSH) {
        if (!dev->flush_supported) {
            return IO_STATUS_NOT_SUPPORTED;
        }
        return enqueue_request(dev, BH_VIRTIO_BLK_T_FLUSH, 0ULL, 0U,
                               NULL, 0U, request->id, request->completion_cookie);
    }

    uint32_t virtio_type = 0U;
    if (request->opcode == IO_OP_READ) {
        virtio_type = BH_VIRTIO_BLK_T_IN;
    } else if (request->opcode == IO_OP_WRITE) {
        if (dev->read_only) {
            return IO_STATUS_PERMISSION_DENIED;
        }
        virtio_type = BH_VIRTIO_BLK_T_OUT;
    } else {
        return IO_STATUS_NOT_SUPPORTED;
    }

    if (request->block_count == 0U || !request->segments ||
        request->segment_count == 0U || request->segment_count > dev->max_segments) {
        return IO_STATUS_INVALID_ARGUMENT;
    }

    /* Overflow-safe sector range validation */
    if (request->lba >= dev->capacity_sectors ||
        (uint64_t)request->block_count > (dev->capacity_sectors - request->lba)) {
        return IO_STATUS_INVALID_ARGUMENT;
    }

    uint64_t expected_bytes = (uint64_t)request->block_count * BH_VIRTIO_BLK_SECTOR_SIZE;
    uint64_t total_bytes = 0U;
    for (uint16_t i = 0U; i < request->segment_count; ++i) {
        if (request->segments[i].phys_addr == 0ULL || request->segments[i].length == 0U) {
            return IO_STATUS_INVALID_ARGUMENT;
        }
        if (request->segments[i].length > (UINT64_MAX - total_bytes)) {
            return IO_STATUS_INVALID_ARGUMENT;
        }
        total_bytes += request->segments[i].length;
    }
    if (total_bytes != expected_bytes) {
        return IO_STATUS_INVALID_ARGUMENT;
    }

    return enqueue_request(dev, virtio_type, request->lba, request->block_count,
                           request->segments, request->segment_count,
                           request->id, request->completion_cookie);
}

io_status_t bh_virtio_blk_poll_completions(bh_virtio_blk_t *dev,
                                           io_completion_t *completions,
                                           uint32_t capacity,
                                           uint32_t *completion_count) {
    if (!dev || !dev->initialized || !completion_count || (capacity > 0U && !completions)) {
        return IO_STATUS_INVALID_ARGUMENT;
    }
    *completion_count = 0U;
    if (dev->broken) {
        return IO_STATUS_IO_ERROR;
    }

    io_barrier();
    uint16_t used_idx = dev->used->idx;
    uint16_t delta = (uint16_t)(used_idx - dev->last_used_idx);
    if (delta > dev->desc_count) {
        /* Device advanced used ring past queue size */
        dev->broken = true;
        return IO_STATUS_IO_ERROR;
    }

    uint32_t produced = 0U;
    while (produced < capacity && dev->last_used_idx != used_idx) {
        uint16_t pos = (uint16_t)(dev->last_used_idx % dev->desc_count);
        uint32_t elem_id = dev->used->ring[pos].id;
        dev->last_used_idx++;

        if (elem_id >= dev->desc_count) {
            dev->broken = true;
            *completion_count = produced;
            return IO_STATUS_IO_ERROR;
        }

        uint16_t slot_idx = dev->slot_by_head[elem_id];
        if (slot_idx >= BH_VIRTIO_BLK_MAX_QUEUE_SIZE || !dev->slots[slot_idx].in_flight) {
            dev->broken = true;
            *completion_count = produced;
            return IO_STATUS_IO_ERROR;
        }

        bh_virtio_blk_slot_t *slot = &dev->slots[slot_idx];
        uint8_t dev_status = dev->statuses[slot_idx];

        io_status_t mapped = IO_STATUS_IO_ERROR;
        if (dev_status == BH_VIRTIO_BLK_S_OK) {
            mapped = IO_STATUS_OK;
        } else if (dev_status == BH_VIRTIO_BLK_S_UNSUPP) {
            mapped = IO_STATUS_NOT_SUPPORTED;
        }

        completions[produced].id = slot->req_id;
        completions[produced].device_id = dev->device_id;
        completions[produced].status = mapped;
        completions[produced].transferred_blocks = (mapped == IO_STATUS_OK) ? slot->blocks : 0U;
        completions[produced].completion_time_ns = dev->now ? dev->now() : 0U;
        completions[produced].completion_cookie = slot->cookie;
        produced++;

        dev->slot_by_head[slot->head_desc] = BH_VIRTIO_BLK_MAX_QUEUE_SIZE;
        free_desc_chain(dev, slot->head_desc, slot->desc_count);
        slot->in_flight = false;
        slot->req_id = 0U;
        slot->blocks = 0U;
        slot->head_desc = 0U;
        slot->desc_count = 0U;
        slot->cookie = NULL;
    }

    *completion_count = produced;
    return IO_STATUS_OK;
}
