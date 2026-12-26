#include "mm/vm_cap_dispatch.h"
#include "vm_cap_internal.h"
#include "capability.h"
#include "capability/cap_access.h"
#include "sched/sched.h"
#include "hal/hal.h"
#include "hal/hal_pt.h"
#include "syscall/usercopy.h"
#include "trap/syscall_status.h"
#include "mm/aspace.h"
#include "mm/prot_domain.h"
#include "mm/mpu_user_window.h"
#include "mm/tlb.h"
#include "mm/vm_mapping.h"
#include <bharat/uapi/system/vmm.h>

/* Weak fallbacks so standalone unit tests that only link vm_cap_dispatch.c
 * can override or fall back cleanly without pulling the full MM subsystem. */
kstatus_t __attribute__((weak)) cap_validate_and_pin(capability_table_t *table,
                                                     const cap_validation_request_t *req,
                                                     capability_entry_t *out_entry,
                                                     uint32_t *out_pinned_slot) {
    if (!out_pinned_slot) return K_ERR_INVALID_ARG;
    *out_pinned_slot = 0U;
    return cap_validate_ex(table, req, out_entry);
}

void __attribute__((weak)) cap_unpin(capability_table_t *table, uint32_t pinned_slot) {
    (void)table;
    (void)pinned_slot;
}

int __attribute__((weak)) aspace_region_reserve(address_space_t *aspace,
                                                uintptr_t base,
                                                size_t length,
                                                uint32_t prot,
                                                uint32_t map_flags,
                                                vm_inherit_t inherit,
                                                vm_region_t **out_region) {
    (void)aspace; (void)base; (void)length; (void)prot; (void)map_flags; (void)inherit; (void)out_region;
    return K_ERR_UNSUPPORTED;
}

int __attribute__((weak)) aspace_region_detach(address_space_t *aspace, uintptr_t base) {
    (void)aspace; (void)base;
    return K_ERR_UNSUPPORTED;
}

vm_region_t * __attribute__((weak)) aspace_lookup_region(address_space_t *aspace, uintptr_t va) {
    (void)aspace; (void)va;
    return NULL;
}

int __attribute__((weak)) prot_domain_map_region(prot_domain_t *domain,
                                                 uintptr_t vaddr,
                                                 uintptr_t paddr,
                                                 size_t size,
                                                 uint32_t flags) {
    (void)domain; (void)vaddr; (void)paddr; (void)size; (void)flags;
    return K_ERR_UNSUPPORTED;
}

int __attribute__((weak)) prot_domain_unmap_region(prot_domain_t *domain,
                                                   uintptr_t vaddr,
                                                   size_t size) {
    (void)domain; (void)vaddr; (void)size;
    return K_ERR_UNSUPPORTED;
}

int __attribute__((weak)) prot_domain_protect_region(prot_domain_t *domain,
                                                     uintptr_t vaddr,
                                                     size_t size,
                                                     uint32_t flags) {
    (void)domain; (void)vaddr; (void)size; (void)flags;
    return K_ERR_UNSUPPORTED;
}

int __attribute__((weak)) prot_domain_query_region(prot_domain_t *domain,
                                                   uintptr_t vaddr,
                                                   uintptr_t *paddr,
                                                   uint32_t *flags) {
    (void)domain; (void)vaddr; (void)paddr; (void)flags;
    return K_ERR_UNSUPPORTED;
}

/* Removes a region that BH_VM_OP_MAP made, on request or because the memory
 * capability behind it is revoked. The region stays reserved until no CPU can use
 * the old translation. */
kstatus_t vm_end_mapped_region(cap_access_t *access) {
    address_space_t *aspace = access->object;
    uintptr_t base = (uintptr_t)access->address;
    size_t length = (size_t)access->length;
    if (!access->unmapped) {
        int status = prot_domain_unmap_region(aspace->prot_domain, base, length);
        if (status != K_OK) return (kstatus_t)status;
        access->unmapped = true;
    }
    if (tlb_invalidate_all(aspace, base, length, TLB_INV_RANGE) != 0) return K_ERR_TIMEOUT;
    (void)aspace_region_detach(aspace, base);
    return K_OK;
}

