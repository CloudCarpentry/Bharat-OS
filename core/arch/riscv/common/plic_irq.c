/* The interrupts of a RISC-V CPU: those of its devices come from the PLIC, see HAL_PLIC_IRQ_BASE */
#include "hal/hal_irq.h"
#include "device/irq_domain.h"
#include "hal/hal.h"
#include "hart_smp.h"
#include "../include/riscv_priv.h"

/* Default to QEMU virt unless overridden by board configuration */
#ifndef BHARAT_RISCV_PLIC_SOURCES
#define BHARAT_RISCV_PLIC_SOURCES 96U
#endif
#ifndef BHARAT_RISCV_PLIC_BASE
#define BHARAT_RISCV_PLIC_BASE 0x0c000000UL
#endif
#define PLIC_SOURCES BHARAT_RISCV_PLIC_SOURCES
#define PLIC_BASE BHARAT_RISCV_PLIC_BASE
#define PLIC_PRIORITY(source) (PLIC_BASE + (source) * 4U)
#define PLIC_ENABLE(context, source) (PLIC_BASE + 0x2000U + (context) * 0x80U + (source) / 32U * 4U)
#define PLIC_THRESHOLD(context) (PLIC_BASE + 0x200000U + (context) * 0x1000U)
#define PLIC_CLAIM(context) (PLIC_THRESHOLD(context) + 4U)

static volatile uint32_t *plic(unsigned long address) { return (volatile uint32_t *)address; }

static uint32_t context_of(uint32_t cpu) { return (uint32_t)RV_PLIC_CONTEXT(riscv_cpu_to_hart(cpu)); }

/* 0 is no source */
static uint32_t source_of(uint32_t irq) {
    return irq > HAL_PLIC_IRQ_BASE && irq < HAL_PLIC_IRQ_BASE + PLIC_SOURCES
               ? irq - HAL_PLIC_IRQ_BASE : 0U;
}

void hal_irq_init_boot(void) {
    hal_irq_generic_init_boot();
    irq_domain_t *root = irq_domain_create("plic-root", 0, HAL_PLIC_IRQ_BASE + PLIC_SOURCES, NULL);
    if (root) {
        for (uint32_t i = 0; i < HAL_PLIC_IRQ_BASE + PLIC_SOURCES; i++) {
            irq_domain_map(root, i, i);
        }
        irq_domain_set_default(root);
    }
    hal_irq_init_cpu_local(hal_cpu_get_id());
#if __riscv_xlen == 64
    hal_serial_write("BHARAT_IRQ:ROOT_DOMAIN=READY arch=riscv64\n");
#endif
}

void hal_irq_init_cpu_local(uint32_t cpu_id) {
    *plic(PLIC_THRESHOLD(context_of(cpu_id))) = 0U;
    __asm__ volatile("csrs " RV_IE ", %0" : : "r"(1UL << RV_IRQ_DEVICE));
}

int hal_interrupt_controller_init(void) { return 0; }

/* Each CPU has its own bits, and only that CPU changes them after hal_interrupt_route() */
static void set_enabled(uint32_t cpu, uint32_t source, bool enabled) {
    volatile uint32_t *word = plic(PLIC_ENABLE(context_of(cpu), source));
    const uint32_t bit = 1U << (source % 32U);
    *word = enabled ? *word | bit : *word & ~bit;
}

int hal_irq_enable(uint32_t irq) { return hal_interrupt_route(irq, hal_cpu_get_id()); }

int hal_irq_disable(uint32_t irq) {
    const uint32_t source = source_of(irq);
    if (source == 0U) return -1;
    set_enabled(hal_cpu_get_id(), source, false);
    return 0;
}

int hal_interrupt_route(uint32_t irq, uint32_t target_core) {
    const uint32_t source = source_of(irq);
    if (source == 0U) return -1;
    *plic(PLIC_PRIORITY(source)) = 1U;
    set_enabled(target_core, source, true);
    return 0;
}

/* HAL_PLIC_IRQ_BASE: another CPU was faster, or the device has stopped asking */
uint32_t hal_irq_claim(void) {
    return HAL_PLIC_IRQ_BASE + *plic(PLIC_CLAIM(context_of(hal_cpu_get_id())));
}

uint32_t hal_interrupt_get_active_irq(uint64_t hw_cause) {
    const unsigned long is_interrupt = 1UL << (__riscv_xlen - 1);
    const uint32_t cause = (uint32_t)((unsigned long)hw_cause & ~is_interrupt);
    return cause == RV_IRQ_DEVICE ? hal_irq_claim() : cause;
}

uint32_t hal_interrupt_acknowledge(void) { return hal_irq_claim(); }

void hal_irq_eoi(uint32_t irq) {
    const uint32_t source = source_of(irq);
    if (source != 0U) *plic(PLIC_CLAIM(context_of(hal_cpu_get_id()))) = source;
}

void hal_interrupt_end_of_interrupt(uint32_t irq) { hal_irq_eoi(irq); }
