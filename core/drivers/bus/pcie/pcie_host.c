#include "pcie_host.h"
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "device/pci.h"
#include "device/device_mmio.h"
#include "hal/hal_discovery.h"
#include "mm/physmap.h"

static pcie_host_config_t g_pcie_host_cfg;
static int g_pcie_host_initialized = 0;

#define MAX_PCI_DEVICES 32
static pci_device_t g_pci_device_pool[MAX_PCI_DEVICES];
static uint32_t g_pci_device_count = 0;
static pci_device_t* g_pci_device_list_head = NULL;

static volatile void* pci_ecam_addr(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset) {
    system_discovery_t *disc = hal_get_system_discovery();
    if (!disc) return NULL;

    for (uint32_t i = 0; i < disc->pci_host_count; i++) {
        pci_host_desc_t *host = &disc->pci_hosts[i];
        if (bus >= host->bus_start && bus <= host->bus_end) {
            uint64_t phys_addr = host->ecam_base
                + (((uint64_t)(bus - host->bus_start)) << 20)
                + (((uint64_t)slot) << 15)
                + (((uint64_t)func) << 12)
                + offset;
            if (phys_addr > UINTPTR_MAX) {
                return NULL; /* above what a 32-bit kernel can address */
            }
            return physmap_phys_to_virt(phys_addr);
        }
    }
    return NULL;
}

#if defined(__x86_64__)
static inline void x86_pci_outl(uint16_t port, uint32_t val) {
    __asm__ volatile("outl %0, %1" : : "a"(val), "Nd"(port));
}
static inline uint32_t x86_pci_inl(uint16_t port) {
    uint32_t val;
    __asm__ volatile("inl %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}
static inline uint32_t x86_pci_read_cfg32(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset) {
    uint32_t address = 0x80000000U | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) | ((uint32_t)func << 8) | (offset & 0xFC);
    x86_pci_outl(0xCF8, address);
    return x86_pci_inl(0xCFC);
}
static inline void x86_pci_write_cfg32(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset, uint32_t val) {
    uint32_t address = 0x80000000U | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) | ((uint32_t)func << 8) | (offset & 0xFC);
    x86_pci_outl(0xCF8, address);
    x86_pci_outl(0xCFC, val);
}
#endif

static uint32_t pci_bdf_read32(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset) {
    if ((offset & 3) != 0 || offset >= 4096) return 0xFFFFFFFFU;
    volatile uint32_t *addr = (volatile uint32_t *)pci_ecam_addr(bus, slot, func, offset);
    if (!addr) {
#if defined(__x86_64__)
        return x86_pci_read_cfg32(bus, slot, func, offset);
#else
        return 0xFFFFFFFFU;
#endif
    }
    return *addr;
}

static uint16_t pci_bdf_read16(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset) {
    if ((offset & 1) != 0 || offset >= 4096) return 0xFFFFU;
    volatile uint16_t *addr = (volatile uint16_t *)pci_ecam_addr(bus, slot, func, offset);
    if (!addr) {
#if defined(__x86_64__)
        uint32_t val32 = x86_pci_read_cfg32(bus, slot, func, offset);
        return (uint16_t)((val32 >> ((offset & 2) * 8)) & 0xFFFFU);
#else
        return 0xFFFFU;
#endif
    }
    return *addr;
}

static uint8_t pci_bdf_read8(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset) {
    if (offset >= 4096) return 0xFFU;
    volatile uint8_t *addr = (volatile uint8_t *)pci_ecam_addr(bus, slot, func, offset);
    if (!addr) {
#if defined(__x86_64__)
        uint32_t val32 = x86_pci_read_cfg32(bus, slot, func, offset);
        return (uint8_t)((val32 >> ((offset & 3) * 8)) & 0xFFU);
#else
        return 0xFFU;
#endif
    }
    return *addr;
}

static void pci_bdf_write32(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset, uint32_t val) {
    if ((offset & 3) != 0 || offset >= 4096) return;
    volatile uint32_t *addr = (volatile uint32_t *)pci_ecam_addr(bus, slot, func, offset);
    if (addr) {
        *addr = val;
    }
#if defined(__x86_64__)
    else {
        x86_pci_write_cfg32(bus, slot, func, offset, val);
    }
#endif
}

uint32_t pci_config_read32(pci_device_t* dev, uint16_t offset) {
    if (!dev) return 0xFFFFFFFFU;
    return pci_bdf_read32((uint8_t)dev->bus, dev->slot, dev->func, offset);
}

uint16_t pci_config_read16(pci_device_t* dev, uint16_t offset) {
    if (!dev) return 0xFFFFU;
    return pci_bdf_read16((uint8_t)dev->bus, dev->slot, dev->func, offset);
}

