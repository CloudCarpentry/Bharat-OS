/* The kernel finds virtio input devices on PCI, gives them addresses, and gives each away once. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "device/device_mmio.h"
#include "device/input_handoff.h"
#include "device/pci.h"
#include "device/pci_interrupt.h"
#include "hal/hal_discovery.h"
#include "mm.h"
#include "mm/memory_object.h"
#include "syscall/usercopy.h"
#include <bharat/uapi/bootstrap/service_launch.h>

#define ECAM 0x30000000ULL
#define WINDOW 0x50000000ULL     /* for the CPU */
#define WINDOW_PCI 0x40000000ULL /* for the devices */
#define WINDOW_LENGTH 0x1000000ULL
#define DMA 0x9000000ULL

static uint32_t g_config[32][1024];
static system_discovery_t g_discovery;
static capability_table_t g_table;
static uint32_t g_next_cap = 0x10000U, g_revokes, g_allocations, g_releases;
static uint32_t g_device_cap;
static uint32_t g_dma_length = PAGE_SIZE, g_no_memory_from = UINT32_MAX;
static uint64_t g_registers;
static bool g_copy_fails;

static pci_device_t *g_interrupts[4]; /* what was prepared, in the order of the devices */
static uint32_t g_interrupt_count;
static const bh_pci_interrupt_t *g_notified;
static uint64_t g_endpoint;

void bh_pci_interrupt_init(bh_pci_interrupt_t *interrupt, pci_device_t *device, uint32_t registers_bar) {
    assert(registers_bar == 4U);
    interrupt->device = device;
    g_interrupts[g_interrupt_count++] = device;
}
kstatus_t bh_pci_interrupt_notify(bh_pci_interrupt_t *interrupt, uint64_t endpoint) {
    g_notified = interrupt;
    g_endpoint = endpoint;
    return K_OK;
}

system_discovery_t *hal_get_system_discovery(void) { return &g_discovery; }
void arch_cpu_relax(void) {}
void hal_serial_write(const char *text) { (void)text; }
int bh_device_mmio_map(uint64_t physical, size_t size, uint32_t attributes, void **out) {
    assert(physical == ECAM && size == 1U << 20 && attributes == 0U);
    *out = g_config;
    return 0;
}

/* Each function has 4 KiB, and only the first of the eight of a slot exists here */
void *physmap_phys_to_virt(phys_addr_t physical) {
    static uint32_t absent;
    absent = UINT32_MAX;
    const uint64_t offset = physical - ECAM;
    if (((offset >> 12) & 7U) != 0U) return &absent;
    return (uint8_t *)g_config[offset >> 15] + (offset & 0xFFFU);
}

page_t *phys_to_page(phys_addr_t physical) { (void)physical; return NULL; }

kstatus_t bh_memory_object_alloc(mem_account_t *account, size_t length, uint64_t *out) {
    (void)account;
    if (length >= g_no_memory_from) return K_ERR_NO_MEMORY;
    g_dma_length = (uint32_t)length;
    *out = DMA + PAGE_SIZE * g_allocations++;
    return K_OK;
}
void bh_memory_object_release(uint64_t base) { (void)base; ++g_releases; }

int cap_table_grant_scoped(capability_table_t *table, cap_type_t type, uint64_t object,
                           uint32_t length, cap_rights_mask_t rights, uint32_t *out) {
    assert(table == &g_table && type == CAP_TYPE_MEMORY);
    assert(rights == (CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DELEGATE));
    if (object < DMA + 0x100000U) {
        assert(length == g_dma_length);
    } else {
        assert(length == 0x4000U);
        g_registers = object;
    }
    *out = ++g_next_cap;
    return 0;
}
kstatus_t cap_memory_set_flags(capability_table_t *table, uint32_t cap, uint32_t flags) {
    assert(table == &g_table && flags == CAP_MEMORY_FLAG_DEVICE);
    g_device_cap = cap;
    return K_OK;
}
int cap_table_revoke(capability_table_t *table, uint32_t cap) {
    (void)table;
    (void)cap;
    ++g_revokes;
    return 0;
}
bh_status_t bh_copy_to_user(void *to, const void *from, size_t length) {
    if (g_copy_fails) return BH_ERR_FAULT;
    memcpy(to, from, length);
    return BH_OK;
}
kstatus_t bh_status_to_kstatus(bh_status_t status) { return status == BH_OK ? K_OK : K_ERR_FAULT; }

