#ifndef BHARAT_VIRTIO_BLK_QUEUE_H
#define BHARAT_VIRTIO_BLK_QUEUE_H

#include <stdbool.h>
#include <stdint.h>
#include <bharat/io/block.h>
#include <bharat/stacks/storage/block_driver.h>

/* VirtIO MMIO v2 register offsets (VirtIO spec 1.x section 4.2.2) */
#define BH_VIRTIO_MMIO_MAGIC_VALUE         0x000U
#define BH_VIRTIO_MMIO_VERSION             0x004U
#define BH_VIRTIO_MMIO_DEVICE_ID           0x008U
#define BH_VIRTIO_MMIO_DEVICE_FEATURES     0x010U
#define BH_VIRTIO_MMIO_DEVICE_FEATURES_SEL 0x014U
#define BH_VIRTIO_MMIO_DRIVER_FEATURES     0x020U
#define BH_VIRTIO_MMIO_DRIVER_FEATURES_SEL 0x024U
#define BH_VIRTIO_MMIO_QUEUE_SEL           0x030U
#define BH_VIRTIO_MMIO_QUEUE_NUM_MAX       0x034U
#define BH_VIRTIO_MMIO_QUEUE_NUM           0x038U
#define BH_VIRTIO_MMIO_QUEUE_READY         0x044U
#define BH_VIRTIO_MMIO_QUEUE_NOTIFY        0x050U
#define BH_VIRTIO_MMIO_INTERRUPT_STATUS    0x060U
#define BH_VIRTIO_MMIO_INTERRUPT_ACK       0x064U
#define BH_VIRTIO_MMIO_STATUS              0x070U
#define BH_VIRTIO_MMIO_QUEUE_DESC_LOW      0x080U
#define BH_VIRTIO_MMIO_QUEUE_DESC_HIGH     0x084U
#define BH_VIRTIO_MMIO_QUEUE_DRIVER_LOW    0x090U
#define BH_VIRTIO_MMIO_QUEUE_DRIVER_HIGH   0x094U
#define BH_VIRTIO_MMIO_QUEUE_DEVICE_LOW    0x0A0U
#define BH_VIRTIO_MMIO_QUEUE_DEVICE_HIGH   0x0A4U
#define BH_VIRTIO_MMIO_CONFIG              0x100U
#define BH_VIRTIO_MMIO_MIN_LENGTH          0x120U

#define BH_VIRTIO_MMIO_MAGIC               0x74726976U /* "virt" */
#define BH_VIRTIO_MMIO_VERSION_MODERN      2U
#define BH_VIRTIO_DEV_ID_BLOCK             2U

/* VirtIO device status bits */
#define BH_VIRTIO_STATUS_ACKNOWLEDGE       0x01U
#define BH_VIRTIO_STATUS_DRIVER            0x02U
#define BH_VIRTIO_STATUS_DRIVER_OK         0x04U
#define BH_VIRTIO_STATUS_FEATURES_OK       0x08U
#define BH_VIRTIO_STATUS_FAILED            0x80U

/* VirtIO feature bits */
#define BH_VIRTIO_BLK_F_SEG_MAX            (1ULL << 2)
#define BH_VIRTIO_BLK_F_RO                 (1ULL << 5)
#define BH_VIRTIO_BLK_F_BLK_SIZE           (1ULL << 6)
#define BH_VIRTIO_BLK_F_FLUSH              (1ULL << 9)
#define BH_VIRTIO_F_VERSION_1              (1ULL << 32)

/* VirtIO descriptor flags */
#define BH_VIRTQ_DESC_F_NEXT               1U
#define BH_VIRTQ_DESC_F_WRITE              2U

/* VirtIO block request types and status bytes */
#define BH_VIRTIO_BLK_T_IN                 0U
#define BH_VIRTIO_BLK_T_OUT                1U
#define BH_VIRTIO_BLK_T_FLUSH              4U

#define BH_VIRTIO_BLK_S_OK                 0U
#define BH_VIRTIO_BLK_S_IOERR              1U
#define BH_VIRTIO_BLK_S_UNSUPP             2U

