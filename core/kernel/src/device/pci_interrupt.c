#include "device/pci_interrupt.h"
#include "device/device_mmio.h"
#include "hal/hal.h"
#include "hal/hal_irq.h"
#include "ipc_endpoint.h"
#include "irq/bh_irq.h"

#define PCI_COMMAND 0x04U
#define PCI_COMMAND_NO_PIN (1U << 10)
#define PCI_STATUS 0x06U
#define PCI_STATUS_PIN (1U << 3) /* also while the pin is off */

#define MSIX_CONTROL 2U
#define MSIX_CONTROL_ON (1U << 15)
#define MSIX_CONTROL_MASK_ALL (1U << 14)
#define MSIX_TABLE 4U
#define MSIX_TABLE_BAR 7U
#define MSIX_ENTRY_BYTES 16U

static void set_pin(pci_device_t *device, bool on) {
    const uint16_t command = pci_config_read16(device, PCI_COMMAND);
    pci_config_write16(device, PCI_COMMAND, on ? command & (uint16_t)~PCI_COMMAND_NO_PIN
                                               : command | PCI_COMMAND_NO_PIN);
}

void bh_pci_interrupt_init(bh_pci_interrupt_t *interrupt, pci_device_t *device,
                           uint32_t registers_bar) {
    *interrupt = (bh_pci_interrupt_t){.device = device};
    spin_lock_init(&interrupt->lock);
    set_pin(device, false);

    if (device->msix_cap_offset == 0U) return;
    const uint32_t table = pci_config_read32(device, device->msix_cap_offset + MSIX_TABLE);
    const uint32_t bar = table & MSIX_TABLE_BAR, offset = table & ~MSIX_TABLE_BAR;
    uint64_t address = 0U;
    void *mapped = NULL;
    /* Whoever writes the table chooses which interrupt it is */
    if (bar == registers_bar || !pci_bar_address(device, bar, &address) ||
        offset > device->bar_size[bar] || device->bar_size[bar] - offset < MSIX_ENTRY_BYTES ||
        bh_device_mmio_map(address + offset, MSIX_ENTRY_BYTES, 0U, &mapped) != 0) return;
    interrupt->message = mapped;
}

/* The code that was interrupted may hold any lock but the one here, which is only taken with
 * interrupts off */
static bh_irq_return_t handle(void *context) {
    bh_pci_interrupt_t *interrupt = context;
    if (!interrupt->by_message) {
        /* Several devices can share the line. It stays active until the driver has asked the
         * device, so the pin has to be off for so long. */
        if ((pci_config_read16(interrupt->device, PCI_COMMAND) & PCI_COMMAND_NO_PIN) != 0U ||
            (pci_config_read16(interrupt->device, PCI_STATUS) & PCI_STATUS_PIN) == 0U)
            return BH_IRQ_NONE;
        set_pin(interrupt->device, false);
    }
    spin_lock(&interrupt->lock);
    interrupt->pending = true;
    spin_unlock(&interrupt->lock);
    sched_irq_work_add(&interrupt->work);
    return BH_IRQ_HANDLED;
}

/* Who is to be told now, or 0. Under the lock. */
static uint64_t take_receiver(bh_pci_interrupt_t *interrupt) {
    if (!interrupt->pending || interrupt->endpoint == 0U) return 0U;
    const uint64_t endpoint = interrupt->endpoint;
    interrupt->endpoint = 0U;
    interrupt->pending = false;
    return endpoint;
}

static void tell(sched_irq_work_t *work) {
    bh_pci_interrupt_t *interrupt = (bh_pci_interrupt_t *)work;
    hal_irq_state_t state;
    spin_lock_irqsave(&interrupt->lock, &state);
    const uint64_t endpoint = take_receiver(interrupt);
    spin_unlock_irqrestore(&interrupt->lock, state);
    if (endpoint != 0U) ipc_endpoint_notify(endpoint); /* nothing if it was closed */
}

static bool connect_message(bh_pci_interrupt_t *interrupt, uint32_t cpu) {
    uint32_t irq = 0U, data = 0U;
    uint64_t address = 0U;
    if (interrupt->message == NULL || !hal_irq_message(cpu, &irq, &address, &data)) return false;
    if (bh_irq_register(irq, handle, interrupt, 0U, "pci", interrupt, NULL) != K_OK) return false;
    interrupt->message[0] = (uint32_t)address;
    interrupt->message[1] = (uint32_t)(address >> 32);
    interrupt->message[2] = data;
    interrupt->message[3] = 0U; /* not masked */
    interrupt->by_message = true;
    const uint16_t control = interrupt->device->msix_cap_offset + MSIX_CONTROL;
    pci_config_write16(interrupt->device, control,
                       (pci_config_read16(interrupt->device, control) | MSIX_CONTROL_ON) &
                           (uint16_t)~MSIX_CONTROL_MASK_ALL);
    return true;
}

/* Two drivers on different CPUs can route to the same one, and its registers hold several interrupts */
static spinlock_t g_route_lock;

static bool connect_pin(bh_pci_interrupt_t *interrupt, uint32_t cpu) {
    const uint32_t irq = pci_pin_irq(interrupt->device);
    if (irq == 0U ||
        bh_irq_register(irq, handle, interrupt, BH_IRQF_SHARED, "pci", interrupt, NULL) != K_OK) return false;
    spin_lock(&g_route_lock);
    const int status = hal_interrupt_route(irq, cpu);
    spin_unlock(&g_route_lock);
    return status == 0;
}

kstatus_t bh_pci_interrupt_notify(bh_pci_interrupt_t *interrupt, uint64_t endpoint) {
    hal_irq_state_t state;
    spin_lock_irqsave(&interrupt->lock, &state);
    if (!interrupt->connected) {
        interrupt->work.run = tell;
        const uint32_t cpu = bh_irq_cpu_for_device(hal_cpu_get_id());
        interrupt->connected = connect_message(interrupt, cpu) || connect_pin(interrupt, cpu);
    }
    if (!interrupt->connected) {
        spin_unlock_irqrestore(&interrupt->lock, state);
        return K_ERR_UNSUPPORTED;
    }
    interrupt->endpoint = endpoint;
    if (endpoint == 0U) interrupt->pending = false;
    const uint64_t now = take_receiver(interrupt);
    if (!interrupt->by_message) set_pin(interrupt->device, endpoint != 0U && now == 0U);
    spin_unlock_irqrestore(&interrupt->lock, state);
    if (now != 0U) ipc_endpoint_notify(now);
    return K_OK;
}
