#include "exception_table.h"
#include <stddef.h>

extern const char __ex_table_start[];
extern const char __ex_table_end[];

const struct bh_exception_entry *exception_table_lookup(uintptr_t pc) {
    const struct bh_exception_entry *start = (const struct bh_exception_entry *)__ex_table_start;
    const struct bh_exception_entry *end = (const struct bh_exception_entry *)__ex_table_end;

    for (const struct bh_exception_entry *entry = start; entry < end; entry++) {
        if (ex_fault_pc(entry) == pc) {
            return entry;
        }
    }
    return NULL;
}

bool trap_try_exception_fixup(trap_frame_t *tf) {
    if (!tf) return false;

    // If trap is from userspace, it is never a kernel exception-table fixup
    if (tf->from_user) {
        return false;
    }

    uintptr_t pc = tf->pc;
    const struct bh_exception_entry *ex = exception_table_lookup(pc);
    if (!ex) {
        return false;
    }

    // An entry names one instruction, so its address already says whether the access
    // was a read or a write. The raw cause of the CPU does not say it in a common way.

    // Redirect the saved PC in the trap frame to the fixup handler
    tf->pc = ex_fixup_pc(ex);
    return true;
}
