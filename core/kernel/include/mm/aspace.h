#ifndef BHARAT_MM_ASPACE_H
#define BHARAT_MM_ASPACE_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "vm_object.h"
#include "../../include/spinlock.h"
#include "../../include/numa.h"
#include "../../include/mm.h"
#include "kernel/status.h"
#include "prot_domain.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VM_REGION_FLAG_STACK (1 << 0)
#define VM_REGION_FLAG_WAS_WRITABLE (1 << 1) /* a TLB may still allow writing to a shared page */
#define VM_REGION_FLAG_OWNS_PAGES (1 << 2) /* its pages are freed with the address space */
#define VM_REGION_FLAG_READ_ONLY (1 << 3) /* its capability does not allow writing, ever */
#define VM_REGION_FLAG_DEMAND (1 << 4) /* private memory, see mm/demand_region.h */
#define VM_REGION_FLAG_CLOSING (1 << 5) /* a demand region that gets no page any more */
#define VM_REGION_FLAG_UNCACHED (1 << 6) /* its capability does not allow caching, ever */
#define VM_REGION_FLAG_DEVICE (1 << 7) /* its capability is for registers of a device */
#define VM_REGION_FLAG_NOT_COPIED (1 << 8) /* a copy of the program has nothing there */
#define VM_REGION_FLAG_COPIED_EMPTY (1 << 9) /* a copy of the program has zeros there */

typedef enum {
    ASPACE_STATE_CREATED = 0,
    ASPACE_STATE_ACTIVE,
    ASPACE_STATE_DYING,
    ASPACE_STATE_POISONED,
    ASPACE_STATE_DESTROYED
} aspace_state_t;


typedef enum {
    VM_MAP_TYPE_ANON = 0,
    VM_MAP_TYPE_FILE,
    VM_MAP_TYPE_SHARED,
    VM_MAP_TYPE_DEVICE
} vm_map_type_t;

typedef struct {
    uintptr_t hint;
    size_t length;
    uint32_t prot;
    vm_map_type_t type;
    uint32_t flags;
    struct vm_object *object;
    uint64_t object_offset;
} vm_map_request_t;

typedef struct vm_region {
    uintptr_t base;
    size_t length;

    uint32_t prot;
    uint32_t map_flags;
    uint32_t region_flags;
    vm_inherit_t inherit;

    uint64_t object_offset;

    struct vm_object *object;

    // RB-Tree linkage
    struct vm_region *left;
    struct vm_region *right;
    struct vm_region *parent;
    uint32_t color;      // 0 for black, 1 for red
    uintptr_t max_end;   // Augmented: max end address in this subtree

    list_head_t pages;   // Pages of a demand region, through page_t.list

    struct vm_region *next; // Retain list linkage for fast sequential iteration
    struct vm_region *prev;
} vm_region_t;



typedef struct vm_address_space {
    uint64_t object_id;      // Unique ID compatible with legacy object_id tracking
    uint32_t owner_core_id;  // Owner core compatible with legacy tracking

    struct mem_account *account;  // Pays for the space and what the kernel keeps for it; NULL for the kernel
    prot_domain_t* prot_domain; // New generic Protection Domain Backends Layer
    phys_addr_t root_pt;     // Legacy (to remove)

    spinlock_t lock;         // Serialization lock

    volatile uint64_t tlb_gen;       // Epoch generation for TLB shootdowns
    volatile uint64_t active_mask;   // Bitmask of CPUs currently running this aspace

    vm_region_t *regions_tree_root; // Root of the augmented RB-tree
    vm_region_t *regions;           // Head of region list for iteration
    size_t region_count;
#if defined(BHARAT_COPY_ON_WRITE)
    list_head_t shared;             // Pages that a copy of the program uses too, see shared_pages.h
#endif

    uint64_t user_base;      // Min user VA
    uint64_t user_limit;     // Max user VA
    uint32_t window_granules; // Size of its block of the MPU user window, 0 if none

    uint32_t flags;
    aspace_state_t state;
    bool being_freed;        // a thread is at that, and may pause
    struct bh_thread *changer; // the thread that changes the regions, and may pause meanwhile
    bool change_awaited;     // another thread waits for the end of that
    void *owner;             // process/container owner pointer

    uint32_t timing_class;   // From vm_timing_class_t
} vm_address_space_t;

typedef vm_address_space_t address_space_t;

// Lifecycle
int aspace_create(address_space_t **out_aspace, uint32_t flags);
int aspace_destroy(address_space_t *aspace);
/* Only for a new space without regions. It keeps the account until it is destroyed. */
kstatus_t aspace_set_account(address_space_t *aspace, struct mem_account *account);
int aspace_clone(address_space_t *src, address_space_t **out_clone, uint32_t clone_flags);