kstatus_t vm_request_check(const bh_vm_request_t *req, bool has_range) {
    if (req->version != BH_VM_ABI_VERSION || req->struct_size != sizeof(*req) ||
        req->reserved || req->profile > 3 || req->timing_class > 3 ||
        (req->protection & ~(BH_VM_PROT_READ | BH_VM_PROT_WRITE | BH_VM_PROT_EXEC))) {
        return K_ERR_INVALID_ARG;
    }
    if ((req->protection & (BH_VM_PROT_WRITE | BH_VM_PROT_EXEC)) ==
        (BH_VM_PROT_WRITE | BH_VM_PROT_EXEC)) {
        return K_ERR_VM_PROT;
    }
    if (req->address > UINTPTR_MAX || req->length > (uint64_t)(size_t)-1 ||
        req->length > UINTPTR_MAX - req->address ||
        req->length > UINT64_MAX - req->backing_offset) {
        return K_ERR_OVERFLOW;
    }
    if (!has_range) return K_OK;
    if (!req->length) return K_ERR_INVALID_ARG;
    if ((req->address | req->length | req->backing_offset) & (PAGE_SIZE - 1U)) {
        return K_ERR_ALIGNMENT;
    }
    return K_OK;
}

#if defined(BHARAT_PROFILE_MPU_ONLY) || defined(PROFILE_MPU_ONLY)
#define VM_ADDRESS_IS_FIXED true
/* Region protection does not translate addresses, so the memory decides where it is */
static kstatus_t vm_place(bh_vm_request_t *req, uintptr_t physical) {
    if (!mpu_user_window_holds(physical, (size_t)req->length)) return K_ERR_CAP_DENIED;
    if (req->address != 0U && req->address != physical) return K_ERR_INVALID_ARG;
    req->address = physical;
    return K_OK;
}
#else
#define VM_ADDRESS_IS_FIXED false
static kstatus_t vm_place(bh_vm_request_t *req, uintptr_t physical) {
    (void)req;
    (void)physical;
    return K_OK;
}
#endif

uint32_t vm_prot_from_uapi(uint64_t uapi_prot) {
    uint32_t vm_prot = VM_PROT_USER;
    if (uapi_prot & BH_VM_PROT_READ) vm_prot |= VM_PROT_READ;
    if (uapi_prot & BH_VM_PROT_WRITE) vm_prot |= VM_PROT_WRITE;
    if (uapi_prot & BH_VM_PROT_EXEC) vm_prot |= VM_PROT_EXEC;
    return vm_prot;
}

static uint64_t vm_prot_to_uapi_prot(uint32_t vm_prot) {
    uint64_t uapi_prot = 0U;
    if (vm_prot & VM_PROT_READ) uapi_prot |= BH_VM_PROT_READ;
    if (vm_prot & VM_PROT_WRITE) uapi_prot |= BH_VM_PROT_WRITE;
    if (vm_prot & VM_PROT_EXEC) uapi_prot |= BH_VM_PROT_EXEC;
    return uapi_prot;
}

static kstatus_t vm_space_usable(const address_space_t *aspace) {
    if (aspace->state == ASPACE_STATE_DYING || aspace->state == ASPACE_STATE_DESTROYED ||
        aspace->state == ASPACE_STATE_POISONED) {
        return K_ERR_BAD_STATE;
    }
    return aspace->prot_domain ? K_OK : K_ERR_UNSUPPORTED;
}

