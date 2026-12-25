#include "hal/hal.h"
#include "hal/hal_boot.h"
#include "hal/hal_discovery.h"
#include "hal/hal_ipi.h"
#include "hal/hal_irq.h"
#include "device/irq_domain.h"
#include <stddef.h>

/* GICv2, the interrupt controller of ARMv7-A boards. */
#define GICD_CTLR        0x000U
#define GICD_ISENABLER   0x100U
#define GICD_ICENABLER   0x180U
#define GICD_IPRIORITYR  0x400U
#define GICD_ITARGETSR   0x800U
#define GICD_SGIR        0xF00U
#define GICC_CTLR        0x000U
#define GICC_PMR         0x004U
#define GICC_IAR         0x00CU
#define GICC_EOIR        0x010U

#define GIC_PMR_ALLOW    0xF0U
#define GIC_IRQ_PRIORITY 0xA0U
#define GIC_SGI_COUNT    16U
#define GIC_PRIVATE_IRQS 32U
#define GIC_SPURIOUS     1023U
#define GIC_FIRST_SPECIAL 1020U
#define GIC_MAX_CPUS     8U

static uintptr_t g_gicd; /* zero until a GICv2 has been found */
static uintptr_t g_gicc;

/* The end of a cross-core interrupt needs the sender's CPU number back. */
static uint32_t g_active_iar[GIC_MAX_CPUS];

static inline volatile uint32_t *gic_reg(uintptr_t base, uint32_t offset) {
    return (volatile uint32_t *)(base + offset);
}

static inline volatile uint8_t *gicd_byte(uint32_t offset) {
    return (volatile uint8_t *)(g_gicd + offset);
}

void hal_irq_init_boot(void) {
    hal_irq_generic_init_boot();

    irq_domain_t *root = irq_domain_create("arm32-root", 0, 256, NULL);
    if (root) {
        for (uint32_t i = 0; i < 256U; i++) { /* Bounded by HAL_MAX_IRQS (256) */
            irq_domain_map(root, i, i);
        }
        irq_domain_set_default(root);
    }

    const system_discovery_t *discovery = hal_get_system_discovery();
    for (uint32_t i = 0; i < discovery->irq_ctrl_count; i++) {
        if (discovery->irq_ctrls[i].type == IRQ_CTRL_GICV2 && discovery->irq_ctrls[i].aux_base != 0U) {
            g_gicd = (uintptr_t)discovery->irq_ctrls[i].base;
            g_gicc = (uintptr_t)discovery->irq_ctrls[i].aux_base;
        }
    }
    if (g_gicd == 0U) {
        hal_serial_write("  [IRQ] No GICv2 found; interrupts stay off\n");
        return;
    }
    *gic_reg(g_gicd, GICD_CTLR) = 1U;
    hal_irq_init_cpu_local(hal_cpu_get_id());
}

int hal_interrupt_controller_init(void) {
    return g_gicd != 0U ? 0 : -1;
}

void hal_irq_init_cpu_local(uint32_t cpu_id) {
    (void)cpu_id; /* the CPU interface is banked */
    if (g_gicd != 0U) {
        *gic_reg(g_gicc, GICC_PMR) = GIC_PMR_ALLOW;
        *gic_reg(g_gicc, GICC_CTLR) = 1U;
    }
}

int hal_irq_enable(uint32_t vector) {
    if (g_gicd == 0U || vector >= GIC_FIRST_SPECIAL) {
        return -1;
    }
    *gic_reg(g_gicd, GICD_ISENABLER + (vector / 32U) * 4U) = 1U << (vector % 32U);
    return 0;
}

int hal_irq_disable(uint32_t vector) {
    if (g_gicd == 0U || vector >= GIC_FIRST_SPECIAL) {
        return -1;
    }
    *gic_reg(g_gicd, GICD_ICENABLER + (vector / 32U) * 4U) = 1U << (vector % 32U);
    return 0;
}

int hal_interrupt_route(uint32_t irq, uint32_t target_core) {
    if (g_gicd == 0U || irq >= GIC_FIRST_SPECIAL || target_core >= GIC_MAX_CPUS) {
        return -1;
    }
    *gicd_byte(GICD_IPRIORITYR + irq) = GIC_IRQ_PRIORITY;
    if (irq >= GIC_PRIVATE_IRQS) {
        *gicd_byte(GICD_ITARGETSR + irq) = (uint8_t)(1U << target_core);
    }
    return hal_irq_enable(irq);
}

uint32_t hal_interrupt_acknowledge(void) {
    if (g_gicd == 0U) {
        return GIC_SPURIOUS;
    }
    uint32_t iar = *gic_reg(g_gicc, GICC_IAR);
    uint32_t cpu_id = hal_cpu_get_id();
    if (cpu_id < GIC_MAX_CPUS) {
        g_active_iar[cpu_id] = iar;
    }
    return iar & 0x3FFU;
}

uint32_t hal_irq_claim(void) {
    return hal_interrupt_acknowledge();
}

void hal_irq_eoi(uint32_t irq) {
    if (g_gicd == 0U || irq >= GIC_FIRST_SPECIAL) {
        return;
    }
    uint32_t cpu_id = hal_cpu_get_id();
    if (irq < GIC_SGI_COUNT && cpu_id < GIC_MAX_CPUS) {
        irq = g_active_iar[cpu_id];
    }
    *gic_reg(g_gicc, GICC_EOIR) = irq;
}

void hal_interrupt_end_of_interrupt(uint32_t irq) {
    hal_irq_eoi(irq);
}

void hal_ipi_init_cpu_local(uint32_t cpu_id) {
    (void)cpu_id;
    if (g_gicd != 0U) {
        *gic_reg(g_gicd, GICD_ISENABLER) = (1U << GIC_SGI_COUNT) - 1U; /* banked */
    }
}

/* The interrupt number is the hal_ipi_reason_t value. */
void hal_ipi_send(uint32_t target_cpu, hal_ipi_reason_t reason) {
    if (g_gicd == 0U || target_cpu >= GIC_MAX_CPUS || (uint32_t)reason >= GIC_SGI_COUNT) {
        return;
    }
    /* Everything written before the interrupt must be visible to its handler */
    __asm__ volatile("dsb ish" ::: "memory");
    *gic_reg(g_gicd, GICD_SGIR) = (1U << (16U + target_cpu)) | (uint32_t)reason;
}

void hal_ipi_broadcast(uint64_t mask, hal_ipi_reason_t reason) {
    for (uint32_t cpu = 0U; cpu < GIC_MAX_CPUS; ++cpu) {
        if ((mask & (1ULL << cpu)) != 0U) {
            hal_ipi_send(cpu, reason);
        }
    }
}

bool hal_irq_is_ipi(uint32_t hwirq, hal_ipi_reason_t *reason) {
    if (hwirq >= GIC_SGI_COUNT) {
        return false;
    }
    *reason = (hal_ipi_reason_t)hwirq;
    return true;
}

void hal_send_ipi_payload(uint32_t target_core, uint64_t payload) {
    (void)payload; /* the command itself waits in the target's queue */
    hal_ipi_send(target_core, HAL_IPI_RESCHEDULE);
}

void hal_core_notify(uint32_t target_core, uint64_t payload_or_reason) {
    hal_send_ipi_payload(target_core, payload_or_reason);
}
