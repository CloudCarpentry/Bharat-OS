#include "trap/syscall_regs.h"
#include "kernel/status.h"

/**
 * arm32 Syscall ABI:
 * - syscall instruction: svc #0
 * - syscall number: r7
 * - args: r0, r1, r2, r3, r4, r5
 * - return: r0
 */

bool arch_trap_status_interrupt_enabled(const trap_frame_t *frame) {
    if (!frame) return false;
    // ARM32: I (IRQ) bit is bit 7 in CPSR. It is masked when set to 1.
    return (frame->status & (1ULL << 7)) == 0;
}

bool arch_trap_is_syscall(const trap_frame_t *frame) {
    if (!frame) return false;
    /* The vector entry records the architectural SVC vector offset (0x08). */
    return frame->type == TRAP_TYPE_SYNC && frame->cause == 8U;
}

kstatus_t arch_trap_extract_syscall(const trap_frame_t *frame, bh_syscall_regs_t *out) {
    if (!frame || !out) return K_ERR_INVALID_ARG;

    out->nr = frame->gpr[7];
    out->arg[0] = frame->gpr[0];
    out->arg[1] = frame->gpr[1];
    out->arg[2] = frame->gpr[2];
    out->arg[3] = frame->gpr[3];
    out->arg[4] = frame->gpr[4];
    out->arg[5] = frame->gpr[5];

    return K_OK;
}

void arch_trap_set_syscall_return(trap_frame_t *frame, uintptr_t value) {
    if (!frame) return;
    frame->gpr[0] = value;
}

uintptr_t arch_trap_get_syscall_return(const trap_frame_t *frame) { return frame->gpr[0]; }

#define ARM32_CPSR_THUMB (1U << 5)
#define ARM32_CPSR_USER 0x10U
/* NZCVQ, IT, GE and T. The rest is user mode with interrupts on. */
#define ARM32_CPSR_PROGRAM 0xFE0FFC20U

void arch_trap_repeat_syscall(trap_frame_t *frame, uintptr_t value) {
    frame->gpr[0] = value;
    frame->pc -= (frame->status & ARM32_CPSR_THUMB) != 0U ? 2U : 4U;
}

bool arch_trap_accept_registers(trap_frame_t *frame) {
    frame->status = (frame->status & ARM32_CPSR_PROGRAM) | ARM32_CPSR_USER;
    frame->pc &= (frame->status & ARM32_CPSR_THUMB) != 0U ? ~(uintptr_t)1U : ~(uintptr_t)3U;
    frame->gpr[13] = frame->sp; /* trap_entry.S loads this one */
    return true;
}