kstatus_t vm_request_check_space(const bh_vm_request_t *req, const address_space_t *aspace) {
    kstatus_t status = vm_space_usable(aspace);
    if (status != K_OK) return status;
    /* Shared memory is outside the program's own block, see vm_place() */
    if (VM_ADDRESS_IS_FIXED) return K_OK;
    if (req->address < aspace->user_base ||
        (aspace->user_limit != 0U && req->address + req->length > aspace->user_limit + 1ULL)) {
        return K_ERR_INVALID_ARG;
    }
    return K_OK;
}

/* The kernel has mappings of its own in the address range of a program */
static bool vm_range_is_mapped(const address_space_t *aspace, uintptr_t base, size_t length) {
    for (size_t offset = 0; offset < length; offset += PAGE_SIZE) {
        uintptr_t physical = 0U;
        uint32_t prot = 0U;
        if (prot_domain_query_region(aspace->prot_domain, base + offset, &physical, &prot) == K_OK)
            return true;
    }
    return false;
}

static uint32_t region_page_flags(const vm_region_t *region) {
    uint32_t flags = region->prot;
    if ((region->region_flags & VM_REGION_FLAG_UNCACHED) != 0U) flags |= HAL_PT_FLAG_NOCACHE;
    if ((region->region_flags & VM_REGION_FLAG_DEVICE) != 0U) flags |= HAL_PT_FLAG_DEVICE;
    return flags;
}

/* cap is pinned */
static kstatus_t vm_map_pinned_memory(capability_table_t *table, uint32_t pinned_slot,
                                      const capability_entry_t *memory,
                                      address_space_t *aspace, bh_vm_request_t *req) {
    /* Only CAP_TYPE_MEMORY stores a physical base in object_ref. For HMEM it is
     * a kernel pointer, which must never be mapped into user space. */
    if (memory->type != CAP_TYPE_MEMORY) return K_ERR_CAP_WRONG_TYPE;
    if (memory->object_ref == 0U) return K_ERR_CAP_INVALID;

    uint64_t size = PAGE_SIZE;
    if (memory->scope_id != 0U) {
        size = memory->scope_id;
    } else if (memory->flags != 0U) {
        size = memory->flags;
    }
    if (req->backing_offset > size || req->length > size - req->backing_offset) {
        return K_ERR_OVERFLOW;
    }
    const bool read_only = cap_memory_is_read_only(memory);
    if (read_only && (req->protection & BH_VM_PROT_WRITE) != 0U) return K_ERR_CAP_DENIED;

    const uintptr_t physical = (uintptr_t)(memory->object_ref + req->backing_offset);
    const kstatus_t placed = vm_place(req, physical);
    if (placed != K_OK) return placed;
    const uintptr_t base = (uintptr_t)req->address;
    const size_t length = (size_t)req->length;
    const uint32_t vm_prot = vm_prot_from_uapi(req->protection);
    vm_region_t *region = NULL;
    int reserved = aspace_region_reserve(aspace, base, length, vm_prot, VM_MAP_FIXED,
                                         VM_INHERIT_NONE, &region);
    if (reserved != K_OK) return (kstatus_t)reserved;
    if (read_only) region->region_flags |= VM_REGION_FLAG_READ_ONLY;
    if (cap_memory_is_uncached(memory)) region->region_flags |= VM_REGION_FLAG_UNCACHED;
    if (cap_memory_is_device(memory)) region->region_flags |= VM_REGION_FLAG_DEVICE;

    cap_access_t access = {.end = vm_end_mapped_region, .object = aspace,
                           .address = req->address, .length = req->length};
    kstatus_t status = cap_access_begin(table, pinned_slot, &access);
    if (status == K_OK) {
        const bool replaces = vm_range_is_mapped(aspace, base, length);
        status = (kstatus_t)prot_domain_map_region(
            aspace->prot_domain, base, physical, length, region_page_flags(region));
        if (status != K_OK) {
            cap_access_cancel(aspace, req->address, req->length);
        } else if (replaces &&
                   tlb_invalidate_all(aspace, base, length, TLB_INV_RANGE) != 0) {
            /* A CPU that remembers the kernel's mapping would write to other memory. The
             * mapping goes when the capability does, which can be repeated. */
            return K_ERR_TIMEOUT;
        }
    }
    if (status != K_OK) (void)aspace_region_detach(aspace, base);
    return status;
}