static void set_bytes(uint32_t slot, uint32_t at, uint32_t value) { g_config[slot][at / 4U] = value; }

/* This memory keeps what is written, so it answers the question for the size of a BAR with all
 * ones. The test therefore sets the sizes itself, see add_device(). */
static void add_region(uint32_t slot, uint32_t at, uint32_t next, uint32_t type, uint32_t offset,
                       uint32_t length) {
    set_bytes(slot, at, 0x09U | next << 8 | 20U << 16 | type << 24);
    set_bytes(slot, at + 4U, 4U); /* BAR 4 */
    set_bytes(slot, at + 8U, offset);
    set_bytes(slot, at + 12U, length);
    set_bytes(slot, at + 16U, 4U); /* notify multiplier */
}

static pci_device_t add_device(uint32_t slot, uint32_t common_length) {
    set_bytes(slot, 0x00U, 0x10521AF4U);
    set_bytes(slot, 0x34U, 0x40U);
    add_region(slot, 0x40U, 0x54U, 1U, 0x0000U, common_length);
    add_region(slot, 0x54U, 0x68U, 2U, 0x3000U, 0x1000U);
    add_region(slot, 0x68U, 0x7CU, 4U, 0x2000U, 0x1000U);
    /* The second one does not say where the register is that ends an interrupt */
    add_region(slot, 0x7CU, 0x40U, slot == 3U ? 9U : 3U, 0x1000U, 1U); /* the list has a loop */
    return (pci_device_t){.slot = (uint8_t)slot, .vendor_id = 0x1AF4U, .device_id = 0x1052U,
        .bar_size = {[1] = 0x1000U, [4] = 0x4000U}, .bar_flags = {[4] = 0xCU},
        .bar = {[4] = 0xCU}};
}

/* Takes the place of the search on the bus, because of the sizes */
static pci_device_t g_found[5];
int bh_test_pci_enumerate(void) {
    g_found[0] = add_device(1U, 0x1000U);
    g_found[1] = add_device(2U, 16U); /* registers that are too short */
    g_found[2] = add_device(3U, 0x1000U);
    g_found[3] = add_device(4U, 0x1000U);
    g_found[3].device_id = 0x1041U; /* a network card */
    g_found[4] = add_device(5U, 0x1000U);
    g_found[4].device_id = 0x1050U; /* a GPU */
    for (uint32_t i = 0; i < 4U; ++i) g_found[i].next = &g_found[i + 1U];
    return 5;
}
pci_device_t *bh_test_pci_get_device_list(void) { return g_found; }

