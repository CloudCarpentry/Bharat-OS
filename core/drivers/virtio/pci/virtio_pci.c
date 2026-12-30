#include "virtio_pci.h"
#include "device/device_mmio.h"

#define VIRTIO_STATUS_RESET         0
#define VIRTIO_STATUS_ACKNOWLEDGE   1
#define VIRTIO_STATUS_DRIVER        2
#define VIRTIO_STATUS_FEATURES_OK   8
#define VIRTIO_STATUS_DRIVER_OK     4
#define VIRTIO_STATUS_FAILED        128

#define PCI_FIRST_CAPABILITY 0x34U
#define PCI_CAPABILITY_VENDOR 0x09U
#define PCI_CONFIG_END 0x100U
#define PCI_MAX_CAPABILITIES 48U

struct virtio_pci_common_cfg {
    uint32_t device_feature_select;
    uint32_t device_feature;
    uint32_t driver_feature_select;
    uint32_t driver_feature;
    uint16_t config_msix_vector;
    uint16_t num_queues;
    uint8_t  device_status;
    uint8_t  config_generation;

    uint16_t queue_select;
    uint16_t queue_size;
    uint16_t queue_msix_vector;
    uint16_t queue_enable;
    uint16_t queue_notify_off;
    uint64_t queue_desc;
    uint64_t queue_avail;
    uint64_t queue_used;
};

#ifdef BHARAT_HOST_TEST
/* Host test hooks: the test supplies a software device instead of MMIO.
 * Weak defaults keep other host tests that link virtio_pci.c unchanged. */
__attribute__((weak)) uint64_t bh_test_virtio_pci_offered_features(void *common_cfg) {
    volatile struct virtio_pci_common_cfg *cfg =
        (volatile struct virtio_pci_common_cfg *)common_cfg;
    if (cfg == NULL) {
        return 0U;
    }
    cfg->device_feature_select = 0U;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    uint64_t features = (uint64_t)cfg->device_feature;
    cfg->device_feature_select = 1U;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    features |= ((uint64_t)cfg->device_feature) << 32;
    return features;
}
__attribute__((weak)) bool bh_test_virtio_pci_accept_features(void *common_cfg) {
    (void)common_cfg;
    return true;
}
__attribute__((weak)) bool bh_test_virtio_pci_accept_queue(void *common_cfg, uint16_t queue_idx) {
    (void)common_cfg;
    (void)queue_idx;
    return true;
}
__attribute__((weak)) bool bh_test_virtio_pci_accept_driver_ok(void *common_cfg) {
    (void)common_cfg;
    return true;
}
__attribute__((weak)) void bh_test_virtio_pci_queue_ready(void *common_cfg, uint16_t queue_idx) {
    (void)common_cfg;
    (void)queue_idx;
}
__attribute__((weak)) void bh_test_virtio_pci_notify(void *common_cfg, uint16_t queue_idx) {
    (void)common_cfg;
    (void)queue_idx;
}
#endif

static bool virtio_queue_size_valid(uint32_t size) {
    return size != 0U && size <= VIRTIO_RING_SIZE && (size & (size - 1U)) == 0U;
}

static void virtio_fail_device(bh_virtio_pci_device_t *vdev) {
    if (vdev != NULL && vdev->common_cfg != NULL) {
        vdev->common_cfg->device_status =
            (uint8_t)(vdev->common_cfg->device_status | VIRTIO_STATUS_FAILED);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
    }
    if (vdev != NULL) {
        vdev->features_negotiated = false;
        vdev->started = false;
    }
}

