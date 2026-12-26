#ifndef BHARAT_VM_CAP_INTERNAL_H
#define BHARAT_VM_CAP_INTERNAL_H

#include <stdbool.h>
#include "capability.h"
#include "capability/cap_access.h"
#include "mm/aspace.h"
#include <bharat/uapi/system/vmm.h>

/* Shared by the operations on address space and on process capabilities. All of them run
 * on the CPU that owns the address space. */

/* Checks a request that was copied from the user. has_range: it names pages to change. */
kstatus_t vm_request_check(const bh_vm_request_t *req, bool has_range);

/* K_OK if the address space can be used, and the range of the request is inside it. */
kstatus_t vm_request_check_space(const bh_vm_request_t *req, const address_space_t *aspace);

/* Maps memory that cap, a capability in table, names. The mapping ends when cap does.
 * req->address is then the address of the mapping, which only an MPU build may change. */
kstatus_t vm_map_memory(capability_table_t *table, uint32_t cap, address_space_t *aspace,
                        bh_vm_request_t *req);

/* BH_VM_PROT_* as VM_PROT_*, for a program */
uint32_t vm_prot_from_uapi(uint64_t protection);

/* The region with exactly the range of the request, or NULL */
vm_region_t *vm_exact_region(address_space_t *aspace, const bh_vm_request_t *req);

/* The region must match the request exactly. */
kstatus_t vm_protect_mapped_region(address_space_t *aspace, const bh_vm_request_t *req);

/* Fills out with the region that holds req->address. */
kstatus_t vm_query_region(address_space_t *aspace, const bh_vm_request_t *req,
                          bh_vm_result_t *out);

/* cap_access_t.end of every mapping that vm_map_memory() made */
kstatus_t vm_end_mapped_region(cap_access_t *access);

#endif /* BHARAT_VM_CAP_INTERNAL_H */
