#include "mm/user_range.h"

#include "mm/aspace.h"
#include "mm/vm_mapping.h"
#include "sched/sched.h"

static kstatus_t range_check(address_space_t *aspace, uintptr_t ptr, uintptr_t last,
                             uint32_t needed, uint32_t refused_flags) {
    for (;;) {
        const vm_region_t *region = aspace_lookup_region(aspace, ptr);
        if (!region) return K_ERR_FAULT;
        if ((region->prot & needed) != needed) return K_ERR_DENIED;
        if ((region->region_flags & refused_flags) != 0U) return K_ERR_AGAIN;

        uintptr_t region_last = region->base + (region->length - 1U);
        if (region_last >= last) return K_OK;
        ptr = region_last + 1U;
    }
}

/*
 * The home CPU of the program changes the regions, and holds the lock meanwhile. Another
 * CPU may only look, and must not wait for the lock: its holder may be waiting for that
 * CPU to flush its TLB. A copy-on-write page needs a change, which only home may make.
 */
static bool range_is_valid_from_here(address_space_t *aspace, uintptr_t ptr, uintptr_t last,
                                     uint32_t needed) {
    hal_irq_state_t irq_state = hal_irq_save_disable();
    bool valid = false;
    if (spin_trylock(&aspace->lock)) {
        valid = range_check(aspace, ptr, last, needed, VM_REGION_FLAG_COW) == K_OK;
        spin_unlock(&aspace->lock);
    }
    hal_irq_restore(irq_state);
    return valid;
}

/*
 * The kernel can reach far more memory than a program can: its own low mappings, and
 * with an MPU the memory of every other program. The hardware does not refuse an access
 * that the kernel makes for a program, so the address must lie in the program's regions.
 */
kstatus_t mm_user_range_validate_current(uintptr_t ptr, size_t len, uint32_t access) {
    if (len == 0U) return K_OK;
    if (len - 1U > UINTPTR_MAX - ptr) return K_ERR_FAULT;

    address_space_t *aspace = sched_current_aspace();
    if (!aspace) return K_ERR_DENIED;

    uint32_t needed = VM_PROT_USER;
    if ((access & BH_USER_ACCESS_READ) != 0U) needed |= VM_PROT_READ;
    if ((access & BH_USER_ACCESS_WRITE) != 0U) needed |= VM_PROT_WRITE;
    if ((access & BH_USER_ACCESS_EXEC) != 0U) needed |= VM_PROT_EXEC;

    const uintptr_t last = ptr + (len - 1U);
    if (sched_kernel_work_is_away()) {
        if (range_is_valid_from_here(aspace, ptr, last, needed)) return K_OK;
        /* Anything but a clear yes is decided at home. */
        kstatus_t at_home = sched_begin_kernel_work();
        if (at_home != K_OK) return at_home;
    }
    return range_check(aspace, ptr, last, needed, 0U);
}