int bh_virtio_pci_probe(bh_virtio_pci_device_t *vdev, pci_device_t *pci_dev) {
    if (vdev == NULL || pci_dev == NULL) {
        return -1;
    }

    __builtin_memset(vdev, 0, sizeof(*vdev));
    vdev->pci_dev = pci_dev;

    if (pci_enable_device(pci_dev) != 0) {
        return -2;
    }

    uint8_t cap_ptr = (uint8_t)(pci_config_read8(pci_dev, PCI_FIRST_CAPABILITY) & 0xFCU);
    for (uint32_t i = 0U; i < PCI_MAX_CAPABILITIES; i++) {
        if (cap_ptr < 0x40U || (uint32_t)cap_ptr + 20U > PCI_CONFIG_END) {
            break;
        }
        uint8_t next = (uint8_t)(pci_config_read8(pci_dev, (uint16_t)cap_ptr + 1U) & 0xFCU);
        uint8_t cap_id = pci_config_read8(pci_dev, cap_ptr);
        if (cap_id == PCI_CAPABILITY_VENDOR) {
            uint8_t cfg_type = pci_config_read8(pci_dev, (uint16_t)cap_ptr + 3U);
            uint8_t bar = pci_config_read8(pci_dev, (uint16_t)cap_ptr + 4U);
            uint32_t offset = pci_config_read32(pci_dev, (uint16_t)cap_ptr + 8U);
            uint32_t length = pci_config_read32(pci_dev, (uint16_t)cap_ptr + 12U);
            uint64_t bar_phys = 0U;

            if (bar < 6U && length != 0U && pci_bar_address(pci_dev, bar, &bar_phys) &&
                bar_phys != 0U && offset <= pci_dev->bar_size[bar] &&
                length <= pci_dev->bar_size[bar] - offset &&
                bar_phys <= UINT64_MAX - offset) {
                uint64_t phys = bar_phys + offset;
                void *virt = NULL;
                if (phys != 0U && bh_device_mmio_map(phys, length, 0U, &virt) == 0 &&
                    virt != NULL) {
                    switch (cfg_type) {
                        case VIRTIO_PCI_CAP_COMMON_CFG:
                            vdev->common_cfg = (volatile struct virtio_pci_common_cfg *)virt;
                            break;
                        case VIRTIO_PCI_CAP_ISR_CFG:
                            vdev->isr_cfg = (volatile uint8_t *)virt;
                            break;
                        case VIRTIO_PCI_CAP_DEVICE_CFG:
                            vdev->device_cfg = (volatile uint8_t *)virt;
                            break;
                        case VIRTIO_PCI_CAP_NOTIFY_CFG:
                            vdev->notify_base = (volatile uint8_t *)virt;
                            vdev->notify_mult = pci_config_read32(pci_dev, (uint16_t)cap_ptr + 16U);
                            break;
                        default:
                            break;
                    }
                }
            }
        }
        if (next == cap_ptr) {
            break;
        }
        cap_ptr = next;
    }

    if (vdev->common_cfg == NULL || vdev->notify_base == NULL) {
        return -3;
    }

    if (bh_virtio_pci_reset_device_checked(vdev) != 0) {
        return -4;
    }
    return 0;
}

int bh_virtio_pci_negotiate_features_ex(bh_virtio_pci_device_t *vdev,
                                        uint64_t supported_features,
                                        uint64_t required_features,
                                        uint64_t *out_features) {
    if (vdev == NULL || vdev->common_cfg == NULL ||
        (required_features & ~supported_features) != 0U) {
        return -1;
    }

    volatile struct virtio_pci_common_cfg *cfg = vdev->common_cfg;
#ifdef BHARAT_HOST_TEST
    uint64_t dev_features = bh_test_virtio_pci_offered_features((void *)cfg);
#else
    cfg->device_feature_select = 0U;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    uint64_t dev_features = (uint64_t)cfg->device_feature;
    cfg->device_feature_select = 1U;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    dev_features |= ((uint64_t)cfg->device_feature) << 32;
#endif
    vdev->device_features = dev_features;

    uint64_t agreed = dev_features & supported_features;
    if ((agreed & required_features) != required_features) {
        virtio_fail_device(vdev);
        return -2;
    }

    cfg->device_status = VIRTIO_STATUS_ACKNOWLEDGE;
    cfg->device_status = VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER;

    cfg->driver_feature_select = 0U;
    cfg->driver_feature = (uint32_t)agreed;
    cfg->driver_feature_select = 1U;
    cfg->driver_feature = (uint32_t)(agreed >> 32);

    cfg->device_status =
        VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK;
#ifdef BHARAT_HOST_TEST
    if (!bh_test_virtio_pci_accept_features((void *)cfg)) {
        cfg->device_status = (uint8_t)(cfg->device_status & ~VIRTIO_STATUS_FEATURES_OK);
    }
#endif
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    uint8_t status = cfg->device_status;
    if ((status & VIRTIO_STATUS_FEATURES_OK) == 0U ||
        (status & VIRTIO_STATUS_FAILED) != 0U) {
        virtio_fail_device(vdev);
        return -3;
    }

    vdev->driver_features = agreed;
    vdev->features_negotiated = true;
    if (out_features != NULL) {
        *out_features = agreed;
    }
    return 0;
}

