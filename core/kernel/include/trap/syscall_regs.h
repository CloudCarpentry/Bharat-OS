#ifndef BHARAT_SYSCALL_REGS_H
#define BHARAT_SYSCALL_REGS_H

#include <stdint.h>
#include <stdbool.h>
#include "trap.h"
#include "kernel/status.h"
#include "bh_personality.h"

typedef struct bh_syscall_regs {
    uintptr_t nr;
    uintptr_t arg[6];
} bh_syscall_regs_t;

typedef bh_personality_kind_t bh_personality_id_t;

typedef struct bh_syscall_ctx {
    struct bh_thread *thread;
    struct bh_process *process;
    bh_personality_id_t personality;
    bh_syscall_regs_t regs;
    const struct bh_syscall_meta *desc;
    trap_frame_t *frame; /* all registers of the program, for a call that copies or replaces them */
} bh_syscall_ctx_t;

bool arch_trap_is_syscall(const trap_frame_t *frame);
bool arch_trap_status_interrupt_enabled(const trap_frame_t *frame);
kstatus_t arch_trap_extract_syscall(const trap_frame_t *frame, bh_syscall_regs_t *out);
void arch_trap_set_syscall_return(trap_frame_t *frame, uintptr_t value);

/* The register that gets the result. Before the call it holds something of the program: the
 * number of the call or its first argument. */
uintptr_t arch_trap_get_syscall_return(const trap_frame_t *frame);
/* After a system call: lets the program make it once more, with that in the register */
void arch_trap_repeat_syscall(trap_frame_t *frame, uintptr_t value);
/* The frame has registers that the program chose, all of them. Corrects what a program must not
 * choose, and has the CPU load them all. False if the CPU could not continue there. */
bool arch_trap_accept_registers(trap_frame_t *frame);

#endif /* BHARAT_SYSCALL_REGS_H */