kstatus_t vm_map_memory(capability_table_t *table, uint32_t cap, address_space_t *aspace,
                        bh_vm_request_t *req) {
    if (!bh_cap_is_valid_encoding(cap)) return K_ERR_CAP_INVALID;
    cap_validation_request_t validation = {
        .cap_id = cap,
        .expected_object_type = CAP_TYPE_NONE,
        .required_rights = CAP_RIGHT_MEMORY_MAP,
        .requester_pid = table->owner_pid,
        .expected_generation = bh_cap_generation(cap)
    };
    capability_entry_t memory;
    uint32_t pinned_slot = 0U;
    kstatus_t status = cap_validate_and_pin(table, &validation, &memory, &pinned_slot);
    if (status != K_OK) return status;
    status = vm_map_pinned_memory(table, pinned_slot, &memory, aspace, req);
    cap_unpin(table, pinned_slot);
    return status;
}

vm_region_t *vm_exact_region(address_space_t *aspace, const bh_vm_request_t *req) {
    vm_region_t *region = aspace_lookup_region(aspace, (uintptr_t)req->address);
    return region && region->base == (uintptr_t)req->address &&
           region->length == (size_t)req->length ? region : NULL;
}

kstatus_t vm_protect_mapped_region(address_space_t *aspace, const bh_vm_request_t *req) {
    vm_region_t *region = vm_exact_region(aspace, req);
    if (!region) return K_ERR_VM_UNMAPPED;
    if ((region->region_flags & VM_REGION_FLAG_READ_ONLY) != 0U &&
        (req->protection & BH_VM_PROT_WRITE) != 0U) return K_ERR_CAP_DENIED;
    const uint32_t vm_prot = vm_prot_from_uapi(req->protection);
    const uint32_t before = region->prot;
    region->prot = vm_prot;
    int status = prot_domain_protect_region(aspace->prot_domain, region->base,
                                            region->length, region_page_flags(region));
    if (status != K_OK) {
        region->prot = before;
        return (kstatus_t)status;
    }
    /* A right that was taken away must not live on in a TLB. */
    return tlb_invalidate_all(aspace, region->base, region->length, TLB_INV_RANGE) == 0
               ? K_OK : K_ERR_TIMEOUT;
}

kstatus_t vm_query_region(address_space_t *aspace, const bh_vm_request_t *req,
                          bh_vm_result_t *out) {
    vm_region_t *region = aspace_lookup_region(aspace, (uintptr_t)req->address);
    if (!region) return K_ERR_VM_UNMAPPED;
    uintptr_t physical = 0U;
    uint32_t vm_prot = 0U;
    if ((region->region_flags & VM_REGION_FLAG_CLOSING) != 0U) return K_ERR_VM_UNMAPPED;
    if ((region->region_flags & VM_REGION_FLAG_DEMAND) == 0U) {
        int status = prot_domain_query_region(aspace->prot_domain, (uintptr_t)req->address,
                                              &physical, &vm_prot);
        if (status != K_OK) return (kstatus_t)status;
    }
    *out = (bh_vm_result_t){.address = region->base, .length = region->length,
                            .protection = vm_prot_to_uapi_prot(region->prot)};
    return K_OK;
}

#if !defined(BHARAT_PROFILE_MPU_ONLY) && !defined(PROFILE_MPU_ONLY)
static kstatus_t vm_copy_result(uintptr_t destination, bh_vm_result_t *result) {
    result->version = BH_VM_ABI_VERSION;
    result->struct_size = sizeof(*result);
    return bh_status_to_kstatus(
        bh_copy_to_user((void *)destination, result, sizeof(*result)));
}

