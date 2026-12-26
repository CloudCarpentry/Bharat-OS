#ifndef BHARAT_MM_FAULT_H
#define BHARAT_MM_FAULT_H

#include <stdint.h>

#include "aspace.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VM_FAULT_READ = 1u << 0,
    VM_FAULT_WRITE = 1u << 1,
    VM_FAULT_EXEC = 1u << 2,
    VM_FAULT_USER = 1u << 3,
} vm_fault_access_t;

typedef enum {
    VM_FAULT_RESOLVED = 0,
    VM_FAULT_RETRY = 1,
    VM_FAULT_KILL = 2,
    VM_FAULT_PANIC = 3,
} vm_fault_result_t;

typedef struct {
    vm_address_space_t *aspace;
    uint64_t fault_addr;
    uint32_t access;
    uint32_t arch_code;
} vm_fault_event_t;

vm_fault_result_t vm_handle_fault(const vm_fault_event_t *event);

/* Whether pages of the region can be missing until somebody touches them */
static inline bool vm_region_is_filled_on_touch(const vm_region_t *region) {
    return (region->region_flags & VM_REGION_FLAG_DEMAND) != 0U || region->object != NULL;
}

/* Supplies the missing pages from first to last, all in this region, before the kernel uses
 * them. access: VM_PROT_* bits. Only on the CPU that owns the address space. */
kstatus_t vm_fill_range(address_space_t *aspace, vm_region_t *region, uintptr_t first,
                        uintptr_t last, uint32_t access);

/* A program, or the kernel for a program, could not reach vaddr. access: vm_fault_access_t
 * bits, or 0 if the hardware does not tell. Returns 0 if the access can be repeated. */
int vmm_handle_user_fault(address_space_t *aspace, virt_addr_t vaddr, uint32_t access);

#ifdef __cplusplus
}
#endif

#endif // BHARAT_MM_FAULT_H
