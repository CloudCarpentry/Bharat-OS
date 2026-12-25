#ifndef BHARAT_VM_CAP_DISPATCH_H
#define BHARAT_VM_CAP_DISPATCH_H
#include <stdint.h>
#include "kernel/status.h"
#include "capability.h"

kstatus_t vm_space_cap_invoke(uintptr_t cap_id, uintptr_t opcode,
                              uintptr_t request, uintptr_t result_address);

/* Serves BH_VM_OP_PROCESS_*. process_cap is a live process capability of the caller. */
kstatus_t vm_process_space_invoke(const capability_entry_t *process_cap, uintptr_t opcode,
                                  uintptr_t request, uintptr_t result_address);
#endif