uint8_t pci_config_read8(pci_device_t* dev, uint16_t offset) {
    if (!dev) return 0xFFU;
    return pci_bdf_read8((uint8_t)dev->bus, dev->slot, dev->func, offset);
}

void pci_config_write32(pci_device_t* dev, uint16_t offset, uint32_t val) {
    if (!dev) return;
    volatile uint32_t *addr = (volatile uint32_t *)pci_ecam_addr((uint8_t)dev->bus, dev->slot, dev->func, offset);
    if (addr) {
        *addr = val;
    }
#if defined(__x86_64__)
    else {
        x86_pci_write_cfg32((uint8_t)dev->bus, dev->slot, dev->func, offset, val);
    }
#endif
}

void pci_config_write16(pci_device_t* dev, uint16_t offset, uint16_t val) {
    if (!dev) return;
    volatile uint16_t *addr = (volatile uint16_t *)pci_ecam_addr((uint8_t)dev->bus, dev->slot, dev->func, offset);
    if (addr) {
        *addr = val;
    }
#if defined(__x86_64__)
    else {
        uint32_t orig = x86_pci_read_cfg32((uint8_t)dev->bus, dev->slot, dev->func, offset);
        uint32_t shift = (offset & 2) * 8;
        uint32_t updated = (orig & ~(0xFFFFU << shift)) | ((uint32_t)val << shift);
        x86_pci_write_cfg32((uint8_t)dev->bus, dev->slot, dev->func, offset, updated);
    }
#endif
}

void pci_config_write8(pci_device_t* dev, uint16_t offset, uint8_t val) {
    if (!dev) return;
    volatile uint8_t *addr = (volatile uint8_t *)pci_ecam_addr((uint8_t)dev->bus, dev->slot, dev->func, offset);
    if (addr) {
        *addr = val;
    }
#if defined(__x86_64__)
    else {
        uint32_t orig = x86_pci_read_cfg32((uint8_t)dev->bus, dev->slot, dev->func, offset);
        uint32_t shift = (offset & 3) * 8;
        uint32_t updated = (orig & ~(0xFFU << shift)) | ((uint32_t)val << shift);
        x86_pci_write_cfg32((uint8_t)dev->bus, dev->slot, dev->func, offset, updated);
    }
#endif
}

bool pci_map_config_space(void) {
    const system_discovery_t *discovery = hal_get_system_discovery();
    if (discovery == NULL) return false;
    for (uint32_t i = 0; i < discovery->pci_host_count; ++i) {
        const pci_host_desc_t *host = &discovery->pci_hosts[i];
        const uint64_t length = ((uint64_t)host->bus_end - host->bus_start + 1U) << 20;
        void *unused;
        if (host->ecam_base > UINTPTR_MAX - length ||
            bh_device_mmio_map(host->ecam_base, (size_t)length, 0U, &unused) != 0) return false;
    }
    return true;
}

