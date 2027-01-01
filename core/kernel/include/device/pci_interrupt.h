#ifndef BHARAT_DEVICE_PCI_INTERRUPT_H
#define BHARAT_DEVICE_PCI_INTERRUPT_H

#include <stdbool.h>
#include <stdint.h>
#include "device/pci.h"
#include "kernel/status.h"
#include "sched/sched.h"
#include "spinlock.h"

/* The interrupt of a device whose driver is a program. The kernel does not know what the device
 * wants. It only tells the program, once for each time that the program asks. */
typedef struct {
    sched_irq_work_t work; /* first */
    pci_device_t *device;
    volatile uint32_t *message; /* the first entry of the MSI-X table, or NULL */
    bool connected;             /* an interrupt reaches the kernel, as a message or by a pin */
    bool by_message;
    spinlock_t lock;
    uint64_t endpoint; /* under lock: who is to be told, or 0 */
    bool pending;      /* under lock: it came, and nobody was told */
} bh_pci_interrupt_t;

/* Once at boot. registers_bar is the one that the program will be able to write. */
void bh_pci_interrupt_init(bh_pci_interrupt_t *interrupt, pci_device_t *device,
                           uint32_t registers_bar);

/* Serves BH_DEVICE_OP_NOTIFY_INTERRUPT. endpoint: the object that a capability refers to, or 0.
 * The interrupt will come to the CPU that calls this first. */
kstatus_t bh_pci_interrupt_notify(bh_pci_interrupt_t *interrupt, uint64_t endpoint);

#endif
