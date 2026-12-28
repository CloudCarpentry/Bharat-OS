#include "device/virtio_pci_regions.h"

#define PCI_FIRST_CAPABILITY 0x34U
#define PCI_CAPABILITY_VENDOR 0x09U
#define CONFIG_SPACE_END 0x100U
#define MAX_CAPABILITIES 48U /* as many as fit, so a loop in the list ends */

enum { REGION_COMMON = 1, REGION_NOTIFY = 2, REGION_ISR = 3, REGION_CONFIG = 4, REGION_COUNT };

/* The smallest useful length. An input device has 8 + 128 bytes of configuration. */
static const uint32_t g_least_length[REGION_COUNT] = {
    [REGION_COMMON] = 56U, [REGION_NOTIFY] = 2U, [REGION_ISR] = 1U, [REGION_CONFIG] = 136U};

bool bh_virtio_pci_find_regions(pci_device_t *dev, bh_virtio_pci_regions_t *out) {
    uint32_t bars[REGION_COUNT] = {0};
    uint32_t offsets[REGION_COUNT] = {0};
    uint32_t multiplier = 0;
    bool found[REGION_COUNT] = {false};

    uint16_t at = pci_config_read8(dev, PCI_FIRST_CAPABILITY) & 0xFCU;
    for (uint32_t i = 0; i < MAX_CAPABILITIES && at >= 0x40U; ++i) {
        const uint8_t next = pci_config_read8(dev, at + 1U) & 0xFCU;
        const uint8_t type = pci_config_read8(dev, at + 3U);
        if (pci_config_read8(dev, at) == PCI_CAPABILITY_VENDOR && at + 20U <= CONFIG_SPACE_END &&
            type < REGION_COUNT && g_least_length[type] != 0U && !found[type]) {
            const uint8_t bar = pci_config_read8(dev, at + 4U);
            const uint32_t offset = pci_config_read32(dev, at + 8U);
            const uint32_t length = pci_config_read32(dev, at + 12U);
            if (bar < 6U && length >= g_least_length[type] && offset <= dev->bar_size[bar] &&
                length <= dev->bar_size[bar] - offset) {
                found[type] = true;
                bars[type] = bar;
                offsets[type] = offset;
                if (type == REGION_NOTIFY) multiplier = pci_config_read32(dev, at + 16U);
            }
        }
        at = next;
    }
    if (!found[REGION_COMMON] || !found[REGION_NOTIFY] || !found[REGION_CONFIG] ||
        bars[REGION_COMMON] != bars[REGION_NOTIFY] || bars[REGION_COMMON] != bars[REGION_CONFIG])
        return false;
    *out = (bh_virtio_pci_regions_t){.bar = bars[REGION_COMMON],
        .common_offset = offsets[REGION_COMMON], .notify_offset = offsets[REGION_NOTIFY],
        .notify_multiplier = multiplier, .config_offset = offsets[REGION_CONFIG],
        .status_offset = found[REGION_ISR] && bars[REGION_ISR] == bars[REGION_COMMON]
                             ? offsets[REGION_ISR] : 0U};
    return true;
}
