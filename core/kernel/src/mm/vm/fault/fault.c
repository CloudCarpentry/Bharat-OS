#include "../../../../include/mm.h"
#include "../../../../include/mm/aspace.h"
#include "../../../../include/mm/vm_object.h"
#include "../../../../include/mm/pmm.h"
#include "../../../../include/hal/hal_pt.h"
#include "../../../../include/hal/hal_tlb.h"
#include "../../../../include/mm/vm_mapping.h"
#include "../../../../include/mm/tlb.h"
#include "../../../../include/kernel.h"
#include "../../../../include/hal/hal_pt.h"

// VM Fault Engine: Core page fault dispatcher and handler

typedef enum {
    FAULT_STATE_INIT = 0,
    FAULT_STATE_LOOKUP,
    FAULT_STATE_CHECK_PERM,
    FAULT_STATE_OBJECT_RESOLVE,
    FAULT_STATE_BACKEND_REPAIR,
    FAULT_STATE_TLB_SYNC,
    FAULT_STATE_SUCCESS,
    FAULT_STATE_ERROR
} fault_state_t;

#include "../../../../include/mm/fault.h"
#include "../../../../include/mm/mem_account.h"

typedef struct {
    address_space_t *aspace;
    virt_addr_t fault_addr;
    uint32_t fault_flags;

    vm_region_t *region;
    vm_object_t *object;
    phys_addr_t paddr;
    uint32_t page_flags;
    int error_code;
} fault_ctx_t;

/*
 * A fault on a page that is already mapped is a protection violation, not a
 * demand fault. Without copy-on-write support it must not be "repaired": the
 * object would supply a fresh page and drop the contents of the mapped one.
 */
static bool fault_page_is_mapped(const address_space_t *aspace, virt_addr_t fault_addr) {
    if (!active_hal_pt->query_page) {
        return false;
    }
    virt_addr_t page = fault_addr & ~(virt_addr_t)(PAGE_SIZE - 1U);
    phys_addr_t paddr = 0;
    uint32_t flags = 0;
    return active_hal_pt->query_page(aspace->root_pt, page, &paddr, &flags) == 0;
}

