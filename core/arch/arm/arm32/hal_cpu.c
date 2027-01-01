#include "hal/hal.h"
#include "hal/hal_irq.h"
#include "secure_boot.h"
#include "trap_api.h"
#include <stdint.h>
#include "hal/hal_internal.h"

void hal_cpu_init(void) {
    extern uint8_t vector_table_arm32[];
    uintptr_t vector_base = (uintptr_t)vector_table_arm32;
    __asm__ volatile(
        "mcr p15, 0, %0, c12, c0, 0\n"
        "isb\n"
        :: "r"(vector_base) : "memory");
    extern void arm32_fp_state_init_cpu(void);
    arm32_fp_state_init_cpu();
}

bool hal_cpu_is_syscall(const void *trap_frame) {
    (void)trap_frame;
    return false;
}

/* The vector offset that trap_entry.S records as the cause */
enum { ARM32_UNDEFINED = 4U, ARM32_PREFETCH_ABORT = 12U, ARM32_DATA_ABORT = 16U };

static bool is_sync_cause(const trap_frame_t *frame, uint32_t cause) {
    return frame && frame->type == TRAP_TYPE_SYNC && frame->cause == cause;
}

bool hal_cpu_is_page_fault(const void *trap_frame) {
    return is_sync_cause(trap_frame, ARM32_PREFETCH_ABORT) ||
           is_sync_cause(trap_frame, ARM32_DATA_ABORT);
}

bool hal_cpu_is_access_fault(const void *trap_frame) {
    (void)trap_frame;
    return false;
}

bool hal_cpu_is_fp_simd_fault(const void *trap_frame) {
    (void)trap_frame;
    return false;
}

/* The two formats of the fault status registers have other codes for the same thing */
static bool is_fault_status(uint32_t status, uint32_t short_code, uint32_t long_code) {
    const bool is_long = (status & (1U << 9)) != 0U;
    return is_long ? (status & 0x3FU) == long_code : (status & 0x40FU) == short_code;
}

trap_class_t hal_cpu_program_error(const void *trap_frame) {
    uint32_t status;
    if (is_sync_cause(trap_frame, ARM32_UNDEFINED)) return TRAP_CLASS_ILLEGAL_INSTR;
    if (is_sync_cause(trap_frame, ARM32_DATA_ABORT)) {
        __asm__ volatile("mrc p15, 0, %0, c5, c0, 0" : "=r"(status)); /* DFSR */
        if (is_fault_status(status, 0x1U, 0x21U)) return TRAP_CLASS_ALIGNMENT;
    } else if (is_sync_cause(trap_frame, ARM32_PREFETCH_ABORT)) {
        __asm__ volatile("mrc p15, 0, %0, c5, c0, 1" : "=r"(status)); /* IFSR */
        if (is_fault_status(status, 0x2U, 0x22U)) return TRAP_CLASS_BREAKPOINT;
    }
    return TRAP_CLASS_GENERAL_FAULT;
}

uint32_t hal_interrupt_get_active_irq(uint64_t hw_cause) {
    (void)hw_cause;
    return hal_interrupt_acknowledge();
}

uint64_t hal_irq_timer_vector(void) {
    return 30U; // Physical timer of the ARM generic timer, a per-CPU interrupt
}

bh_fault_access_t hal_cpu_get_fault_access(const void *trap_frame) {
    if (is_sync_cause(trap_frame, ARM32_PREFETCH_ABORT)) return BH_FAULT_ACCESS_EXECUTE;
    if (!is_sync_cause(trap_frame, ARM32_DATA_ABORT)) return BH_FAULT_ACCESS_UNKNOWN;
    uint32_t dfsr;
    __asm__ volatile("mrc p15, 0, %0, c5, c0, 0" : "=r"(dfsr));
    /* WnR is also set for cache maintenance (CM), which only needs to read */
    const bool write = (dfsr & (1U << 11)) != 0U && (dfsr & (1U << 13)) == 0U;
    return write ? BH_FAULT_ACCESS_WRITE : BH_FAULT_ACCESS_READ;
}

/* Valid until the next abort on this CPU, so trap entry reads it first. */
uint64_t hal_cpu_get_fault_address(const void *trap_frame) {
    uint32_t address = 0U;
    if (is_sync_cause(trap_frame, ARM32_DATA_ABORT)) {
        __asm__ volatile("mrc p15, 0, %0, c6, c0, 0" : "=r"(address)); /* DFAR */
    } else if (is_sync_cause(trap_frame, ARM32_PREFETCH_ABORT)) {
        __asm__ volatile("mrc p15, 0, %0, c6, c0, 2" : "=r"(address)); /* IFAR */
    }
    return address;
}

void hal_init(void) {
    hal_cpu_init();
    arch_discover_hw_caps();
}

void hal_cpu_halt(void) {
    /* An interrupt ends the wait even while it is masked. */
    __asm__ volatile("dsb\n\twfi" ::: "memory");
}

void hal_cpu_enable_interrupts(void) {
    __asm__ volatile("cpsie if" ::: "memory");
}

void hal_cpu_disable_interrupts(void) {
    __asm__ volatile("cpsid if" ::: "memory");
}

hal_irq_state_t hal_irq_save_disable(void) {
    hal_irq_state_t state;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid if" : "=r"(state) :: "memory");
    return state;
}
void hal_irq_restore(hal_irq_state_t state) {
    __asm__ volatile("msr cpsr_c, %0" :: "r"(state) : "memory");
}

uint32_t hal_cpu_get_id(void) {
    uint32_t mpidr;
    __asm__ volatile("mrc p15, 0, %0, c0, c0, 5" : "=r"(mpidr));
    return mpidr & 0xFFU;
}

void hal_core_poll_event(void) {}
void hal_cpu_dump_trap_frame(const void *trap_frame) { (void)trap_frame; }
void hal_cpu_dump_state(void) {}
int hal_secure_boot_arch_check(const bharat_boot_policy_t *policy) {
    if (!policy) {
        return -1;
    }
    return 0;
}

void *__aeabi_read_tp(void) {
    return 0;
}

void hal_cpu_write_back_code(const void *start, size_t size) {
    uint32_t ctr;
    __asm__ volatile("mrc p15, 0, %0, c0, c0, 1" : "=r"(ctr));
    uintptr_t line = (uintptr_t)4U << ((ctr >> 16) & 0xFU);
    uintptr_t end = (uintptr_t)start + size;
    for (uintptr_t addr = (uintptr_t)start & ~(line - 1U); addr < end; addr += line) {
        __asm__ volatile("mcr p15, 0, %0, c7, c11, 1" :: "r"(addr) : "memory"); /* DCCMVAU */
    }
}

void hal_cpu_publish_code(bool in_use) {
    (void)in_use; /* this reaches the caches of all CPUs */
    __asm__ volatile(
        "dsb\n"
        "mcr p15, 0, %0, c7, c1, 0\n" /* ICIALLUIS */
        "dsb\n"
        "isb\n"
        :: "r"(0) : "memory");
}
