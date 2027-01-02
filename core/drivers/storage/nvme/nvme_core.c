#include "nvme_core.h"
#include "nvme_regs.h"

#define NVME_STATE_UNINIT 0
#define NVME_STATE_INIT 1

static inline uint32_t mmio_read32(volatile uint8_t *base, uint32_t offset) {
    return *(volatile uint32_t *)(base + offset);
}

static inline uint64_t mmio_read64(volatile uint8_t *base, uint32_t offset) {
    return *(volatile uint64_t *)(base + offset);
}

static inline void mmio_write32(volatile uint8_t *base, uint32_t offset, uint32_t value) {
    *(volatile uint32_t *)(base + offset) = value;
}

/*
 * Fail-closed controller entry point.
 *
 * The previous implementation installed fabricated queue addresses and reported
 * success without programming real controller queues. That behavior is removed.
 * This function only validates that the MMIO window looks like an NVMe
 * register block, then reports -1 because native controller/queue binding is
 * intentionally deferred to the follow-up integration task. The portable
 * command/queue/namespace engine is verified against the host simulator.
 */
int nvme_controller_init(nvme_controller_t *ctrl, volatile uint8_t *mmio_base) {
    if (!ctrl || !mmio_base) return -1;

    ctrl->mmio_base = mmio_base;
    ctrl->state = NVME_STATE_UNINIT;

    uint32_t vs = mmio_read32(mmio_base, NVME_REG_VS);
    if (vs == 0 || vs == 0xFFFFFFFF) {
        return -1;
    }

    uint64_t cap = mmio_read64(mmio_base, NVME_REG_CAP);
    if (cap == 0 || cap == 0xFFFFFFFFFFFFFFFFULL) {
        return -1;
    }

    /* MMIO identity is plausible, but native queue/DMA binding is not part of
     * this portable foundation. Never claim the controller is ready. */
    return -1;
}

void nvme_controller_shutdown(nvme_controller_t *ctrl) {
    if (!ctrl) return;
    if (ctrl->state == NVME_STATE_INIT && ctrl->mmio_base) {
        uint32_t cc = mmio_read32(ctrl->mmio_base, NVME_REG_CC);
        mmio_write32(ctrl->mmio_base, NVME_REG_CC, cc & ~NVME_CC_EN);
    }
    ctrl->state = NVME_STATE_UNINIT;
}