/* The new space belongs to this CPU and to the holder of the capability. */
static kstatus_t vm_space_create_for(capability_table_t *table, const bh_vm_request_t *req,
                                     uintptr_t result_address) {
    if (req->profile != BH_VM_PROFILE_MMU && req->profile != BH_VM_PROFILE_MMU_MULTI_CPU) {
        return K_ERR_UNSUPPORTED;
    }
    if (result_address == 0U) return K_ERR_INVALID_ARG;

    address_space_t *aspace = NULL;
    int status = aspace_create(&aspace, 0U);
    if (status != K_OK) return (kstatus_t)status;
    aspace->timing_class = req->timing_class;
    status = aspace_set_account(aspace, table->account);
    if (status != K_OK) {
        (void)aspace_destroy(aspace);
        return (kstatus_t)status;
    }

    bh_vm_result_t result = {0};
    if (cap_table_grant(table, CAP_TYPE_VM_SPACE, (uint64_t)(uintptr_t)aspace,
                        CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_UNMAP |
                            CAP_RIGHT_VMM_MANAGE | CAP_RIGHT_QUERY,
                        &result.space_cap) != 0) {
        (void)aspace_destroy(aspace);
        return K_ERR_NO_RESOURCES;
    }
    kstatus_t copied = vm_copy_result(result_address, &result);
    if (copied != K_OK) {
        (void)cap_table_revoke(table, result.space_cap);
        (void)aspace_destroy(aspace);
    }
    return copied;
}

static kstatus_t vm_space_destroy_for(capability_table_t *table, uint32_t cap_id,
                                      address_space_t *aspace) {
    if (aspace_get_active_mask(aspace) != 0U) return K_ERR_BUSY;
    /* Only this step can fail, and then the capability must stay usable to retry. */
    kstatus_t status = cap_access_end_object(aspace);
    if (status != K_OK) return status;
    if (cap_table_revoke(table, cap_id) != 0) return K_ERR_BAD_STATE;
    return (kstatus_t)aspace_destroy(aspace);
}
#endif

