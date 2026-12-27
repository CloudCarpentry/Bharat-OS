/* The watchdog of the kernel: a PCI device if there is one, otherwise a kernel timer. The
 * boot tests with "watchdog" in their names show that both restart the machine. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "device/device_mmio.h"
#include "device/pci.h"
#include "device/watchdog.h"
#include "hal/hal.h"
#include "hal/hal_irq.h"
#include "syscall/usercopy.h"
#include "time/ktime.h"
#include <bharat/uapi/bootstrap/service_launch.h>

#define MS BH_KTIME_NS_PER_MS
#define BAR_ADDRESS 0x10002000ULL

static pci_device_t g_other = {.vendor_id = 0x8086U, .device_id = 0x1234U};
static pci_device_t g_esb = {.vendor_id = 0x8086U, .device_id = 0x25ABU, .bar_size = {16U}, .slot = 3U};
static bool g_has_device, g_can_lock = true, g_copy_fails;
static uint32_t g_registers[4];
static uint8_t g_lock_byte;
static uint32_t g_config = UINT32_MAX;
static uint32_t g_cpu;
static uint32_t g_reboots;
static bh_ktime_t g_now;

bool pci_map_config_space(void) { return true; }
int pci_enumerate(void) { return 1; }
pci_device_t *pci_get_device_list(void) {
    g_other.next = g_has_device ? &g_esb : NULL;
    return &g_other;
}
int pci_assign_bars(pci_device_t *device) { assert(device == &g_esb); return 0; }
bool pci_bar_address(const pci_device_t *device, uint32_t bar, uint64_t *out) {
    assert(device == &g_esb && bar == 0U);
    *out = BAR_ADDRESS;
    return true;
}
int pci_enable_device(pci_device_t *device) { assert(device == &g_esb); return 0; }
void pci_config_write16(pci_device_t *device, uint16_t offset, uint16_t value) {
    assert(device->slot == 3U && offset == 0x60U && g_lock_byte == 0U);
    g_config = value;
}
void pci_config_write8(pci_device_t *device, uint16_t offset, uint8_t value) {
    assert(device->slot == 3U && offset == 0x68U);
    /* The times are set before it starts */
    assert(g_config == 3U && g_registers[0] != 0U && g_registers[0] == g_registers[1]);
    if (g_can_lock) g_lock_byte = value;
}
uint8_t pci_config_read8(pci_device_t *device, uint16_t offset) {
    assert(device->slot == 3U && offset == 0x68U);
    return g_lock_byte;
}
int bh_device_mmio_map(uint64_t physical, size_t size, uint32_t attributes, void **out) {
    assert(physical == BAR_ADDRESS && size == sizeof(g_registers) && attributes == 0U);
    *out = g_registers;
    return 0;
}

void hal_serial_write(const char *text) { (void)text; }
uint32_t hal_cpu_get_id(void) { return g_cpu; }
void hal_cpu_reboot(void) { ++g_reboots; }
hal_irq_state_t hal_irq_save_disable(void) { return 0; }
void hal_irq_restore(hal_irq_state_t state) { (void)state; }
bh_ktime_t bh_ktime_now(void) { return g_now; }
bh_kdeadline_t bh_deadline_after_ns(uint64_t ns) { return g_now + ns; }
bool bh_deadline_expired(bh_kdeadline_t deadline) { return g_now >= deadline; }
uint64_t bh_deadline_remaining_ns(bh_kdeadline_t deadline) {
    return g_now >= deadline ? 0U : deadline - g_now;
}
bh_status_t bh_copy_to_user(void *to, const void *from, size_t size) {
    if (g_copy_fails) return BH_ERR_FAULT;
    memcpy(to, from, size);
    return BH_OK;
}

static kstatus_t invoke(uintptr_t opcode, uintptr_t arg0, void *arg1) {
    return bh_system_watchdog_invoke(opcode, arg0, (uintptr_t)arg1);
}

static bh_watchdog_info_t query(void) {
    bh_watchdog_info_t info;
    memset(&info, 0xA5, sizeof(info));
    assert(invoke(BH_BOOTSTRAP_OP_QUERY_WATCHDOG, 0U, &info) == K_OK);
    assert(info.version == BH_WATCHDOG_ABI_VERSION && info.struct_size == sizeof(info) &&
           info.reserved == 0U);
    return info;
}

