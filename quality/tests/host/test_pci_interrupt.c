/* The interrupt of a device whose driver is a program: one answer for each time it asks. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "device/device_mmio.h"
#include "device/pci_interrupt.h"
#include "hal/hal.h"
#include "hal/hal_irq.h"
#include "ipc_endpoint.h"
#include "irq/bh_irq.h"

#define TABLE_ADDRESS 0x50000000ULL
#define MSIX_AT 0x40U
#define MESSAGE_IRQ 48U
#define PIN_IRQ 37U
#define PIN_IS_OFF (1U << 10)

static uint16_t g_config[128];
static uint32_t g_table[4];
static bool g_has_messages, g_has_pin_irq, g_no_mapping;
static bh_irq_handler_t g_handler;
static void *g_context;
static uint32_t g_registered, g_register_flags, g_routed;
static sched_irq_work_t *g_work;
static uint64_t g_told;
static uint32_t g_told_count;

/* The driver runs on a real-time CPU, so another one takes the interrupt */
#define DRIVER_CPU 2U
#define IRQ_CPU 3U
uint32_t hal_cpu_get_id(void) { return DRIVER_CPU; }
uint32_t bh_irq_cpu_for_device(uint32_t near) {
    assert(near == DRIVER_CPU);
    return IRQ_CPU;
}
void arch_cpu_relax(void) {}
static bool g_interrupts_off;
hal_irq_state_t hal_irq_save_disable(void) {
    assert(!g_interrupts_off);
    g_interrupts_off = true;
    return (hal_irq_state_t){0};
}
void hal_irq_restore(hal_irq_state_t state) {
    (void)state;
    g_interrupts_off = false;
}
uint16_t pci_config_read16(pci_device_t *device, uint16_t at) { (void)device; return g_config[at / 2U]; }
uint32_t pci_config_read32(pci_device_t *device, uint16_t at) {
    (void)device;
    return g_config[at / 2U] | (uint32_t)g_config[at / 2U + 1U] << 16;
}
void pci_config_write16(pci_device_t *device, uint16_t at, uint16_t value) {
    (void)device;
    g_config[at / 2U] = value;
}
bool pci_bar_address(const pci_device_t *device, uint32_t bar, uint64_t *out) {
    (void)device;
    *out = TABLE_ADDRESS;
    return bar == 1U;
}
uint32_t pci_pin_irq(pci_device_t *device) { (void)device; return g_has_pin_irq ? PIN_IRQ : 0U; }
int bh_device_mmio_map(uint64_t physical, size_t size, uint32_t attributes, void **out) {
    assert(physical == TABLE_ADDRESS + 0x800U && size == 16U && attributes == 0U);
    if (g_no_mapping) return -1;
    *out = g_table;
    return 0;
}
bool hal_irq_message(uint32_t cpu, uint32_t *irq, uint64_t *address, uint32_t *data) {
    assert(cpu == IRQ_CPU);
    if (!g_has_messages) return false;
    *irq = MESSAGE_IRQ;
    *address = 0x1FEE01000ULL;
    *data = MESSAGE_IRQ;
    return true;
}
int hal_interrupt_route(uint32_t irq, uint32_t cpu) {
    assert(cpu == IRQ_CPU);
    g_routed = irq;
    return 0;
}
kstatus_t bh_irq_register(uint32_t irq, bh_irq_handler_t handler, void *context, uint32_t flags,
                          const char *name, void *owner, bh_irq_handle_t *out) {
    (void)name; (void)owner; (void)out;
    ++g_registered;
    g_handler = handler;
    g_context = context;
    g_register_flags = flags;
    assert(irq == MESSAGE_IRQ || irq == PIN_IRQ);
    return K_OK;
}
void sched_irq_work_add(sched_irq_work_t *work) { g_work = work; }
void ipc_endpoint_notify(uint64_t endpoint) {
    assert(!g_interrupts_off); /* it takes locks of its own */
    ++g_told_count;
    g_told = endpoint;
}

static bh_irq_return_t interrupt(void) {
    const bh_irq_return_t result = g_handler(g_context);
    assert(g_told_count == 0U); /* not from the handler */
    return result;
}
static void run_work(void) {
    assert(g_work != NULL);
    sched_irq_work_t *work = g_work;
    g_work = NULL;
    work->run(work);
}
static uint32_t told(void) {
    const uint32_t count = g_told_count;
    g_told_count = 0U;
    return count;
}
static bool pin_is_off(void) { return (g_config[2] & PIN_IS_OFF) != 0U; }

