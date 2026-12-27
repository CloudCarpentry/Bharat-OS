#include "arch/user_entry.h"
#include "kernel/status.h"
#include "mm/prot_domain.h"
#include "panic.h"
#include "arch/thread_pointer.h"

kstatus_t arch_user_entry_prepare(
    arch_user_entry_t *out,
    address_space_t *aspace,
    uintptr_t entry_pc,
    uintptr_t user_sp,
    uintptr_t arg0)
{
    if (!out || !aspace) return K_ERR_INVALID_ARG;
    if (entry_pc == 0 || user_sp == 0) return K_ERR_INVALID_ARG;

    // Check ARM alignment rules (EABI requires 8-byte aligned stack, PC must be 4-byte aligned for ARM, 2 for Thumb)
    // We assume ARM instruction set for entry PC for now.
    if ((user_sp & 0x7) != 0) return K_ERR_INVALID_ARG;

    out->entry_pc = entry_pc;
    out->user_sp = user_sp;
    out->arg0 = arg0;
    out->aspace = aspace;

    return K_OK;
}

__attribute__((noreturn))
void arch_enter_user(const arch_user_entry_t *entry) {
    if (!entry || !entry->aspace || !entry->aspace->prot_domain) {
        kernel_panic("arch_enter_user: invalid entry or aspace");
    }

    if (prot_domain_activate(entry->aspace->prot_domain) != K_OK) {
        kernel_panic("arch_enter_user: MPU/PMP protection activation failed");
    }

    uint32_t user_cpsr = 0x10; // USR mode (0b10000), IRQ and FIQ enabled (I=0, F=0)

    // Check if entry_pc is thumb
    if (entry->entry_pc & 1) {
        user_cpsr |= (1 << 5); // T bit
    }

    /* System mode shares SP and LR with user mode. The program finds nothing of the kernel
     * in its registers. */
    register uintptr_t r0 __asm__("r0") = entry->arg0;
    register uintptr_t r1 __asm__("r1") = entry->user_sp;
    register uintptr_t r2 __asm__("r2") = entry->entry_pc;
    register uint32_t r3 __asm__("r3") = user_cpsr;
    asm volatile(
        "cpsid if\n\t"            /* an interrupt would overwrite SPSR and LR */
        "msr spsr_cxsf, r3\n\t"
        "mov lr, r2\n\t"
        "cps #0x1F\n\t"
        "mov sp, r1\n\t"
        "mov lr, #0\n\t"
        "cps #0x13\n\t"
        "mov r1, #0\n\t"
        "mov r2, #0\n\t"
        "mov r3, #0\n\t"
        "mov r4, #0\n\t"
        "mov r5, #0\n\t"
        "mov r6, #0\n\t"
        "mov r7, #0\n\t"
        "mov r8, #0\n\t"
        "mov r9, #0\n\t"
        "mov r10, #0\n\t"
        "mov r11, #0\n\t"
        "mov r12, #0\n\t"
        "movs pc, lr\n\t"         /* return from exception to user mode */
        :
        : "r"(r0), "r"(r1), "r"(r2), "r"(r3)
        : "memory"
    );

    __builtin_unreachable();
}

/* A program reads TPIDRURO, which only the kernel can write. */
bool arch_thread_pointer_load(uintptr_t value) {
    __asm__ volatile("mcr p15, 0, %0, c13, c0, 3" : : "r"(value));
    return true;
}

uintptr_t arch_thread_pointer_save(uintptr_t loaded) { return loaded; }
