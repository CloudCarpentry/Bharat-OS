#ifndef BHARAT_DEVICE_VIRTIO_PCI_REGIONS_H
#define BHARAT_DEVICE_VIRTIO_PCI_REGIONS_H

#include <stdbool.h>
#include <stdint.h>
#include "device/pci.h"

/* Where a virtio device has its registers. All of them are in one BAR, and the offsets
 * have room for the structures that the virtio specification puts there. */
typedef struct {
    uint32_t bar;
    uint32_t common_offset;
    uint32_t notify_offset;
    uint32_t notify_multiplier;
    uint32_t config_offset;
    uint32_t status_offset; /* of the interrupt status, or 0: it has none here */
} bh_virtio_pci_regions_t;

/* False if the device does not say where they are, or spreads them over several BARs */
bool bh_virtio_pci_find_regions(pci_device_t *dev, bh_virtio_pci_regions_t *out);

#endif
