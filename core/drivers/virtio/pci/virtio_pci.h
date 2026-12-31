#ifndef BHARAT_VIRTIO_PCI_H
#define BHARAT_VIRTIO_PCI_H

#include "device/pci.h"
#include "../core/virtqueue.h"
#include <stdint.h>
#include <stdbool.h>

#define VIRTIO_PCI_CAP_COMMON_CFG  1
#define VIRTIO_PCI_CAP_NOTIFY_CFG  2
#define VIRTIO_PCI_CAP_ISR_CFG     3
#define VIRTIO_PCI_CAP_DEVICE_CFG  4

#define BH_VIRTIO_F_VERSION_1      (1ULL << 32)

typedef struct {
    pci_device_t *pci_dev;

    // Registers / Structures MMIO mapped
    volatile struct virtio_pci_common_cfg *common_cfg;
    volatile uint8_t *isr_cfg;
    volatile uint8_t *notify_base;
    uint32_t notify_mult;
    volatile uint8_t *device_cfg;

    // Feature negotiation
    uint64_t device_features;
    uint64_t driver_features;
    bool features_negotiated;
    bool started;
} bh_virtio_pci_device_t;

/**
 * Probes and maps a VirtIO modern PCI device.
 * Returns an error when bus mastering, capability discovery, BAR lookup, or
 * MMIO mapping fails.
 */
int bh_virtio_pci_probe(bh_virtio_pci_device_t *vdev, pci_device_t *pci_dev);

/**
 * Negotiates device features. The requested mask is intersected with the
 * device features. The device must accept FEATURES_OK.
 */
int bh_virtio_pci_negotiate_features(bh_virtio_pci_device_t *vdev, uint64_t features, uint64_t *out_features);

/**
 * Negotiates features with a required set. Fails closed (sets FAILED and
 * returns an error) when any required feature is not offered or the device
 * clears FEATURES_OK.
 */
int bh_virtio_pci_negotiate_features_ex(bh_virtio_pci_device_t *vdev,
                                        uint64_t supported_features,
                                        uint64_t required_features,
                                        uint64_t *out_features);

/**
 * Configures a virtqueue using explicit device (DMA/IOVA) addresses.
 * max_queue_size bounds the queue size chosen from the device offer.
 * Fails if the device does not accept queue_enable.
 */
int bh_virtio_pci_setup_queue_dma(bh_virtio_pci_device_t *vdev,
                                  uint16_t queue_idx,
                                  bh_virtqueue_t *vq,
                                  bh_virtq_desc_t *desc_table,
                                  bh_virtq_avail_t *avail_ring,
                                  bh_virtq_used_t *used_ring,
                                  uint64_t desc_dma,
                                  uint64_t avail_dma,
                                  uint64_t used_dma,
                                  uint16_t max_queue_size);

/**
 * Legacy virtual-address wrapper retained for existing in-kernel VirtIO
 * clients. New network code must use bh_virtio_pci_setup_queue_dma().
 */
int bh_virtio_pci_setup_queue(bh_virtio_pci_device_t *vdev,
                              uint16_t queue_idx,
                              bh_virtqueue_t *vq,
                              bh_virtq_desc_t *desc_table,
                              bh_virtq_avail_t *avail_ring,
                              bh_virtq_used_t *used_ring);

/**
 * Starts the device (sets DRIVER_OK and verifies the status readback).
 */
int bh_virtio_pci_start_device(bh_virtio_pci_device_t *vdev);

/**
 * Stops/resets the device status.
 */
void bh_virtio_pci_reset_device(bh_virtio_pci_device_t *vdev);

/**
 * Resets and verifies that the device reports status 0. Returns an error if
 * the device does not quiesce so callers do not release live DMA buffers.
 */
int bh_virtio_pci_reset_device_checked(bh_virtio_pci_device_t *vdev);

/**
 * Triggers a notification to the host for the given virtqueue.
 */
void bh_virtio_pci_notify_queue(bh_virtio_pci_device_t *vdev, uint16_t queue_idx, bh_virtqueue_t *vq);

/**
 * Reads and acknowledges the device interrupt status register, if present.
 */
uint8_t bh_virtio_pci_ack_irq(bh_virtio_pci_device_t *vdev);

#endif // BHARAT_VIRTIO_PCI_H
