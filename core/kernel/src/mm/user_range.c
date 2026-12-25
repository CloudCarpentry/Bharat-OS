#include "mm/user_range.h"

#include "mm/aspace.h"
#include "mm/vm_mapping.h"
#include "sched/sched.h"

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
    for (;;) {
        const vm_region_t *region = aspace_lookup_region(aspace, ptr);
        if (!region) return K_ERR_FAULT;
        if ((region->prot & needed) != needed) return K_ERR_DENIED;

        uintptr_t region_last = region->base + (region->length - 1U);
        if (region_last >= last) return K_OK;
        ptr = region_last + 1U;
    }
}