int main(void) {
    bh_boot_input_device_t given = {0};
    memset(g_config, 0xFF, sizeof(g_config));
    for (uint32_t slot = 1; slot < 6U; ++slot) memset(g_config[slot], 0, sizeof(g_config[slot]));
    g_discovery.pci_host_count = 1U;
    g_discovery.pci_hosts[0] = (pci_host_desc_t){.ecam_base = ECAM, .mmio32_base = WINDOW,
        .mmio32_pci_base = WINDOW_PCI, .mmio32_size = WINDOW_LENGTH};
    assert(bh_input_device_take(&g_table, (uintptr_t)&given) == K_ERR_NOT_FOUND);
    assert(bh_gpu_take(&g_table, (uintptr_t)&given) == K_ERR_NOT_FOUND);
#if TEST_HAS_SCREEN
    /* A GPU that already shows the memory of the boot screen must not be touched */
    assert(!bh_input_devices_find(true) && !bh_input_devices_find(false));
    assert(g_config[5][1] == 0U && g_config[1][1] != 0U);
    assert(bh_gpu_take(&g_table, (uintptr_t)&given) == K_ERR_NOT_FOUND);
    puts("The GPU of the boot screen stays as it is");
    return 0;
#endif
    assert(bh_input_devices_find(false));
    assert(bh_input_devices_find(false)); /* the second search changes nothing */

    /* BAR 1 has 4 KiB at the end of the window, and BAR 4 the next aligned place below */
    assert(g_config[1][5] == WINDOW_PCI + WINDOW_LENGTH - 0x1000U);
    assert(g_config[1][8] == WINDOW_PCI + WINDOW_LENGTH - 0x8000U && g_config[1][9] == 0U);
    assert(g_config[3][8] < g_config[1][8] - 0x3FFFU && g_config[3][8] % 0x4000U == 0U);
    assert((g_config[1][1] & 0xFFFFU) == 0x006U); /* memory, bus master */
    assert(g_interrupt_count == 3U && g_interrupts[0] == &g_found[0] && g_interrupts[1] == &g_found[2]);
    assert(g_config[2][1] == 0U && g_config[4][1] == 0U);

    g_copy_fails = true;
    assert(bh_input_device_take(&g_table, (uintptr_t)&given) == K_ERR_FAULT && g_revokes == 2U);
    g_copy_fails = false;
    assert(bh_input_device_take(&g_table, (uintptr_t)&given) == K_OK && g_revokes == 2U);
    assert(g_registers == WINDOW + WINDOW_LENGTH - 0x8000U); /* the address of the CPU */
    assert(given.version == BH_BOOT_INPUT_ABI_VERSION && given.struct_size == sizeof(given));
    assert(given.registers_cap == g_device_cap && given.dma_cap != given.registers_cap);
    assert(given.registers_length == 0x4000U && given.dma_length == PAGE_SIZE);
    assert(given.dma_address >= DMA && given.common_offset == 0U && given.notify_offset == 0x3000U &&
           given.notify_multiplier == 4U && given.config_offset == 0x2000U && given.status_offset == 0x1000U);
    const uint64_t first = g_registers;
    assert(bh_input_device_notify(first, 5U) == K_OK && g_notified->device == &g_found[0] && g_endpoint == 5U);
    assert(bh_input_device_notify(first + PAGE_SIZE, 5U) == K_ERR_UNSUPPORTED);
    assert(bh_input_device_take(&g_table, (uintptr_t)&given) == K_OK && g_registers != first);
    assert(given.status_offset == 0U && bh_input_device_notify(g_registers, 5U) == K_ERR_UNSUPPORTED);
    assert(bh_input_device_take(&g_table, (uintptr_t)&given) == K_ERR_NOT_FOUND);

    /* The GPU gets room for its picture, or half of that, and is given away once */
    g_no_memory_from = BH_BOOT_GPU_MEMORY_MAX / 2U;
    assert(bh_gpu_take(&g_table, (uintptr_t)&given) == K_ERR_NO_MEMORY);
    g_no_memory_from = BH_BOOT_GPU_MEMORY_MAX;
    assert(bh_gpu_take(&g_table, (uintptr_t)&given) == K_OK);
    assert(given.dma_length == BH_BOOT_GPU_MEMORY_MAX / 2U && given.registers_length == 0x4000U &&
           given.registers_cap == g_device_cap);
    assert(bh_gpu_take(&g_table, (uintptr_t)&given) == K_ERR_BUSY);
    assert(g_allocations == g_releases); /* only the capabilities keep the memory */

    /* Addresses from the firmware stay, and an address outside of the windows is not used */
    pci_device_t set = {.bar = {0x40100000U}, .bar_size = {0x1000U}};
    uint64_t physical = 0U;
    assert(pci_assign_bars(&set) == 0 && set.bar[0] == 0x40100000U);
    assert(pci_bar_address(&set, 0U, &physical) && physical == WINDOW + 0x100000U);
    set.bar[0] = 0x80000000U;
    assert(!pci_bar_address(&set, 0U, &physical) && !pci_bar_address(&set, 1U, &physical));
    set = (pci_device_t){.bar_size = {0x80000000U}};
    assert(pci_assign_bars(&set) != 0); /* larger than the window */
    puts("Input devices get an address and are given away once");
    return 0;
}