static void reset(void) {
    memset(g_config, 0, sizeof(g_config));
    memset(g_table, 0xFF, sizeof(g_table));
    g_config[MSIX_AT / 2U + 1U] = 0x4001U; /* off, and all masked */
    g_config[MSIX_AT / 2U + 2U] = 0x801U;  /* the table is in BAR 1 at 0x800 */
    g_registered = g_routed = 0U;
    g_has_messages = g_has_pin_irq = true;
}

static void check_messages(void) {
    static bh_pci_interrupt_t it;
    pci_device_t device = {.msix_cap_offset = MSIX_AT, .bar_size = {[1] = 0x1000U}};
    reset();
    bh_pci_interrupt_init(&it, &device, 4U);
    assert(pin_is_off() && g_registered == 0U);
    assert(bh_pci_interrupt_notify(&it, 5U) == K_OK && g_registered == 1U && g_routed == 0U);
    assert(g_table[0] == 0xFEE01000U && g_table[1] == 1U && g_table[2] == MESSAGE_IRQ && g_table[3] == 0U);
    assert(g_config[MSIX_AT / 2U + 1U] == 0x8001U && pin_is_off());

    assert(told() == 0U && interrupt() == BH_IRQ_HANDLED);
    run_work();
    assert(told() == 1U && g_told == 5U);

    /* Two that come before the program asks again are one, and it hears of it at once */
    (void)interrupt();
    run_work();
    (void)interrupt();
    run_work();
    assert(told() == 0U);
    assert(bh_pci_interrupt_notify(&it, 6U) == K_OK && told() == 1U && g_told == 6U && g_registered == 1U);
    (void)interrupt();
    run_work();
    assert(told() == 0U && bh_pci_interrupt_notify(&it, 6U) == K_OK && told() == 1U);

    /* The program does not want to be told any more */
    assert(bh_pci_interrupt_notify(&it, 6U) == K_OK && told() == 0U);
    assert(bh_pci_interrupt_notify(&it, 0U) == K_OK);
    (void)interrupt();
    run_work();
    assert(told() == 0U && bh_pci_interrupt_notify(&it, 0U) == K_OK && told() == 0U);
    assert(bh_pci_interrupt_notify(&it, 7U) == K_OK && told() == 0U);
}

static void check_pin(pci_device_t device, uint32_t registers_bar) {
    static bh_pci_interrupt_t it;
    bh_pci_interrupt_init(&it, &device, registers_bar);
    assert(bh_pci_interrupt_notify(&it, 5U) == K_OK && g_routed == PIN_IRQ && !pin_is_off());
    assert((g_register_flags & BH_IRQF_SHARED) != 0U);
    assert(g_config[MSIX_AT / 2U + 1U] == 0x4001U && g_table[0] == UINT32_MAX);

    assert(interrupt() == BH_IRQ_NONE && !pin_is_off()); /* another device of the line */
    g_config[3] = 1U << 3;
    assert(interrupt() == BH_IRQ_HANDLED && pin_is_off()); /* or the line would never be quiet */
    assert(interrupt() == BH_IRQ_NONE);
    run_work();
    assert(told() == 1U && pin_is_off());
    g_config[3] = 0U;
    assert(bh_pci_interrupt_notify(&it, 5U) == K_OK && !pin_is_off() && told() == 0U);
    assert(bh_pci_interrupt_notify(&it, 0U) == K_OK && pin_is_off());
}

int main(void) {
    check_messages();

    const pci_device_t good = {.msix_cap_offset = MSIX_AT, .bar_size = {[1] = 0x1000U}};
    reset();
    g_has_messages = false;
    check_pin(good, 4U);
    /* The program could write the table, the table is outside of the BAR, or there is none */
    reset();
    check_pin(good, 1U);
    reset();
    pci_device_t bad = good;
    bad.bar_size[1] = 0x80FU;
    check_pin(bad, 4U);
    reset();
    g_no_mapping = true;
    check_pin(good, 4U);
    g_no_mapping = false;
    reset();
    bad = good;
    bad.msix_cap_offset = 0U;
    check_pin(bad, 4U);

    static bh_pci_interrupt_t none;
    reset();
    g_has_messages = g_has_pin_irq = false;
    bh_pci_interrupt_init(&none, &bad, 4U);
    assert(bh_pci_interrupt_notify(&none, 5U) == K_ERR_UNSUPPORTED && pin_is_off() && told() == 0U);
    puts("A program hears of each interrupt of its device once");
    return 0;
}