int bh_virtio_pci_negotiate_features(bh_virtio_pci_device_t *vdev, uint64_t features,
                                     uint64_t *out_features) {
    return bh_virtio_pci_negotiate_features_ex(vdev, features, 0U, out_features);
}

int bh_virtio_pci_setup_queue_dma(bh_virtio_pci_device_t *vdev,
                                  uint16_t queue_idx,
                                  bh_virtqueue_t *vq,
                                  bh_virtq_desc_t *desc_table,
                                  bh_virtq_avail_t *avail_ring,
                                  bh_virtq_used_t *used_ring,
                                  uint64_t desc_dma,
                                  uint64_t avail_dma,
                                  uint64_t used_dma,
                                  uint16_t max_queue_size) {
    if (vdev == NULL || vdev->common_cfg == NULL || vq == NULL ||
        desc_table == NULL || avail_ring == NULL || used_ring == NULL ||
        desc_dma == 0U || avail_dma == 0U || used_dma == 0U ||
        (desc_dma & 15U) != 0U || (avail_dma & 1U) != 0U || (used_dma & 3U) != 0U ||
        max_queue_size == 0U || max_queue_size > VIRTIO_RING_SIZE ||
        !virtio_queue_size_valid(max_queue_size)) {
        return -1;
    }

    volatile struct virtio_pci_common_cfg *cfg = vdev->common_cfg;
    cfg->queue_select = queue_idx;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);

    uint16_t q_size = cfg->queue_size;
    if (q_size == 0U) {
        return -2;
    }
    if (q_size > max_queue_size) {
        q_size = max_queue_size;
    }
    if (q_size > VIRTIO_RING_SIZE) {
        q_size = VIRTIO_RING_SIZE;
    }
    if (!virtio_queue_size_valid(q_size)) {
        return -2;
    }

    cfg->queue_size = q_size;
    bh_virtqueue_init(vq, q_size, desc_table, avail_ring, used_ring);
    if (bh_virtqueue_is_corrupt(vq)) {
        return -3;
    }

    cfg->queue_desc = desc_dma;
    cfg->queue_avail = avail_dma;
    cfg->queue_used = used_dma;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    cfg->queue_enable = 1U;
#ifdef BHARAT_HOST_TEST
    if (!bh_test_virtio_pci_accept_queue((void *)cfg, queue_idx)) {
        cfg->queue_enable = 0U;
    }
#endif
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (cfg->queue_enable != 1U) {
        vq->corrupt = true;
        return -4;
    }
#ifdef BHARAT_HOST_TEST
    bh_test_virtio_pci_queue_ready((void *)cfg, queue_idx);
#endif
    return 0;
}

int bh_virtio_pci_setup_queue(bh_virtio_pci_device_t *vdev,
                              uint16_t queue_idx,
                              bh_virtqueue_t *vq,
                              bh_virtq_desc_t *desc_table,
                              bh_virtq_avail_t *avail_ring,
                              bh_virtq_used_t *used_ring) {
    if (desc_table == NULL || avail_ring == NULL || used_ring == NULL) {
        return -1;
    }
    extern const uint64_t g_kernel_virt_offset;
    uint64_t desc_phys = (uint64_t)(uintptr_t)desc_table - g_kernel_virt_offset;
    uint64_t avail_phys = (uint64_t)(uintptr_t)avail_ring - g_kernel_virt_offset;
    uint64_t used_phys = (uint64_t)(uintptr_t)used_ring - g_kernel_virt_offset;
    return bh_virtio_pci_setup_queue_dma(vdev, queue_idx, vq, desc_table, avail_ring,
                                         used_ring, desc_phys, avail_phys, used_phys,
                                         VIRTIO_RING_SIZE);
}

