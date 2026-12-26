#include "mm/memory_object.h"
#include "mm.h"
#include "mm/pmm.h"
#include "mm/mem_account.h"
#include "mm/mpu_user_window.h"
#include "../pmm/pmm_lifecycle.h"
#include "lib/base/string.h"
#include "syscall/usercopy.h"
#include "trap/syscall_status.h"
#include <bharat/uapi/system/memory.h>

#if defined(BHARAT_PROFILE_MPU_ONLY) || defined(PROFILE_MPU_ONLY)
/* Zeroed memory with one reference */
static kstatus_t memory_object_alloc(mem_account_t *account, size_t length, uint64_t *out_base) {
    uintptr_t base = 0U;
    kstatus_t status = mpu_user_window_alloc_shared(account, length, &base);
    if (status != K_OK) return status;
    memset((void *)base, 0, length);
    *out_base = base;
    return K_OK;
}

void bh_memory_object_acquire(uint64_t physical_base) {
    mpu_user_window_get_shared(physical_base);
}

void bh_memory_object_release(uint64_t physical_base) {
    mpu_user_window_put_shared(physical_base);
}
#else
static page_t *memory_object_page(uint64_t physical_base) {
    page_t *page = phys_to_page((phys_addr_t)physical_base);
    return page != NULL && (page->flags & PAGE_FLAG_MEMORY_OBJECT) != 0U ? page : NULL;
}

/* The first page of the block carries the reference count for all of it, and in object_id
 * the account that pays for it. */
void bh_memory_object_acquire(uint64_t physical_base) {
    if (memory_object_page(physical_base) != NULL) {
        (void)pmm_ref_get(physical_base);
    }
}

void bh_memory_object_release(uint64_t physical_base) {
    page_t *page = memory_object_page(physical_base);
    if (page == NULL) return;
    mem_account_t *account = (mem_account_t *)(uintptr_t)page->object_id;
    const size_t size = (size_t)PAGE_SIZE << page->order;
    bool last = false;
    if (pmm_page_put(page, &last) != K_OK || !last) return;
    page->object_id = 0U;
    mm_free_page((phys_addr_t)physical_base);
    mem_account_uncharge(account, size);
    mem_account_put(account);
}

/* Zeroed memory with one reference */
static kstatus_t memory_object_alloc(mem_account_t *account, size_t length, uint64_t *out_base) {
    uint32_t order = 0U;
    while (((uint64_t)PAGE_SIZE << order) < length) order++;
    const size_t size = (size_t)PAGE_SIZE << order;
    kstatus_t status = mem_account_charge(account, size);
    if (status != K_OK) return status;
    pmm_block_t block;
    if (pmm_alloc_pages_ex(order, PMM_ZONE_ANY, MEM_NORMAL, PMM_ALLOC_ZERO, &block) != 0) {
        mem_account_uncharge(account, size);
        return K_ERR_NO_MEMORY;
    }
    page_t *page = phys_to_page(block.phys_addr);
    if (page == NULL) {
        mem_account_uncharge(account, size);
        return K_ERR_NO_MEMORY;
    }
    page->flags |= PAGE_FLAG_MEMORY_OBJECT;
    page->object_id = (uintptr_t)mem_account_get(account);
    *out_base = block.phys_addr;
    return K_OK;
}
#endif

kstatus_t bh_memory_object_create(capability_table_t *table, uintptr_t request,
                                  uintptr_t result) {
    bh_memory_request_t req;
    bh_status_t copied = bh_copy_from_user(&req, (const void *)request, sizeof(req));
    if (copied != BH_OK) return bh_status_to_kstatus(copied);
    if (req.version != BH_MEMORY_ABI_VERSION || req.struct_size != sizeof(req) ||
        req.length == 0U || req.length > BH_MEMORY_MAX_LENGTH) {
        return K_ERR_INVALID_ARG;
    }
    if ((req.length & (PAGE_SIZE - 1U)) != 0U) return K_ERR_ALIGNMENT;

    uint64_t base = 0U;
    kstatus_t status = memory_object_alloc(table->account, (size_t)req.length, &base);
    if (status != K_OK) return status;

    bh_memory_result_t created = {0};
    if (cap_table_grant_scoped(table, CAP_TYPE_MEMORY, base,
                               (uint32_t)req.length,
                               CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DELEGATE,
                               &created.memory_cap) != 0) {
        status = K_ERR_NO_RESOURCES;
    }
    /* From here on only the capability keeps the memory */
    bh_memory_object_release(base);
    if (status == K_OK) {
        status = bh_status_to_kstatus(
            bh_copy_to_user((void *)result, &created, sizeof(created)));
        if (status != K_OK) (void)cap_table_revoke(table, created.memory_cap);
    }
    return status;
}

kstatus_t bh_memory_object_derive(capability_table_t *table, const capability_entry_t *memory,
                                  uint32_t memory_cap, uintptr_t flags, uintptr_t result) {
    if ((flags & ~(uintptr_t)BH_MEMORY_DERIVE_READ_ONLY) != 0U) return K_ERR_INVALID_ARG;
    /* Without a length in scope_id, flags holds one and has no room for the mark */
    if (memory->scope_id == 0U) return K_ERR_UNSUPPORTED;
    if ((memory->rights & CAP_RIGHT_DELEGATE) == 0U) return K_ERR_CAP_DENIED;

    bh_memory_result_t derived = {0};
    if (cap_table_delegate(table, table, memory_cap, memory->rights, &derived.memory_cap) != 0) {
        return K_ERR_NO_RESOURCES;
    }
    kstatus_t status = K_OK;
    if ((flags & BH_MEMORY_DERIVE_READ_ONLY) != 0U) {
        /* Nobody can use the new capability before this CPU leaves the kernel */
        status = cap_memory_set_flags(table, derived.memory_cap, CAP_MEMORY_FLAG_READ_ONLY);
    }
    if (status == K_OK) {
        status = bh_status_to_kstatus(
            bh_copy_to_user((void *)result, &derived, sizeof(derived)));
    }
    if (status != K_OK) (void)cap_table_revoke(table, derived.memory_cap);
    return status;
}
