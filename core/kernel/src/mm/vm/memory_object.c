#include "mm/memory_object.h"
#include "mm.h"
#include "mm/pmm.h"
#include "syscall/usercopy.h"
#include "trap/syscall_status.h"
#include <bharat/uapi/system/memory.h>

static page_t *memory_object_page(uint64_t physical_base) {
    page_t *page = phys_to_page((phys_addr_t)physical_base);
    return page != NULL && (page->flags & PAGE_FLAG_MEMORY_OBJECT) != 0U ? page : NULL;
}

/* The first page of the block carries the reference count for all of it. */
void bh_memory_object_acquire(uint64_t physical_base) {
    if (memory_object_page(physical_base) != NULL) {
        (void)pmm_ref_get(physical_base);
    }
}

void bh_memory_object_release(uint64_t physical_base) {
    if (memory_object_page(physical_base) != NULL) {
        mm_free_page((phys_addr_t)physical_base);
    }
}

kstatus_t bh_memory_object_create(capability_table_t *table, uintptr_t request,
                                  uintptr_t result) {
#if defined(BHARAT_PROFILE_MPU_ONLY) || defined(PROFILE_MPU_ONLY)
    (void)table; (void)request; (void)result;
    return K_ERR_UNSUPPORTED;
#else
    bh_memory_request_t req;
    bh_status_t copied = bh_copy_from_user(&req, (const void *)request, sizeof(req));
    if (copied != BH_OK) return bh_status_to_kstatus(copied);
    if (req.version != BH_MEMORY_ABI_VERSION || req.struct_size != sizeof(req) ||
        req.length == 0U || req.length > BH_MEMORY_MAX_LENGTH) {
        return K_ERR_INVALID_ARG;
    }
    if ((req.length & (PAGE_SIZE - 1U)) != 0U) return K_ERR_ALIGNMENT;

    uint32_t order = 0U;
    while (((uint64_t)PAGE_SIZE << order) < req.length) order++;
    pmm_block_t block;
    if (pmm_alloc_pages_ex(order, PMM_ZONE_ANY, MEM_NORMAL, PMM_ALLOC_ZERO,
                           &block) != 0) {
        return K_ERR_NO_MEMORY;
    }
    page_t *page = phys_to_page(block.phys_addr);
    if (page == NULL) return K_ERR_NO_MEMORY;
    page->flags |= PAGE_FLAG_MEMORY_OBJECT;

    bh_memory_result_t created = {0};
    kstatus_t status = K_OK;
    if (cap_table_grant_scoped(table, CAP_TYPE_MEMORY, block.phys_addr,
                               (uint32_t)req.length,
                               CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DELEGATE,
                               &created.memory_cap) != 0) {
        status = K_ERR_NO_RESOURCES;
    }
    /* From here on only the capability keeps the memory */
    bh_memory_object_release(block.phys_addr);
    if (status == K_OK) {
        status = bh_status_to_kstatus(
            bh_copy_to_user((void *)result, &created, sizeof(created)));
        if (status != K_OK) (void)cap_table_revoke(table, created.memory_cap);
    }
    return status;
#endif
}
