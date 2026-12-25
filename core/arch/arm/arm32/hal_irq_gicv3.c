#include "hal/hal.h"
#include "hal/hal_boot.h"
#include "hal/hal_discovery.h"
#include "hal/hal_ipi.h"
#include "hal/hal_irq.h"
#include "hal/hal_timer.h"
#include "device/irq_domain.h"
#include <stddef.h>

/* GICv3, the interrupt controller of ARMv8-R boards such as those with a Cortex-R52. */
#define GICD_CTLR        0x0000U
#define GICD_IGROUPR     0x0080U
#define GICD_ISENABLER   0x0100U
#define GICD_ICENABLER   0x0180U
#define GICD_IPRIORITYR  0x0400U
#define GICD_IROUTER     0x6000U
#define GICD_CTLR_GRP1   (1U << 1)
#define GICD_CTLR_ARE    (1U << 4)

/* Each CPU has two frames; the second has the registers of its private interrupts at
 * the same offsets as the distributor has those of the shared ones. */
#define GICR_STRIDE      0x20000U
#define GICR_WAKER       0x0014U
#define GICR_PRIVATE     0x10000U
#define WAKER_SLEEP      (1U << 1)
#define WAKER_ASLEEP     (1U << 2)
#define WAKE_TIMEOUT_NS  10000000ULL

#define GIC_PMR_ALLOW    0xF0U
#define GIC_IRQ_PRIORITY 0xA0U
#define GIC_SGI_COUNT    16U
#define GIC_PRIVATE_IRQS 32U
#define GIC_SPURIOUS     1023U
#define GIC_FIRST_SPECIAL 1020U
#define GIC_MAX_CPUS     8U

static uintptr_t g_gicd; /* zero until a GICv3 has been found */
static uintptr_t g_gicr;

static inline volatile uint32_t *gic_reg(uintptr_t base, uint32_t offset) {
    return (volatile uint32_t *)(base + offset);
}

/* Where the group, enable and priority registers of an interrupt are */
static uintptr_t irq_frame(uint32_t irq) {
    return irq < GIC_PRIVATE_IRQS ? g_gicr + hal_cpu_get_id() * GICR_STRIDE + GICR_PRIVATE : g_gicd;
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
        if (discovery->irq_ctrls[i].type == IRQ_CTRL_GICV3 && discovery->irq_ctrls[i].aux_base != 0U) {
            g_gicd = (uintptr_t)discovery->irq_ctrls[i].base;
            g_gicr = (uintptr_t)discovery->irq_ctrls[i].aux_base;
        }
    }
    if (g_gicd == 0U) {
        hal_serial_write("  [IRQ] No GICv3 found; interrupts stay off\n");
        return;
    }
    *gic_reg(g_gicd, GICD_CTLR) = GICD_CTLR_ARE;
    *gic_reg(g_gicd, GICD_CTLR) = GICD_CTLR_ARE | GICD_CTLR_GRP1;
    hal_irq_init_cpu_local(hal_cpu_get_id());
}

int hal_interrupt_controller_init(void) {
    return g_gicd != 0U ? 0 : -1;
}

void hal_irq_init_cpu_local(uint32_t cpu_id) {
    if (g_gicd == 0U || cpu_id >= GIC_MAX_CPUS) {
        return;
    }
    uintptr_t gicr = g_gicr + cpu_id * GICR_STRIDE;
    *gic_reg(gicr, GICR_WAKER) &= ~WAKER_SLEEP;
    uint64_t limit = hal_timer_read_counter() +
                     hal_timer_read_freq() / (1000000000ULL / WAKE_TIMEOUT_NS);
    while ((*gic_reg(gicr, GICR_WAKER) & WAKER_ASLEEP) != 0U) {
        if (hal_timer_read_counter() > limit) {
            hal_serial_write("  [IRQ] The interrupt controller did not wake up\n");
            return;
        }
    }
    *gic_reg(gicr + GICR_PRIVATE, GICD_IGROUPR) = UINT32_MAX;

    __asm__ volatile(
        "mcr p15, 0, %0, c12, c12, 5\n\t" /* ICC_SRE: use these registers */
        "isb\n\t"
        "mcr p15, 0, %1, c4, c6, 0\n\t"   /* ICC_PMR */
        "mcr p15, 0, %2, c12, c12, 7\n\t" /* ICC_IGRPEN1 */
        "isb\n\t"
        :: "r"(7U), "r"(GIC_PMR_ALLOW), "r"(1U) : "memory");
}

