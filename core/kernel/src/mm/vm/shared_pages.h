#ifndef BHARAT_MM_SHARED_PAGES_H
#define BHARAT_MM_SHARED_PAGES_H

#include "mm/aspace.h"

/*
 * Copy-on-write: the pages of a demand region that a copy of the program uses too.
 *
 * Such a page is mapped without write access everywhere, and its contents do not change.
 * page_t.ref_count says how many address spaces hold it. Each of them keeps its shared pages in
 * tables of its own, because page_t has room for one list only, and the region lists the pages
 * that are not shared. The first write gives the writer a page of its own.
 *
 * The program that was copied and its copies have one home CPU, and only that one calls these.
 * Every program has paid for each of its pages, shared or not. So a write never fails because
 * the program may not use more memory, only if the machine has none.
 *
 * BHARAT_COPY_ON_WRITE is set if a personality of this build copies programs and the CPU has page
 * tables. Otherwise no region has a shared page, and nothing of this costs anything.
 */

#if defined(BHARAT_COPY_ON_WRITE)
#define SHARED_PAGES_EXIST true

static inline bool shared_pages_exist(const address_space_t *aspace) {
    return !list_empty(&aspace->shared);
}
/* If the region has one */
bool shared_pages_are_in(const address_space_t *aspace, const vm_region_t *region);

/* Makes all pages of the region shared ones, which only this region holds yet. Afterwards
 * VM_REGION_FLAG_WAS_WRITABLE tells whether CPUs may still write to them. */
kstatus_t shared_pages_take(address_space_t *aspace, vm_region_t *region);
/* Lets the new space `to` hold the shared pages of `from` that are in the region too */
kstatus_t shared_pages_copy(address_space_t *to, const address_space_t *from,
                            const vm_region_t *region);

/* Visits each shared page of the region, until a visit fails */
typedef kstatus_t (*shared_page_visit_t)(void *context, uintptr_t address, phys_addr_t physical);
kstatus_t shared_pages_visit(const address_space_t *aspace, const vm_region_t *region,
                             shared_page_visit_t visit, void *context);

/* Gives the region a page of its own at this address, if it has a shared one there. The region
 * must allow writing. */
kstatus_t shared_page_own(address_space_t *aspace, vm_region_t *region, uintptr_t address,
                          bool *was_shared);

/* As the functions of demand regions. The caller flushes the TLBs. */
kstatus_t shared_pages_protect(address_space_t *aspace, const vm_region_t *region, bool becomes_code);
kstatus_t shared_pages_unmap(address_space_t *aspace, const vm_region_t *region);
void shared_pages_free(address_space_t *aspace, const vm_region_t *region);

#else
#define SHARED_PAGES_EXIST false

static inline bool shared_pages_exist(const address_space_t *aspace) {
    (void)aspace;
    return false;
}
static inline bool shared_pages_are_in(const address_space_t *aspace, const vm_region_t *region) {
    (void)aspace; (void)region;
    return false;
}
static inline kstatus_t shared_pages_take(address_space_t *aspace, vm_region_t *region) {
    (void)aspace; (void)region;
    return K_ERR_UNSUPPORTED;
}
static inline kstatus_t shared_pages_copy(address_space_t *to, const address_space_t *from,
                                          const vm_region_t *region) {
    (void)to; (void)from; (void)region;
    return K_ERR_UNSUPPORTED;
}
typedef kstatus_t (*shared_page_visit_t)(void *context, uintptr_t address, phys_addr_t physical);
static inline kstatus_t shared_pages_visit(const address_space_t *aspace, const vm_region_t *region,
                                           shared_page_visit_t visit, void *context) {
    (void)aspace; (void)region; (void)visit; (void)context;
    return K_OK;
}
static inline kstatus_t shared_page_own(address_space_t *aspace, vm_region_t *region,
                                        uintptr_t address, bool *was_shared) {
    (void)aspace; (void)region; (void)address;
    *was_shared = false;
    return K_OK;
}
static inline kstatus_t shared_pages_protect(address_space_t *aspace, vm_region_t *region,
                                             bool becomes_code) {
    (void)aspace; (void)region; (void)becomes_code;
    return K_OK;
}
static inline kstatus_t shared_pages_unmap(address_space_t *aspace, const vm_region_t *region) {
    (void)aspace; (void)region;
    return K_OK;
}
static inline void shared_pages_free(address_space_t *aspace, const vm_region_t *region) {
    (void)aspace; (void)region;
}
#endif

#endif /* BHARAT_MM_SHARED_PAGES_H */
