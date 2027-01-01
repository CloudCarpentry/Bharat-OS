#include "mm/vm_cap_dispatch.h"
#include "vm_cap_internal.h"
#include "mm/demand_region.h"
#include "mm/tlb.h"
#include "mm/vm_mapping.h"
#include "hal/hal.h"
#include "sched/sched.h"
#include "syscall/usercopy.h"
#include "trap/syscall_status.h"

/*
 * BH_VM_OP_PROCESS_*: changes the address space of a program through a capability to that
 * program. A program lends this power by sending its own process capability with only the
 * memory rights.
 *
 * The address space belongs to the program's home CPU, so the caller's thread goes there.
 * The program's CSpace gets a copy of the memory capability that keeps the mapping. All
 * records of the mapping are therefore on that one CPU. The mapping ends when the memory
 * is taken back anywhere above that copy, and when the program ends.
 */
static kstatus_t map_here(bh_process_t *process, const bh_cap_locator_t *memory,
                          bh_vm_request_t *req, bh_vm_result_t *result) {
    capability_table_t *table = process->security_sandbox_ctx;
    uint32_t copy = 0U;
    kstatus_t status = bh_cap_transfer_install(memory, table, CAP_RIGHT_MEMORY_MAP, &copy);
    if (status != K_OK) return status;
    status = vm_map_memory(table, copy, process->addr_space, req);
    if (status != K_OK) {
        (void)cap_table_revoke(table, copy);
        return status;
    }
    /* Another CPU that runs a thread of the program may remember that nothing was here. */
    if ((aspace_get_active_mask(process->addr_space) & ~(1ULL << hal_cpu_get_id())) != 0U)
        (void)tlb_invalidate_all(process->addr_space, (uintptr_t)req->address,
                                 (size_t)req->length, TLB_INV_RANGE);
    *result = (bh_vm_result_t){.address = req->address, .length = req->length,
                               .protection = req->protection};
    return K_OK;
}

/* What a program may ask for. The kernel can then always read the memory to look for it. */
static bool private_protection_ok(uint64_t protection) {
    return (protection & ~BH_VM_PROT_WRITE) == BH_VM_PROT_READ;
}

static kstatus_t reserve_here(address_space_t *aspace, const bh_vm_request_t *req,
                              bh_vm_result_t *result) {
    kstatus_t status = demand_region_reserve(aspace, (uintptr_t)req->address,
                                             (size_t)req->length,
                                             vm_prot_from_uapi(req->protection), VM_MAP_FIXED,
                                             VM_INHERIT_NONE, NULL);
    if (status != K_OK) return status;
    *result = (bh_vm_result_t){.address = req->address, .length = req->length,
                               .protection = req->protection};
    return K_OK;
}

/* A region that reserve_here() made, or that a Linux program has from mmap() or brk() */
static kstatus_t private_op_here(address_space_t *aspace, uintptr_t opcode,
                                 const bh_vm_request_t *req, bh_vm_result_t *result) {
    if (opcode == BH_VM_OP_PROCESS_QUERY) return vm_query_region(aspace, req, result);
    vm_region_t *region = vm_exact_region(aspace, req);
    if (!region) return K_ERR_VM_UNMAPPED;
    if (opcode == BH_VM_OP_PROCESS_PROTECT) {
        return private_protection_ok(req->protection)
                   ? demand_region_protect(aspace, region, vm_prot_from_uapi(req->protection))
                   : K_ERR_VM_PROT;
    }
    kstatus_t status = demand_region_close(aspace, region);
    return status == K_OK ? (kstatus_t)aspace_region_detach(aspace, region->base) : status;
}

/* The program's image and stack are not mappings of this kind, so nobody can change them. */
static kstatus_t process_op_here(bh_process_t *process, uintptr_t opcode,
                                 const bh_cap_locator_t *memory, bh_vm_request_t *req,
                                 bh_vm_result_t *result) {
    address_space_t *aspace = process->addr_space;
    if (!aspace || !process->security_sandbox_ctx) return K_ERR_BAD_STATE;
    kstatus_t status = vm_request_check_space(req, aspace);
    if (status != K_OK) return status;
    if (opcode == BH_VM_OP_PROCESS_MAP) return map_here(process, memory, req, result);
    if (opcode == BH_VM_OP_PROCESS_RESERVE) return reserve_here(aspace, req, result);
    const vm_region_t *region = aspace_lookup_region(aspace, (uintptr_t)req->address);
    if (region && (region->region_flags & VM_REGION_FLAG_DEMAND) != 0U)
        return private_op_here(aspace, opcode, req, result);

    uint32_t copy = 0U;
    status = cap_access_find(aspace, req->address, vm_end_mapped_region,
                             process->security_sandbox_ctx, &copy);
    if (status != K_OK) return K_ERR_VM_UNMAPPED;
    if (opcode == BH_VM_OP_PROCESS_QUERY) return vm_query_region(aspace, req, result);
    if (opcode == BH_VM_OP_PROCESS_PROTECT) return vm_protect_mapped_region(aspace, req);

    /* An earlier attempt may have removed the pages already, and failed after that. */
    if (!vm_exact_region(aspace, req)) return K_ERR_VM_UNMAPPED;
    return cap_table_revoke(process->security_sandbox_ctx, copy) == 0 ? K_OK : K_ERR_TIMEOUT;
}