int hal_irq_enable(uint32_t vector) {
    if (g_gicd == 0U || vector >= GIC_FIRST_SPECIAL) {
        return -1;
    }
    *gic_reg(irq_frame(vector), GICD_ISENABLER + (vector / 32U) * 4U) = 1U << (vector % 32U);
    return 0;
}

int hal_irq_disable(uint32_t vector) {
    if (g_gicd == 0U || vector >= GIC_FIRST_SPECIAL) {
        return -1;
    }
    *gic_reg(irq_frame(vector), GICD_ICENABLER + (vector / 32U) * 4U) = 1U << (vector % 32U);
    return 0;
}

/* A private interrupt always belongs to the calling CPU. */
int hal_interrupt_route(uint32_t irq, uint32_t target_core) {
    if (g_gicd == 0U || irq >= GIC_FIRST_SPECIAL || target_core >= GIC_MAX_CPUS) {
        return -1;
    }
    *(volatile uint8_t *)(irq_frame(irq) + GICD_IPRIORITYR + irq) = GIC_IRQ_PRIORITY;
    if (irq >= GIC_PRIVATE_IRQS) {
        *gic_reg(g_gicd, GICD_IGROUPR + (irq / 32U) * 4U) |= 1U << (irq % 32U);
        *gic_reg(g_gicd, GICD_IROUTER + irq * 8U) = target_core;
        *gic_reg(g_gicd, GICD_IROUTER + irq * 8U + 4U) = 0U;
    }
    return hal_irq_enable(irq);
}

uint32_t hal_interrupt_acknowledge(void) {
    if (g_gicd == 0U) {
        return GIC_SPURIOUS;
    }
    uint32_t iar;
    __asm__ volatile("mrc p15, 0, %0, c12, c12, 0\n\tdsb" : "=r"(iar) :: "memory"); /* ICC_IAR1 */
    return iar & 0xFFFFFFU;
}

uint32_t hal_irq_claim(void) {
    return hal_interrupt_acknowledge();
}

void hal_irq_eoi(uint32_t irq) {
    if (g_gicd != 0U && irq < GIC_FIRST_SPECIAL) {
        __asm__ volatile("mcr p15, 0, %0, c12, c12, 1\n\tisb" :: "r"(irq) : "memory"); /* ICC_EOIR1 */
    }
}

void hal_interrupt_end_of_interrupt(uint32_t irq) {
    hal_irq_eoi(irq);
}

void hal_ipi_init_cpu_local(uint32_t cpu_id) {
    if (g_gicd != 0U && cpu_id < GIC_MAX_CPUS) {
        *gic_reg(g_gicr + cpu_id * GICR_STRIDE + GICR_PRIVATE, GICD_ISENABLER) =
            (1U << GIC_SGI_COUNT) - 1U;
    }
}

/* The interrupt number is the hal_ipi_reason_t value. */
void hal_ipi_send(uint32_t target_cpu, hal_ipi_reason_t reason) {
    if (g_gicd == 0U || target_cpu >= GIC_MAX_CPUS || (uint32_t)reason >= GIC_SGI_COUNT) {
        return;
    }
    /* Everything written before the interrupt must be visible to its handler */
    __asm__ volatile("dsb ish\n\t"
                     "mcrr p15, 0, %0, %1, c12\n\t" /* ICC_SGI1R */
                     "isb"
                     :: "r"(((uint32_t)reason << 24) | (1U << target_cpu)), "r"(0U) : "memory");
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