static void test_the_device_goes_first(void) {
    assert(invoke(BH_BOOTSTRAP_OP_ARM_WATCHDOG, 1000U, NULL) == K_ERR_NOT_FOUND);
    g_has_device = true;
    g_registers[3] = 1U << 9; /* it reset the machine */
    bh_system_watchdog_find();
    assert(query().kind == BH_WATCHDOG_KIND_HARDWARE);
    assert(query().reset_reason == BH_RESET_REASON_WATCHDOG);
    assert((g_registers[3] & (1U << 9)) != 0U); /* writing 1 clears the note for the next time */

    g_registers[3] = 0U;
    bh_system_watchdog_find();
    assert(query().reset_reason == BH_RESET_REASON_NOT_WATCHDOG && query().timeout_ms == 0U);
    assert(g_lock_byte == 0U && g_config == UINT32_MAX); /* looking for it does not start it */
    g_copy_fails = true;
    assert(invoke(BH_BOOTSTRAP_OP_QUERY_WATCHDOG, 0U, NULL) == K_ERR_FAULT);
    g_copy_fails = false;

    assert(invoke(BH_BOOTSTRAP_OP_KICK_WATCHDOG, 0U, NULL) == K_ERR_BAD_STATE);
    assert(invoke(BH_BOOTSTRAP_OP_ARM_WATCHDOG, query().min_timeout_ms - 1U, NULL) == K_ERR_INVALID_ARG);
    assert(invoke(BH_BOOTSTRAP_OP_ARM_WATCHDOG, query().max_timeout_ms + 1U, NULL) == K_ERR_INVALID_ARG);
    g_can_lock = false; /* a device that does not start must not look as if it did */
    assert(invoke(BH_BOOTSTRAP_OP_ARM_WATCHDOG, 3000U, NULL) == K_ERR_BAD_STATE);
    assert(query().timeout_ms == 0U);
    g_can_lock = true;
    assert(invoke(BH_BOOTSTRAP_OP_ARM_WATCHDOG, 3000U, NULL) == K_OK);
    assert(query().timeout_ms == 3000U && g_lock_byte == 3U); /* running, and locked */
    /* Two halves of 3 s at 33 MHz / 2^15, not shorter than asked for */
    assert(g_registers[0] == 1511U && 2ULL * g_registers[0] * 32768U / 33000U >= 3000U);

    assert(invoke(BH_BOOTSTRAP_OP_ARM_WATCHDOG, 600000U, NULL) == K_ERR_BUSY);
    assert(query().timeout_ms == 3000U && g_registers[0] == 1511U);
    g_registers[3] = 0U;
    assert(invoke(BH_BOOTSTRAP_OP_KICK_WATCHDOG, 0U, NULL) == K_OK);
    assert((g_registers[3] & 0xFFFFU) == 1U << 8);
    assert(invoke(BH_BOOTSTRAP_OP_QUERY_WATCHDOG + 1U, 0U, NULL) == K_ERR_INVALID_ARG);
}

static void test_the_virtual_watchdog_restarts_when_nobody_kicks(void) {
    const bh_watchdog_device_t *device = &bh_virtual_watchdog;
    assert(device->kind == BH_WATCHDOG_KIND_VIRTUAL);
    assert(device->reset_reason == BH_RESET_REASON_UNKNOWN); /* it cannot know */
    g_now = 1000 * MS;
    bh_virtual_watchdog_tick();
    assert(g_reboots == 0U && bh_virtual_watchdog_remaining_ns() == UINT64_MAX);
    assert(device->start(200U) == K_OK);
    assert(bh_virtual_watchdog_remaining_ns() == 200 * MS); /* an idle CPU wakes up then */
    g_now += 199 * MS;
    bh_virtual_watchdog_tick();
    device->kick();
    g_now += 199 * MS;
    bh_virtual_watchdog_tick();
    assert(g_reboots == 0U);
    g_cpu = 1U; /* only the CPU that armed it looks after it */
    g_now += 10 * MS;
    bh_virtual_watchdog_tick();
    assert(g_reboots == 0U && bh_virtual_watchdog_remaining_ns() == UINT64_MAX);
    g_cpu = 0U;
    bh_virtual_watchdog_tick();
    assert(g_reboots == 1U);
}

int main(void) {
    test_the_device_goes_first();
    test_the_virtual_watchdog_restarts_when_nobody_kicks();
    puts("The watchdog starts once, cannot be stopped, and restarts the machine");
    return 0;
}
