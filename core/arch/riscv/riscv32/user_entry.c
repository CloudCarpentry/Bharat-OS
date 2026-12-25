#include "arch/user_entry.h"
#include "kernel/status.h"
#include "mm/prot_domain.h"
#include "panic.h"
#include "bharat/cpu_local.h"
#include "../include/riscv_priv.h"


#define SSTATUS_SUM (1 << 18)

kstatus_t arch_user_entry_prepare(
    arch_user_entry_t *out,
    address_space_t *aspace,
    uintptr_t entry_pc,
    uintptr_t user_sp,
    uintptr_t arg0)
{
    if (!out || !aspace) return K_ERR_INVALID_ARG;
    if (entry_pc == 0 || user_sp == 0) return K_ERR_INVALID_ARG;
    if ((user_sp & 0xF) != 0) return K_ERR_INVALID_ARG; // RISC-V ABI requires 16-byte aligned stack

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

    /* An interrupt after the scratch register holds the kernel stack would look like
     * a trap from user mode, so keep them off until the return enables them. */
    uint32_t status;
    asm volatile("csrrci %0, " RV_STATUS ", %1" : "=r"(status) : "K"(RV_STATUS_IE) : "memory");
    status &= ~(uint32_t)(RV_STATUS_IE | RV_STATUS_PP_MASK | SSTATUS_SUM);
    status |= RV_STATUS_PIE;

    extern uint32_t hal_cpu_get_id(void);
    uint32_t core = hal_cpu_get_id();
    uint32_t kstack = (uint32_t)g_cpu_locals[core].kernel_stack;
    /* trap_entry.S finds the CPU-local pointer here */
    *(uintptr_t *)(uintptr_t)(kstack - 16U) = (uintptr_t)arch_cpu_local_ptr();
    asm volatile("csrw " RV_SCRATCH ", %0" :: "r"(kstack));

    asm volatile(
        "csrw " RV_STATUS ", %0\n\t"
        "csrw " RV_EPC ", %1\n\t"
        "mv sp, %2\n\t"
        "mv a0, %3\n\t"
        RV_XRET "\n\t"
        :
        : "r"(status), "r"(entry->entry_pc), "r"(entry->user_sp), "r"(entry->arg0)
        : "a0", "memory"
    );

    __builtin_unreachable();
}
