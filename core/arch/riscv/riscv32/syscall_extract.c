#include "trap/syscall_regs.h"
#include "kernel/status.h"
#include "../include/riscv_priv.h"

/**
 * riscv32 Syscall ABI:
 * - syscall instruction: ecall
 * - syscall number: a7 (x17)
 * - args: a0-a5 (x10-x15)
 * - return: a0 (x10)
 */

bool arch_trap_status_interrupt_enabled(const trap_frame_t *frame) {
    if (!frame) return false;
    return (frame->status & RV_STATUS_PIE) != 0;
}

bool arch_trap_is_syscall(const trap_frame_t *frame) {
    if (!frame) return false;
    // On RISC-V, syscall is an ECALL instruction which usually has a specific cause
    // 8: Environment call from U-mode
    return (frame->cause == 8);
}

kstatus_t arch_trap_extract_syscall(const trap_frame_t *frame, bh_syscall_regs_t *out) {
    if (!frame || !out) return K_ERR_INVALID_ARG;

    /* trap_entry.S stores x1 at gpr[0], so architectural xN is gpr[N-1]. */
    out->nr = frame->gpr[16];
    out->arg[0] = frame->gpr[9];
    out->arg[1] = frame->gpr[10];
    out->arg[2] = frame->gpr[11];
    out->arg[3] = frame->gpr[12];
    out->arg[4] = frame->gpr[13];
    out->arg[5] = frame->gpr[14];

    return K_OK;
}

void arch_trap_set_syscall_return(trap_frame_t *frame, uintptr_t value) {
    if (!frame) return;
    frame->gpr[9] = value;
}

uintptr_t arch_trap_get_syscall_return(const trap_frame_t *frame) { return frame->gpr[9]; }

void arch_trap_repeat_syscall(trap_frame_t *frame, uintptr_t value) {
    frame->gpr[9] = value;
    frame->pc -= 4U;
}

bool arch_trap_accept_registers(trap_frame_t *frame) {
    frame->pc &= ~(uintptr_t)1U;
    frame->gpr[1] = frame->sp;
    return true;
}