vm_fault_result_t vm_handle_fault(const vm_fault_event_t *event) {
    if (!event || !event->aspace || !active_hal_pt) {
        return VM_FAULT_KILL;
    }

    // Reject faults on DYING or DESTROYED address spaces
    if (event->aspace->state == ASPACE_STATE_DYING || event->aspace->state == ASPACE_STATE_DESTROYED) {
        return VM_FAULT_KILL;
    }

    fault_ctx_t ctx = {
        .aspace = event->aspace,
        .fault_addr = event->fault_addr,
        .fault_flags = event->access,
        .region = NULL,
        .object = NULL,
        .paddr = 0,
        .page_flags = 0,
        .error_code = 0
    };

    fault_state_t state = FAULT_STATE_INIT;

    while (state != FAULT_STATE_SUCCESS && state != FAULT_STATE_ERROR) {
        switch (state) {
            case FAULT_STATE_INIT:
                state = FAULT_STATE_LOOKUP;
                break;

            case FAULT_STATE_LOOKUP:
                ctx.region = aspace_lookup_region(ctx.aspace, ctx.fault_addr);
                if (!ctx.region) {
                    ctx.error_code = VM_FAULT_SIGSEGV;
                    state = FAULT_STATE_ERROR;
                } else {
                    state = FAULT_STATE_CHECK_PERM;
                }
                break;

            case FAULT_STATE_CHECK_PERM:
                /* region->prot holds VM_PROT_* bits; it is too narrow for CAP_RIGHT_WRITE. */
                if ((ctx.fault_flags & VM_FAULT_READ) && !(ctx.region->prot & VM_PROT_READ)) {
                    ctx.error_code = -2; // Read permission fault
                    state = FAULT_STATE_ERROR;
                } else if ((ctx.fault_flags & VM_FAULT_WRITE) && !(ctx.region->prot & VM_PROT_WRITE)) {
                    ctx.error_code = -2; // Permission fault
                    state = FAULT_STATE_ERROR;
                } else if ((ctx.fault_flags & VM_FAULT_EXEC) && !(ctx.region->prot & VM_PROT_EXEC)) {
                    ctx.error_code = -2; // Execute permission fault
                    state = FAULT_STATE_ERROR;
                } else if (fault_page_is_mapped(ctx.aspace, ctx.fault_addr)) {
                    ctx.error_code = -2; // Protection fault on a present page
                    state = FAULT_STATE_ERROR;
                } else {
                    state = FAULT_STATE_OBJECT_RESOLVE;
                }
                break;

            case FAULT_STATE_OBJECT_RESOLVE:
                ctx.object = ctx.region->object;
                if (!ctx.object || !ctx.object->ops || !ctx.object->ops->fault) {
                    ctx.error_code = VM_FAULT_SIGBUS;
                    state = FAULT_STATE_ERROR;
                } else {
                    /* A page that was mapped stays charged, because nothing frees it yet either */
                    if (ctx.object->kind != VM_OBJECT_DEVICE &&
                        mem_account_charge(ctx.aspace->account, PAGE_SIZE) != K_OK) {
                        ctx.error_code = VM_FAULT_OOM;
                        state = FAULT_STATE_ERROR;
                        break;
                    }
                    int res = ctx.object->ops->fault(ctx.object, ctx.region, ctx.fault_addr, ctx.fault_flags, &ctx.paddr, &ctx.page_flags);
                    if (res != VM_FAULT_HANDLED) {
                        if (ctx.object->kind != VM_OBJECT_DEVICE)
                            mem_account_uncharge(ctx.aspace->account, PAGE_SIZE);
                        ctx.error_code = res;
                        state = FAULT_STATE_ERROR;
                    } else {
                        state = FAULT_STATE_BACKEND_REPAIR;
                    }
                }
                break;

            case FAULT_STATE_BACKEND_REPAIR: {
                uint32_t pt_flags = HAL_PT_FLAG_USER | HAL_PT_FLAG_READ;
                if (ctx.page_flags & VM_PROT_WRITE) pt_flags |= HAL_PT_FLAG_WRITE;
                if (ctx.page_flags & VM_PROT_EXEC) pt_flags |= HAL_PT_FLAG_EXEC;

                virt_addr_t aligned_vaddr = ctx.fault_addr & ~(PAGE_SIZE - 1U);
                int ret = active_hal_pt->map_page(ctx.aspace->root_pt, aligned_vaddr, ctx.paddr, pt_flags);
                if (ret == 0) {
                    state = FAULT_STATE_TLB_SYNC;
                } else {
                    ctx.error_code = ret;
                    state = FAULT_STATE_ERROR;
                }
                break;
            }

            case FAULT_STATE_TLB_SYNC: {
                virt_addr_t aligned_vaddr = ctx.fault_addr & ~(PAGE_SIZE - 1U);
                tlb_invalidate_all(ctx.aspace, aligned_vaddr, PAGE_SIZE, TLB_INV_PAGE);
                state = FAULT_STATE_SUCCESS;
                break;
            }

            default:
                ctx.error_code = -1;
                state = FAULT_STATE_ERROR;
                break;
        }
    }

    if (state == FAULT_STATE_SUCCESS) {
        return VM_FAULT_RESOLVED;
    } else {
        if (ctx.error_code == VM_FAULT_SIGSEGV || ctx.error_code == VM_FAULT_SIGBUS || ctx.error_code == -2) {
            return VM_FAULT_KILL;
        } else if (ctx.error_code == VM_FAULT_OOM || ctx.error_code == VM_FAULT_ENOSYS) {
            return VM_FAULT_KILL; // In real impl, maybe RETRY or KILL based on policy
        } else {
            return VM_FAULT_PANIC;
        }
    }
}
