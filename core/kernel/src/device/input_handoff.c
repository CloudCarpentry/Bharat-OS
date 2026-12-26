#include "device/input_handoff.h"
#include "device/device_mmio.h"
#include "device/pci.h"
#include "device/virtio_pci_regions.h"
#include "hal/hal.h"
#include "hal/hal_discovery.h"
#include "kernel.h"
#include "mm.h"
#include "mm/memory_object.h"
#include "spinlock.h"
#include "syscall/usercopy.h"
#include "trap/syscall_status.h"
#include <bharat/uapi/bootstrap/service_launch.h>

#define MAX_INPUT_DEVICES 4U
#define VIRTIO_VENDOR 0x1AF4U
#define VIRTIO_INPUT_DEVICE 0x1052U
#define PCI_COMMAND 0x04U
#define PCI_COMMAND_NO_INTERRUPT (1U << 10)

typedef struct {
    uint64_t registers;
    uint32_t length;
    bh_virtio_pci_regions_t regions;
} input_device_t;

/* Written before there is a second thread */
static input_device_t g_devices[MAX_INPUT_DEVICES];
static uint32_t g_device_count;

static spinlock_t g_lock;
static uint32_t g_given; /* under g_lock */

static bool config_space_is_mapped(void) {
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

static bool prepare(pci_device_t *device, input_device_t *out) {
    if (!bh_virtio_pci_find_regions(device, &out->regions) || pci_assign_bars(device) != 0 ||
        !pci_bar_address(device, out->regions.bar, &out->registers)) return false;
    /* Only whole pages can be mapped, so nothing else may share the pages of the registers */
    out->length = device->bar_size[out->regions.bar];
    if (out->length < PAGE_SIZE || (out->registers & (PAGE_SIZE - 1U)) != 0U) return false;
    if (phys_to_page((phys_addr_t)out->registers) != NULL) return false;
    if (pci_enable_device(device) != 0) return false;
    /* The driver asks the device, and nobody would answer an interrupt */
    pci_config_write16(device, PCI_COMMAND,
                       pci_config_read16(device, PCI_COMMAND) | PCI_COMMAND_NO_INTERRUPT);
    return true;
}

void bh_input_devices_find(void) {
    static bool searched; /* the boot asks for the screen more than once */
    if (searched) return;
    searched = true;
    spin_lock_init(&g_lock);
    if (!config_space_is_mapped() || pci_enumerate() < 0) return;
    for (pci_device_t *device = pci_get_device_list(); device != NULL; device = device->next) {
        if (device->vendor_id != VIRTIO_VENDOR || device->device_id != VIRTIO_INPUT_DEVICE ||
            g_device_count == MAX_INPUT_DEVICES) continue;
        if (prepare(device, &g_devices[g_device_count])) {
            ++g_device_count;
            hal_serial_write("  [UI] Input device found.\n");
        } else {
            hal_serial_write("  [UI] Input device cannot be used.\n");
        }
    }
}

static kstatus_t grant(capability_table_t *table, uint64_t base, uint32_t length, uint32_t *out) {
    return cap_table_grant_scoped(table, CAP_TYPE_MEMORY, base, length,
                                  CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DELEGATE, out) == 0
               ? K_OK : K_ERR_NO_RESOURCES;
}

static kstatus_t give(capability_table_t *table, const input_device_t *device, uintptr_t result) {
    bh_boot_input_device_t given = {
        .version = BH_BOOT_INPUT_ABI_VERSION, .struct_size = sizeof(given),
        .registers_length = device->length, .dma_length = PAGE_SIZE,
        .common_offset = device->regions.common_offset,
        .notify_offset = device->regions.notify_offset,
        .notify_multiplier = device->regions.notify_multiplier,
        .config_offset = device->regions.config_offset};
    kstatus_t status = bh_memory_object_alloc(table->account, PAGE_SIZE, &given.dma_address);
    if (status != K_OK) return status;
    status = grant(table, given.dma_address, PAGE_SIZE, &given.dma_cap);
    /* From here on only the capability keeps the memory */
    bh_memory_object_release(given.dma_address);
    if (status != K_OK) return status;

    status = grant(table, device->registers, device->length, &given.registers_cap);
    if (status == K_OK)
        status = cap_memory_set_flags(table, given.registers_cap, CAP_MEMORY_FLAG_DEVICE);
    if (status == K_OK)
        status = bh_status_to_kstatus(bh_copy_to_user((void *)result, &given, sizeof(given)));
    if (status != K_OK) {
        if (given.registers_cap != 0U) (void)cap_table_revoke(table, given.registers_cap);
        (void)cap_table_revoke(table, given.dma_cap);
    }
    return status;
}

kstatus_t bh_input_device_take(capability_table_t *table, uintptr_t result) {
    /* Not under the lock: giving can fault and allocate. The number is taken first, and
     * comes back only if nobody took the next one. */
    spin_lock(&g_lock);
    const uint32_t index = g_given;
    if (index < g_device_count) ++g_given;
    spin_unlock(&g_lock);
    if (index >= g_device_count) return K_ERR_NOT_FOUND;

    const kstatus_t status = give(table, &g_devices[index], result);
    if (status != K_OK) {
        spin_lock(&g_lock);
        if (g_given == index + 1U) g_given = index;
        spin_unlock(&g_lock);
    }
    return status;
}