int pci_enumerate(void) {
    system_discovery_t *disc = hal_get_system_discovery();
    if (!disc) return -1;

    g_pci_device_count = 0;
    g_pci_device_list_head = NULL;

    uint32_t host_count = disc->pci_host_count;
#if defined(__x86_64__)
    pci_host_desc_t fallback_host = {
        .segment = 0,
        .bus_start = 0,
        .bus_end = 0,
        .ecam_base = 0,
        .ecam_size = 0,
        .mmio32_base = 0xE0000000ULL,
        .mmio32_size = 0x10000000ULL
    };
    if (host_count == 0) {
        host_count = 1;
    }
#endif

    for (uint32_t i = 0; i < host_count; i++) {
        pci_host_desc_t *host;
        if (disc->pci_host_count > 0) {
            host = &disc->pci_hosts[i];
        }
#if defined(__x86_64__)
        else {
            host = &fallback_host;
        }
#else
        else {
            break;
        }
#endif
        for (uint32_t bus = host->bus_start; bus <= host->bus_end; bus++) {
            for (uint8_t slot = 0; slot < 32; slot++) {
                // Check vendor ID for func = 0
                uint16_t vendor_id = pci_bdf_read16((uint8_t)bus, slot, 0, 0);
                if (vendor_id == 0xFFFFU || vendor_id == 0) continue;

                uint8_t header_type = pci_bdf_read8((uint8_t)bus, slot, 0, 0x0E);
                bool is_multi = (header_type & 0x80U) != 0;

                for (uint8_t func = 0; func < 8; func++) {
                    if (func > 0 && !is_multi) break;

                    uint16_t v_id = pci_bdf_read16((uint8_t)bus, slot, func, 0);
                    if (v_id == 0xFFFFU || v_id == 0) continue;

                    if (g_pci_device_count >= MAX_PCI_DEVICES) break;

                    pci_device_t *dev = &g_pci_device_pool[g_pci_device_count++];
                    dev->segment = (uint16_t)host->segment;
                    dev->bus = (uint8_t)bus;
                    dev->slot = slot;
                    dev->func = func;
                    dev->vendor_id = v_id;
                    dev->device_id = pci_bdf_read16((uint8_t)bus, slot, func, 2);

                    uint32_t class_rev = pci_bdf_read32((uint8_t)bus, slot, func, 8);
                    dev->class_id = (uint8_t)(class_rev >> 24);
                    dev->subclass_id = (uint8_t)(class_rev >> 16);
                    dev->prog_if = (uint8_t)(class_rev >> 8);
                    dev->rev_id = (uint8_t)class_rev;

                    // Read BARs
                    for (int b = 0; b < 6; b++) {
                        uint16_t bar_offset = (uint16_t)(0x10 + b * 4);
                        uint32_t orig = pci_bdf_read32((uint8_t)bus, slot, func, bar_offset);
                        pci_bdf_write32((uint8_t)bus, slot, func, bar_offset, 0xFFFFFFFFU);
                        uint32_t mask = pci_bdf_read32((uint8_t)bus, slot, func, bar_offset);
                        pci_bdf_write32((uint8_t)bus, slot, func, bar_offset, orig);

                        dev->bar[b] = orig;
                        if (mask != 0 && mask != 0xFFFFFFFFU) {
                            uint32_t lsb;
                            if ((orig & 1) == 0) {
                                lsb = mask & 0xFFFFFFF0U;
                                dev->bar_flags[b] = orig & 0xFU;
                            } else {
                                lsb = mask & 0xFFFFFFFCU;
                                dev->bar_flags[b] = orig & 0x3U;
                            }
                            dev->bar_size[b] = ~lsb + 1;
                        } else {
                            dev->bar_size[b] = 0;
                            dev->bar_flags[b] = 0;
                        }
                    }

                    // Parse capabilities
                    uint8_t cap_ptr = pci_bdf_read8((uint8_t)bus, slot, func, 0x34);
                    dev->msi_cap_offset = 0;
                    dev->msix_cap_offset = 0;
                    dev->pcie_cap_offset = 0;
                    while (cap_ptr != 0 && cap_ptr < 0xFC) {
                        uint8_t cap_id = pci_bdf_read8((uint8_t)bus, slot, func, cap_ptr);
                        if (cap_id == 0x05) {
                            dev->msi_cap_offset = cap_ptr;
                        } else if (cap_id == 0x11) {
                            dev->msix_cap_offset = cap_ptr;
                        } else if (cap_id == 0x10) {
                            dev->pcie_cap_offset = cap_ptr;
                        }
                        cap_ptr = pci_bdf_read8((uint8_t)bus, slot, func, (uint16_t)(cap_ptr + 1));
                    }

                    dev->is_pcie = (dev->pcie_cap_offset != 0);
                    dev->next = g_pci_device_list_head;
                    g_pci_device_list_head = dev;
                }
            }
        }
    }

    return (int)g_pci_device_count;
}

int pci_enable_device(pci_device_t* dev) {
    if (!dev) return -1;
    uint16_t cmd = pci_config_read16(dev, 0x04);
    cmd |= (1U << 1) | (1U << 2); // Memory Space + Bus Master
    pci_config_write16(dev, 0x04, cmd);
    return 0;
}

#define BAR_IS_IO 1U
#define BAR_IS_64BIT 4U
#define BAR_ADDRESS_MASK 0xFFFFFFF0U

/* How much of the 32-bit window of each host was handed out, counted from its end. Firmware
 * and the boot display use the start. */
static uint64_t g_bar_used[BHARAT_MAX_PCI_HOSTS];

static bool pci_host_of(const pci_device_t *dev, uint32_t *out) {
    const system_discovery_t *disc = hal_get_system_discovery();
    for (uint32_t i = 0; disc && i < disc->pci_host_count && i < BHARAT_MAX_PCI_HOSTS; i++) {
        const pci_host_desc_t *host = &disc->pci_hosts[i];
        if (host->segment == dev->segment && dev->bus >= host->bus_start &&
            dev->bus <= host->bus_end) {
            *out = i;
            return true;
        }
    }
    return false;
}

uint32_t pci_pin_irq(pci_device_t *dev) {
    const uint8_t pin = pci_config_read8(dev, 0x3D); /* 1 to 4, or 0: none */
    uint32_t index = 0;
    /* A bridge changes the pin on the way, and bridges are not looked at here */
    if (dev->bus != 0U || pin == 0U || pin > 4U || !pci_host_of(dev, &index)) return 0U;
    return hal_get_system_discovery()->pci_hosts[index].pin_irq[(dev->slot + pin - 1U) % 4U];
}