/* Fixed driver queue geometry */
#define BH_VIRTIO_BLK_SECTOR_SIZE          512U
#define BH_VIRTIO_BLK_MAX_QUEUE_SIZE       16U
#define BH_VIRTIO_BLK_MAX_SEGMENTS         4U
#define BH_VIRTIO_BLK_MAX_DESCS            (BH_VIRTIO_BLK_MAX_QUEUE_SIZE * (2U + BH_VIRTIO_BLK_MAX_SEGMENTS))
#define BH_VIRTIO_BLK_DMA_BYTES            4096U
#define BH_VIRTIO_BLK_RESET_NS             UINT64_C(100000000) /* 100 ms */

/* Wire structures (fixed-width, zero pointers) */
typedef struct {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} bh_virtq_desc_t;

typedef struct {
    uint16_t flags;
    uint16_t idx;
    uint16_t ring[BH_VIRTIO_BLK_MAX_DESCS];
} bh_virtq_avail_t;

typedef struct {
    uint32_t id;
    uint32_t len;
} bh_virtq_used_elem_t;

typedef struct {
    uint16_t flags;
    uint16_t idx;
    bh_virtq_used_elem_t ring[BH_VIRTIO_BLK_MAX_DESCS];
} bh_virtq_used_t;

typedef struct {
    uint32_t type;
    uint32_t reserved;
    uint64_t sector;
} bh_virtio_blk_req_hdr_t;

_Static_assert(sizeof(bh_virtq_desc_t) == 16U, "virtq_desc must be 16 bytes");
_Static_assert(sizeof(bh_virtq_used_elem_t) == 8U, "virtq_used_elem must be 8 bytes");
_Static_assert(sizeof(bh_virtio_blk_req_hdr_t) == 16U, "virtio_blk_req_hdr must be 16 bytes");

typedef struct {
    volatile uint32_t *registers;
    uint64_t registers_length;
    void *dma;
    uint64_t dma_address;
    uint64_t dma_length;
    uint64_t (*now)(void);
} bh_virtio_blk_place_t;

typedef struct {
    bool in_flight;
    io_request_id_t req_id;
    uint32_t blocks;
    uint16_t head_desc;
    uint16_t desc_count;
    void *cookie;
} bh_virtio_blk_slot_t;

typedef struct {
    volatile uint32_t *regs;
    uint64_t regs_len;
    void *dma;
    uint64_t dma_phys;
    uint64_t (*now)(void);

    bh_virtq_desc_t *desc;
    bh_virtq_avail_t *avail;
    bh_virtq_used_t *used;
    bh_virtio_blk_req_hdr_t *headers;
    uint8_t *statuses;

    uint16_t desc_count;
    uint16_t free_head;
    uint16_t free_count;
    uint16_t avail_idx;
    uint16_t last_used_idx;

    uint64_t capacity_sectors;
    uint32_t logical_block_size;
    uint32_t max_segments;
    uint64_t negotiated_features;

    bool read_only;
    bool flush_supported;
    bool initialized;
    bool started;
    bool broken;

    io_device_id_t device_id;
    bh_virtio_blk_slot_t slots[BH_VIRTIO_BLK_MAX_QUEUE_SIZE];
    uint16_t slot_by_head[BH_VIRTIO_BLK_MAX_DESCS];
} bh_virtio_blk_t;

uint64_t bh_virtio_blk_dma_size(void);

io_status_t bh_virtio_blk_probe(bh_virtio_blk_t *dev,
                                const bh_virtio_blk_place_t *place,
                                io_device_id_t device_id);
io_status_t bh_virtio_blk_start(bh_virtio_blk_t *dev);
io_status_t bh_virtio_blk_stop(bh_virtio_blk_t *dev);
io_status_t bh_virtio_blk_reset(bh_virtio_blk_t *dev);
io_status_t bh_virtio_blk_get_caps(const bh_virtio_blk_t *dev, io_device_caps_t *out_caps);

io_status_t bh_virtio_blk_submit(bh_virtio_blk_t *dev, const io_request_t *request);
io_status_t bh_virtio_blk_flush(bh_virtio_blk_t *dev, io_request_id_t request_id);
io_status_t bh_virtio_blk_poll_completions(bh_virtio_blk_t *dev,
                                           io_completion_t *completions,
                                           uint32_t capacity,
                                           uint32_t *completion_count);

#endif /* BHARAT_VIRTIO_BLK_QUEUE_H */