kstatus_t vm_space_cap_invoke(uintptr_t cap_id, uintptr_t opcode,
                              uintptr_t request, uintptr_t result_address) {
    bh_process_t *caller = sched_current_process();
    if (!caller || !caller->security_sandbox_ctx || cap_id > UINT32_MAX ||
        !bh_cap_is_valid_encoding((uint32_t)cap_id)) return K_ERR_CAP_INVALID;
    capability_table_t *table = caller->security_sandbox_ctx;
    if (table->owner_pid != caller->process_id ||
        table->owner_core != hal_cpu_get_id()) return K_ERR_CAP_OWNERSHIP;

    cap_rights_mask_t rights;
    switch (opcode) {
    case BH_VM_OP_CREATE: rights = CAP_RIGHT_RESOURCE_ALLOC; break;
    case BH_VM_OP_DESTROY: rights = CAP_RIGHT_VMM_MANAGE; break;
    case BH_VM_OP_MAP: rights = CAP_RIGHT_MEMORY_MAP; break;
    case BH_VM_OP_UNMAP: rights = CAP_RIGHT_MEMORY_UNMAP; break;
    case BH_VM_OP_PROTECT: rights = CAP_RIGHT_VMM_MANAGE; break;
    case BH_VM_OP_QUERY: rights = CAP_RIGHT_QUERY; break;
    default: return K_ERR_UNSUPPORTED;
    }
    cap_validation_request_t validation = {
        .cap_id = (uint32_t)cap_id,
        .expected_object_type = opcode == BH_VM_OP_CREATE ? CAP_TYPE_PROCESS : CAP_TYPE_VM_SPACE,
        .required_rights = rights,
        .requester_pid = caller->process_id,
        .expected_generation = bh_cap_generation((uint32_t)cap_id)
    };
    capability_entry_t entry;
    uint32_t pinned_slot = 0U;
    kstatus_t status = cap_validate_and_pin(table, &validation, &entry, &pinned_slot);
    if (status != K_OK) return status;

    if (opcode == BH_VM_OP_CREATE && entry.object_ref != (uint64_t)(uintptr_t)caller) {
        cap_unpin(table, pinned_slot);
        return K_ERR_CAP_OWNERSHIP;
    }
    if (result_address != 0U && opcode != BH_VM_OP_CREATE && opcode != BH_VM_OP_QUERY) {
        cap_unpin(table, pinned_slot);
        return K_ERR_INVALID_ARG;
    }
    bh_vm_request_t req;
    bh_status_t copy = bh_copy_from_user(&req, (const void *)request, sizeof(req));
    if (copy != BH_OK) {
        cap_unpin(table, pinned_slot);
        return bh_status_to_kstatus(copy);
    }
    status = vm_request_check(&req, opcode == BH_VM_OP_MAP || opcode == BH_VM_OP_UNMAP ||
                                        opcode == BH_VM_OP_PROTECT);
    if (status != K_OK) {
        cap_unpin(table, pinned_slot);
        return status;
    }

#if defined(BHARAT_PROFILE_MPU_ONLY) || defined(PROFILE_MPU_ONLY)
    cap_unpin(table, pinned_slot);
    return K_ERR_UNSUPPORTED;
#else
    if (opcode == BH_VM_OP_CREATE) {
        cap_unpin(table, pinned_slot);
        return vm_space_create_for(table, &req, result_address);
    }
    if (entry.object_ref == 0U) {
        cap_unpin(table, pinned_slot);
        return K_ERR_UNSUPPORTED;
    }

    address_space_t *aspace = (address_space_t *)(uintptr_t)entry.object_ref;
    if (aspace->owner_core_id != hal_cpu_get_id()) {
        cap_unpin(table, pinned_slot);
        return K_ERR_CAP_OWNERSHIP;
    }
    if (opcode == BH_VM_OP_DESTROY) {
        status = vm_space_usable(aspace);
        cap_unpin(table, pinned_slot);
        return status == K_OK ? vm_space_destroy_for(table, (uint32_t)cap_id, aspace) : status;
    }
    status = vm_request_check_space(&req, aspace);
    if (status != K_OK) {
        cap_unpin(table, pinned_slot);
        return status;
    }

    if (opcode == BH_VM_OP_MAP) {
        status = vm_map_memory(table, req.backing_cap, aspace, &req);
        cap_unpin(table, pinned_slot);
        return status;
    }

    if (opcode == BH_VM_OP_UNMAP) {
        if (!vm_exact_region(aspace, &req)) {
            cap_unpin(table, pinned_slot);
            return K_ERR_VM_UNMAPPED;
        }
        status = cap_access_end(aspace, req.address, req.length);
        if (status == K_ERR_NOT_FOUND) {
            /* Not made by BH_VM_OP_MAP, for example a part of the program image */
            cap_access_t access = {.object = aspace, .address = req.address,
                                   .length = req.length};
            status = vm_end_mapped_region(&access);
        }
        cap_unpin(table, pinned_slot);
        return status;
    }

    if (opcode == BH_VM_OP_PROTECT) {
        status = vm_protect_mapped_region(aspace, &req);
        cap_unpin(table, pinned_slot);
        return status;
    }

    if (opcode == BH_VM_OP_QUERY) {
        bh_vm_result_t result = {0};
        status = vm_query_region(aspace, &req, &result);
        cap_unpin(table, pinned_slot);
        if (status != K_OK || result_address == 0U) return status;
        return vm_copy_result(result_address, &result);
    }

    cap_unpin(table, pinned_slot);
    return K_ERR_UNSUPPORTED;
#endif
}
