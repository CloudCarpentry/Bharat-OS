#include "mm.h"
#include "spinlock.h"
#include "slab.h"
#include "mm/pt_cache.h"
#include "mm/physmap.h"

void pt_cache_init(void) {
    // Intentionally empty: after ARM32 page-table init fixes, we no longer use a generic slab cache for page tables
}

phys_addr_t pt_cache_alloc(void) {
    pmm_block_t block;
    // Root page-table pointers use 0 as an invalid sentinel throughout the HAL.
    // If PMM hands us physical page 0, recycle it and try again so callers can
    // keep relying on 0 == allocation failure.
    for (int attempt = 0; attempt < 4; ++attempt) {
        // We now use the hardened PMM allocation with zeroing natively instead
        // of custom pool fallback.
        if (pmm_alloc_pages(0, PMM_ZONE_ANY, PMM_ALLOC_ZERO, &block) != 0) {
            return 0;
        }

        if (block.phys_addr == 0) {
            pmm_free_pages(&block);
            continue;
        }

        page_t *p = phys_to_page(block.phys_addr);
        if (p) p->owner_class = PMM_OWNER_CLASS_PAGETABLE;
        mm_count_pt_pages(1);
        return block.phys_addr;
    }
    return 0;
}

void pt_cache_free(phys_addr_t pa) {
    pmm_block_t block;
    block.phys_addr = pa;
    block.page_count = 1;
    block.order = 0;
    pmm_free_pages(&block);
    mm_count_pt_pages(-1);
}

// Hugepage promotion stub
// Periodically or on fault, attempts to merge 512 4K pages into a 2MB page
void mm_promote_hugepage(address_space_t *as, virt_addr_t vaddr) {
    // Requires physical contiguity check, permission consistency, and PT remap
    // To be implemented fully in future passes
    (void)as;
    (void)vaddr;
}