int bh_virtio_pci_start_device(bh_virtio_pci_device_t *vdev) {
    if (vdev == NULL || vdev->common_cfg == NULL) {
        return -1;
    }

    volatile struct virtio_pci_common_cfg *cfg = vdev->common_cfg;
    if (!vdev->features_negotiated) {
        /* Legacy in-kernel clients (virtio-input) rely on start_device to
         * complete the status handshake. Verify acceptance rather than
         * unconditionally reporting success. */
        cfg->device_status = VIRTIO_STATUS_ACKNOWLEDGE;
        cfg->device_status = VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER;
        cfg->device_status =
            VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        if ((cfg->device_status & VIRTIO_STATUS_FEATURES_OK) == 0U ||
            (cfg->device_status & VIRTIO_STATUS_FAILED) != 0U) {
            virtio_fail_device(vdev);
            return -2;
        }
        vdev->features_negotiated = true;
    }

    uint8_t status = cfg->device_status;
    if ((status & VIRTIO_STATUS_FEATURES_OK) == 0U ||
        (status & VIRTIO_STATUS_FAILED) != 0U) {
        virtio_fail_device(vdev);
        return -2;
    }

    cfg->device_status = (uint8_t)(status | VIRTIO_STATUS_DRIVER_OK);
#ifdef BHARAT_HOST_TEST
    if (!bh_test_virtio_pci_accept_driver_ok((void *)cfg)) {
        cfg->device_status = (uint8_t)(cfg->device_status & ~VIRTIO_STATUS_DRIVER_OK);
    }
#endif
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    status = cfg->device_status;
    if ((status & VIRTIO_STATUS_DRIVER_OK) == 0U ||
        (status & VIRTIO_STATUS_FAILED) != 0U) {
        virtio_fail_device(vdev);
        return -3;
    }
    vdev->started = true;
    return 0;
}

int bh_virtio_pci_reset_device_checked(bh_virtio_pci_device_t *vdev) {
    if (vdev == NULL || vdev->common_cfg == NULL) {
        return -1;
    }
    vdev->common_cfg->device_status = VIRTIO_STATUS_RESET;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (vdev->common_cfg->device_status != 0U) {
        return -2;
    }
    vdev->features_negotiated = false;
    vdev->started = false;
    vdev->driver_features = 0U;
    return 0;
}

void bh_virtio_pci_reset_device(bh_virtio_pci_device_t *vdev) {
    (void)bh_virtio_pci_reset_device_checked(vdev);
}

void bh_virtio_pci_notify_queue(bh_virtio_pci_device_t *vdev, uint16_t queue_idx,
                                bh_virtqueue_t *vq) {
    if (vdev == NULL || vdev->common_cfg == NULL || vdev->notify_base == NULL ||
        vq == NULL || queue_idx >= VIRTIO_RING_SIZE) {
        return;
    }

    vdev->common_cfg->queue_select = queue_idx;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    uint16_t notify_off = vdev->common_cfg->queue_notify_off;
    uint64_t offset = (uint64_t)notify_off * (uint64_t)vdev->notify_mult;
    volatile uint16_t *notify_addr =
        (volatile uint16_t *)(vdev->notify_base + offset);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    *notify_addr = queue_idx;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#ifdef BHARAT_HOST_TEST
    bh_test_virtio_pci_notify((void *)vdev->common_cfg, queue_idx);
#endif
}

uint8_t bh_virtio_pci_ack_irq(bh_virtio_pci_device_t *vdev) {
    if (vdev == NULL || vdev->isr_cfg == NULL) {
        return 0U;
    }
    uint8_t status = *vdev->isr_cfg;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    return status;
}