static bool pci_bar_is_unassigned(const pci_device_t *dev, uint32_t bar) {
    if (dev->bar_size[bar] == 0U || (dev->bar_flags[bar] & BAR_IS_IO) != 0U) return false;
    const bool wide = (dev->bar_flags[bar] & BAR_IS_64BIT) != 0U && bar < 5U;
    return (dev->bar[bar] & BAR_ADDRESS_MASK) == 0U && (!wide || dev->bar[bar + 1U] == 0U);
}

int pci_assign_bars(pci_device_t *dev) {
    if (!dev) return -1;
    for (uint32_t bar = 0; bar < 6U; bar++) {
        if (pci_bar_is_unassigned(dev, bar)) {
            uint32_t index = 0;
            if (!pci_host_of(dev, &index)) return -1;
            const pci_host_desc_t *host = &hal_get_system_discovery()->pci_hosts[index];
            const uint64_t size = dev->bar_size[bar];
            const uint64_t end = host->mmio32_pci_base + host->mmio32_size;
            if (g_bar_used[index] + size > host->mmio32_size / 2U) return -1;
            const uint64_t address = (end - g_bar_used[index] - size) & ~(size - 1U);
            if (address == 0U || address + size > 0x100000000ULL) return -1;
            g_bar_used[index] = end - address;
            pci_config_write32(dev, (uint16_t)(0x10U + bar * 4U), (uint32_t)address);
            dev->bar[bar] = (uint32_t)address | dev->bar_flags[bar];
        }
        /* The next register is the upper half of this address */
        if (dev->bar_size[bar] != 0U && (dev->bar_flags[bar] & BAR_IS_IO) == 0U &&
            (dev->bar_flags[bar] & BAR_IS_64BIT) != 0U) bar++;
    }
    return 0;
}

static bool pci_window_translate(uint64_t bus, uint64_t size, uint64_t pci_base,
                                 uint64_t cpu_base, uint64_t length, uint64_t *out) {
    if (length < size || bus < pci_base || bus - pci_base > length - size) return false;
    *out = cpu_base + (bus - pci_base);
    return true;
}

bool pci_bar_address(const pci_device_t *dev, uint32_t bar, uint64_t *out_phys) {
    if (!dev || !out_phys || bar >= 6U || dev->bar_size[bar] == 0U ||
        (dev->bar_flags[bar] & BAR_IS_IO) != 0U || pci_bar_is_unassigned(dev, bar)) return false;
    uint64_t bus = dev->bar[bar] & BAR_ADDRESS_MASK;
    if ((dev->bar_flags[bar] & BAR_IS_64BIT) != 0U && bar < 5U)
        bus |= (uint64_t)dev->bar[bar + 1U] << 32;
    const uint64_t size = dev->bar_size[bar];
    uint32_t index = 0;
    if (pci_host_of(dev, &index)) {
        const pci_host_desc_t *host = &hal_get_system_discovery()->pci_hosts[index];
        if (host->mmio32_size != 0U || host->mmio64_size != 0U)
            return pci_window_translate(bus, size, host->mmio32_pci_base, host->mmio32_base,
                                        host->mmio32_size, out_phys) ||
                   pci_window_translate(bus, size, host->mmio64_pci_base, host->mmio64_base,
                                        host->mmio64_size, out_phys);
    }
    /* Without a description of the windows, as on x86, both sides use the same addresses */
    *out_phys = bus;
    return true;
}

int pci_enable_msi(pci_device_t* dev, int vectors, void* desc_array) {
    (void)dev;
    (void)vectors;
    (void)desc_array;
    return 0; // Simulated success
}

void pci_disable_msi(pci_device_t* dev) {
    (void)dev;
}

pci_device_t* pci_get_device_list(void) {
    return g_pci_device_list_head;
}

int pcie_host_init(const pcie_host_config_t* cfg) {
    if (cfg == NULL) {
        return -1;
    }
    if ((cfg->bus_end < cfg->bus_start) || (cfg->ecam_base == 0u)) {
        return -2;
    }
    g_pcie_host_cfg = *cfg;
    g_pcie_host_initialized = 1;
    return 0;
}

int pcie_host_enumerate(uint8_t* discovered_devices) {
    if (discovered_devices == NULL) {
        return -1;
    }
    int count = pci_enumerate();
    if (count < 0) {
        *discovered_devices = 0;
        return count;
    }
    *discovered_devices = (uint8_t)count;
    return 0;
}
