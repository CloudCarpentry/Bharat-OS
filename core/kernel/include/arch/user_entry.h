#ifndef BHARAT_ARCH_USER_ENTRY_H
#define BHARAT_ARCH_USER_ENTRY_H

#include <stdbool.h>
#include <stdint.h>
#include "mm/aspace.h"
#include "trap.h"

/* How many registers arch_user_entry_copy() keeps. ARM32: 13 and 14 are SP and LR of the
 * program, and the last one is its PC. */
#if defined(__x86_64__)
#define ARCH_USER_ENTRY_REGISTERS 15U
#elif defined(__arm__)
#define ARCH_USER_ENTRY_REGISTERS 16U
#elif defined(__aarch64__) || (defined(__riscv) && __riscv_xlen == 64)
#define ARCH_USER_ENTRY_REGISTERS 31U
#endif

typedef struct arch_user_entry {
    uintptr_t entry_pc;
    uintptr_t user_sp;
    uintptr_t arg0;
    address_space_t *aspace;
    uint64_t flags;
#if defined(ARCH_USER_ENTRY_REGISTERS)
    bool has_registers; /* see arch_user_entry_copy() */
    uintptr_t registers[ARCH_USER_ENTRY_REGISTERS]; /* as in trap_frame_t */
#endif
} arch_user_entry_t;

kstatus_t arch_user_entry_prepare(
    arch_user_entry_t *out,
    address_space_t *aspace,
    uintptr_t entry_pc,
    uintptr_t user_sp,
    uintptr_t arg0);

/* For a thread that goes on where the calling one entered the kernel, with a copy of its
 * registers and another stack. Its system call returns 0. K_ERR_UNSUPPORTED on an architecture
 * that cannot do it yet. */
kstatus_t arch_user_entry_copy(
    arch_user_entry_t *out,
    address_space_t *aspace,
    const trap_frame_t *frame,
    uintptr_t user_sp);

/* True if the thread pointer is one of the copied registers. It is then set to *value, or stays
 * that of the parent without a value. False if it belongs to the thread, see
 * sched_give_thread_pointer(). */
bool arch_user_entry_set_thread_pointer(arch_user_entry_t *entry, const uintptr_t *value);

__attribute__((noreturn))
void arch_enter_user(const arch_user_entry_t *entry);

#endif // BHARAT_ARCH_USER_ENTRY_H
