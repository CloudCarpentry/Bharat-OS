#ifndef BHARAT_ARCH_USER_ENTRY_H
#define BHARAT_ARCH_USER_ENTRY_H

#include <stdbool.h>
#include <stdint.h>
#include "mm/aspace.h"
#include "trap.h"

typedef struct arch_user_entry {
    uintptr_t entry_pc;
    uintptr_t user_sp;
    uintptr_t arg0;
    address_space_t *aspace;
    uint64_t flags;
#if defined(__x86_64__)
    bool has_registers; /* see arch_user_entry_copy() */
    uintptr_t registers[15]; /* as in trap_frame_t */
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

__attribute__((noreturn))
void arch_enter_user(const arch_user_entry_t *entry);

#endif // BHARAT_ARCH_USER_ENTRY_H
