#ifndef BHARAT_MM_DEMAND_REGION_H
#define BHARAT_MM_DEMAND_REGION_H

#include "mm/aspace.h"

/*
 * Private zeroed memory of one address space, as a region with VM_REGION_FLAG_DEMAND.
 *
 * With BHARAT_ENABLE_DEMAND_PAGING a page is allocated, and paid for, when the program or
 * the kernel first touches it. Without it, reserving the region allocates all of them, so
 * that no access ever waits for memory. MPU builds have no pages and refuse.
 *
 * The region keeps a list of its pages. The CPU that owns the address space makes every
 * change, and calls these without the lock of the address space, because a TLB flush waits
 * for other CPUs.
 *
 * Calls for many pages pause between them during long work, see aspace_begin_change(). Other threads
 * may then touch pages of the region.
 */

/* Whether the program has a page at address, which must be aligned. The kernel has mappings of
 * its own in the program's address range, which do not count. Any CPU that the program runs
 * on may ask: page tables are freed only with the address space. */
bool demand_page_is_present(const address_space_t *aspace, uintptr_t page);
/* The same for a page that the program may write to. It is no longer so while the program is being
 * copied, so a CPU that is not the owner has to expect a fault all the same. */
bool demand_page_is_writable(const address_space_t *aspace, uintptr_t page);

/* Fails if the range is not free or not the program's, or prot allows writing and running */
kstatus_t demand_region_reserve(address_space_t *aspace, uintptr_t base, size_t length,
                                uint32_t prot, uint32_t map_flags, vm_inherit_t inherit,
                                vm_region_t **out_region);

/* Gives the region its page at address. access: VM_PROT_* bits that the region must allow.
 * A page that is there already is not an error: another CPU may have been first. */
kstatus_t demand_region_fill(address_space_t *aspace, vm_region_t *region, uintptr_t address,
                             uint32_t access);

/* Does the same for each page of a part of the region, for memory that the kernel is about
 * to use. */
kstatus_t demand_region_fill_range(address_space_t *aspace, vm_region_t *region,
                                   uintptr_t first, uintptr_t last, uint32_t access);

kstatus_t demand_region_protect(address_space_t *aspace, vm_region_t *region, uint32_t prot);

/* Takes the pages away and frees them once no CPU can reach them. The region gets no page
 * any more, whatever this returns, and after a failure the call can be repeated. */
kstatus_t demand_region_close(address_space_t *aspace, vm_region_t *region);

/* Frees the pages of an address space that no CPU uses any more */
void demand_region_free_pages(address_space_t *aspace, vm_region_t *region);

/* Moves the pages from address `to`->base on. Both regions have their final range. */
void demand_region_split(vm_region_t *from, vm_region_t *to);

/* Gives the new space `to`, which no CPU has used yet, a copy of all private memory of `from`,
 * at the same addresses. The account of `to` pays for all of it. K_ERR_UNSUPPORTED if `from` has
 * memory that belongs to a capability, or if there is no address translation. Destroy `to` after
 * a failure; `from` is as good as before. vm_choose_copied() can leave regions out.
 *
 * With DEMAND_COPY_ON_WRITE both use the same pages until one of them writes. A build without
 * BHARAT_COPY_ON_WRITE copies them now. The programs cannot tell the difference. */
typedef enum { DEMAND_COPY_NOW, DEMAND_COPY_ON_WRITE } demand_copy_t;
kstatus_t demand_copy_memory(address_space_t *to, address_space_t *from, demand_copy_t how);
/* Whether the memory of this space can be copied in just this way */
bool demand_can_copy(const address_space_t *aspace, demand_copy_t how);

#endif
