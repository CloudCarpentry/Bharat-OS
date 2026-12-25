#include "../include/riscv_priv.h"
#include "arch/context_switch.h"
#include <stddef.h>
#include <stdint.h>

/* context_switch.S: calls s1 with s0, then ends the thread. */
extern void riscv_thread_entry_stub(void);

void arch_prepare_initial_context_arg(cpu_context_t *ctx, arch_thread_entry_arg_t entry,
                                      void *arg0, uintptr_t stack_top) {
    if (!ctx) {
        return;
    }
    for (size_t i = 0; i < 16; ++i) {
        ctx->regs[i] = 0U;
    }
    ctx->regs[0] = (uintptr_t)arg0;  /* s0 */
    ctx->regs[1] = (uintptr_t)entry; /* s1 */

    /* regs[12] is the status register. A thread starts with interrupts on, whatever
     * its creator had. */
    uintptr_t status;
    __asm__ volatile("csrr %0, " RV_STATUS : "=r"(status));
    ctx->regs[12] = status | RV_STATUS_IE;

    ctx->pc = (uintptr_t)riscv_thread_entry_stub;
    ctx->sp = stack_top & ~(uintptr_t)0xF;
}

void arch_prepare_initial_context(cpu_context_t *ctx, void (*entry)(void), uint64_t stack_top) {
    arch_prepare_initial_context_arg(ctx, (arch_thread_entry_arg_t)(uintptr_t)entry, NULL,
                                     (uintptr_t)stack_top);
}