/*
 * Around each change of the regions that a program asks for. The work may pause in between, so that
 * more urgent threads run, and other threads that want a change wait until it is done. A page
 * fault does not wait. Who waits lends its priority to the thread that changes. Only for the
 * thread's own program, on the home CPU, and a thread may begin again inside. Hand the result to
 * aspace_end_change(). Without pages no such work is long, so nothing of this is in an MPU kernel.
 */
#if defined(BHARAT_PROFILE_MPU_ONLY)
static inline uint32_t aspace_begin_change(address_space_t *aspace) { (void)aspace; return 0U; }
static inline void aspace_end_change(address_space_t *aspace, uint32_t begun) { (void)aspace; (void)begun; }
static inline void aspace_wait_for_change(address_space_t *aspace) { (void)aspace; }
#else
uint32_t aspace_begin_change(address_space_t *aspace);
void aspace_end_change(address_space_t *aspace, uint32_t begun);
/* For a thread of the same program that will not pause: until nobody else is in such a change */
void aspace_wait_for_change(address_space_t *aspace);
#endif

// Region reservation and mapping
int aspace_region_reserve(address_space_t *aspace,
                          uintptr_t base,
                          size_t length,
                          uint32_t prot,
                          uint32_t map_flags,
                          vm_inherit_t inherit,
                          vm_region_t **out_region);

int aspace_region_attach(address_space_t *aspace,
                         uintptr_t base,
                         size_t length,
                         uint32_t prot,
                         uint32_t map_flags,
                         vm_inherit_t inherit,
                         vm_object_t *object,
                         uint64_t object_offset,
                         vm_region_t **out_region);

int aspace_region_detach(address_space_t *aspace, uintptr_t base);

// Unmap and protect (Legacy placeholders for now)

kstatus_t vm_map_region(address_space_t *aspace, const vm_map_request_t *request, uintptr_t *result);
kstatus_t vm_unmap_region(address_space_t *aspace, uintptr_t address, size_t length);
/* The highest free range of whole pages with a free page on each side */
kstatus_t vm_find_free_range(address_space_t *aspace, size_t length, uintptr_t *out_base);
kstatus_t vm_protect_region(address_space_t *aspace, uintptr_t address, size_t length, uint32_t protection);
/* What a copy of the program gets of this range: sets and clears VM_REGION_FLAG_NOT_COPIED and
 * _COPIED_EMPTY. address must be aligned. K_ERR_NOT_FOUND if a part of the range is not mapped; the
 * rest is done all the same. */
kstatus_t vm_choose_copied(address_space_t *aspace, uintptr_t address, size_t length, uint32_t set,
                           uint32_t clear);

int aspace_map_region(vm_address_space_t *aspace, uint64_t vaddr_hint, uint64_t length, uint32_t prot, uint32_t map_flags, vm_object_t *object, uint64_t object_offset, uint64_t *out_vaddr);
int aspace_unmap_region(vm_address_space_t *aspace, uint64_t base, uint64_t length);
int aspace_protect_region(vm_address_space_t *aspace, uint64_t base, uint64_t length, uint32_t new_prot);
int aspace_find_region(vm_address_space_t *aspace, uint64_t vaddr, vm_region_t **out_region);

// Authoritative VA lookup
vm_region_t *aspace_lookup_region(address_space_t *aspace, uintptr_t va);
vm_object_t *aspace_lookup_object(address_space_t *aspace, uintptr_t va, vm_region_t **out_region, uint64_t *out_object_offset);

// Lifecycle hardening APIs
kstatus_t aspace_activate_on_cpu(address_space_t *aspace, uint32_t cpu_id);
kstatus_t aspace_deactivate_on_cpu(address_space_t *aspace, uint32_t cpu_id);
void      aspace_mark_poisoned(address_space_t *aspace);
uint64_t  aspace_get_active_mask(address_space_t *aspace);
uint64_t  aspace_next_tlb_generation(address_space_t *aspace);
bool      aspace_is_valid_for_tlb(address_space_t *aspace);

// Utility: overlap check (mostly internal but exposed for testing)
bool aspace_check_overlap(address_space_t *aspace, uint64_t base, uint64_t length);

/* The first place from start on for length bytes that neither the program nor the kernel
 * (hal_mm_kernel_ranges) uses */
kstatus_t aspace_find_free_from(address_space_t *aspace, uintptr_t start, size_t length,
                                uintptr_t *out_base);

#ifdef __cplusplus
}
#endif

#endif // BHARAT_MM_ASPACE_H