kstatus_t vm_process_space_invoke(const capability_entry_t *process_cap, uintptr_t opcode,
                                  uintptr_t request, uintptr_t result_address) {
    bh_process_t *caller = sched_current_process();
    if (!caller || !caller->security_sandbox_ctx) return K_ERR_CAP_INVALID;

    bh_process_t *process = (bh_process_t *)(uintptr_t)process_cap->object_ref;
    if (!process) return K_ERR_CAP_STALE;
    /* The process exists as long as the capability, so its id can be read here. */
    const uint64_t process_id = process->process_id;

    cap_rights_mask_t rights;
    switch (opcode) {
    case BH_VM_OP_PROCESS_MAP:
    case BH_VM_OP_PROCESS_RESERVE:
    case BH_VM_OP_PROCESS_PROTECT: rights = CAP_RIGHT_MEMORY_MAP; break;
    case BH_VM_OP_PROCESS_UNMAP: rights = CAP_RIGHT_MEMORY_UNMAP; break;
    case BH_VM_OP_PROCESS_QUERY: rights = CAP_RIGHT_QUERY; break;
    default: return K_ERR_UNSUPPORTED;
    }
    if ((process_cap->rights & rights) != rights) return K_ERR_CAP_DENIED;
    if (result_address != 0U) {
        if (opcode != BH_VM_OP_PROCESS_QUERY && opcode != BH_VM_OP_PROCESS_MAP &&
            opcode != BH_VM_OP_PROCESS_RESERVE)
            return K_ERR_INVALID_ARG;
        /* Before anything is mapped */
        bh_status_t writable = bh_user_range_validate((void *)result_address,
                                                      sizeof(bh_vm_result_t), BH_USER_ACCESS_WRITE);
        if (writable != BH_OK) return bh_status_to_kstatus(writable);
    }

    bh_vm_request_t req;
    bh_status_t copied = bh_copy_from_user(&req, (const void *)request, sizeof(req));
    if (copied != BH_OK) return bh_status_to_kstatus(copied);
    kstatus_t status = vm_request_check(&req, opcode != BH_VM_OP_PROCESS_QUERY);
    if (status != K_OK) return status;
    if (opcode == BH_VM_OP_PROCESS_RESERVE &&
        (req.backing_cap != 0U || req.backing_offset != 0U ||
         !private_protection_ok(req.protection))) return K_ERR_INVALID_ARG;

    bh_cap_locator_t memory = {0};
    if (opcode == BH_VM_OP_PROCESS_MAP) {
        capability_entry_t entry;
        if (cap_table_lookup(caller->security_sandbox_ctx, req.backing_cap, CAP_TYPE_MEMORY,
                             CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DELEGATE, &entry) != 0)
            return K_ERR_CAP_DENIED;
        status = bh_cap_transfer_capture(caller->security_sandbox_ctx, req.backing_cap,
                                         CAP_RIGHT_MEMORY_MAP, &memory);
        if (status != K_OK) return status;
    }

    const uint32_t home = hal_cpu_get_id();
    const uint32_t owner = process_cap->owner_core;
    if (owner != home) {
        status = sched_visit_cpu(owner);
        if (status != K_OK) return status;
    }
    bh_vm_result_t result = {0};
    /* A program pauses in changes of its own memory. Who changes that of another one does not,
     * because that one may end meanwhile, so it waits before it looks. */
    const uint32_t begun = process == caller ? aspace_begin_change(process->addr_space) : 0U;
    while (process != caller && process_is_here(process, process_id) && process->addr_space &&
           process->addr_space->changer) sched_sleep(1U);
    /* It may have been reaped, and its slot reused, while the caller came here. */
    status = process_is_here(process, process_id)
                 ? process_op_here(process, opcode, &memory, &req, &result)
                 : K_ERR_CAP_STALE;
    if (process == caller) aspace_end_change(process->addr_space, begun);
    if (owner != home) (void)sched_visit_cpu(home);

    if (status != K_OK || result_address == 0U) return status;
    result.version = BH_VM_ABI_VERSION;
    result.struct_size = sizeof(result);
    return bh_status_to_kstatus(
        bh_copy_to_user((void *)result_address, &result, sizeof(result)));
}
