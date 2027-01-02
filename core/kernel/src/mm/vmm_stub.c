#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "kernel/status.h"
#include "mm.h"
#include "mm/aspace.h"
#include "mm/vm_space.h"
#include "mm/demand_region.h"
#include "mm/pt_cache.h"
#include "mm/tlb.h"
#include "mm/user_range.h"
#include "mm/tlb_smp_check.h"

/* Global fallback structures for non-VM / flat memory builds */
address_space_t kernel_space = {0};
vm_space_t *g_active_spaces[128] = {0};

/* Page table cache stubs */
void pt_cache_init(void) {
}

phys_addr_t pt_cache_alloc(void) {
    return 0;
}

void pt_cache_free(phys_addr_t pa) {
    (void)pa;
}

/* TLB stubs */
int tlb_init(void) {
    return K_OK;
}

void tlb_shootdown(vm_aspace_t *as, uint64_t vaddr) {
    (void)as;
    (void)vaddr;
}

void hal_tlb_invalidate_all(void) {
}

bool tlb_smp_check_run(uint32_t core, uint32_t online) {
    (void)core;
    (void)online;
    return true; /* no page translations to go stale */
}

kstatus_t vmm_send_tlb_invalidate_ex(vm_aspace_t *aspace, uintptr_t va, size_t len, tlb_inv_kind_t type, tlb_failure_policy_t policy) {
    (void)aspace;
    (void)va;
    (void)len;
    (void)type;
    (void)policy;
    return K_OK;
}

/* VMM core stubs */
void vmm_process_urpc_messages(void) {
}

void vmm_process_local_urpc_messages(uint32_t core_id) {
    (void)core_id;
}

address_space_t *mm_create_address_space(void) {
    return &kernel_space;
}

int mm_vmm_map_page(address_space_t *aspace, virt_addr_t vaddr, phys_addr_t paddr, uint32_t flags) {
    (void)aspace;
    (void)vaddr;
    (void)paddr;
    (void)flags;
    return K_OK;
}

int mm_vmm_unmap_page(address_space_t *aspace, virt_addr_t vaddr) {
    (void)aspace;
    (void)vaddr;
    return K_OK;
}

int vmm_map_page(virt_addr_t vaddr, phys_addr_t paddr, uint32_t flags) {
    (void)vaddr;
    (void)paddr;
    (void)flags;
    return K_OK;
}

int vmm_unmap_page(virt_addr_t vaddr) {
    (void)vaddr;
    return K_OK;
}

phys_addr_t vmm_get_kernel_root(void) {
    return 0;
}

int mm_global_init(void) {
    return K_OK;
}

int mm_cpu_online(uint32_t cpu_id) {
    (void)cpu_id;
    return K_OK;
}

int vmm_is_kernel_space_ready(void) {
    return 1;
}

int vmm_handle_user_fault(address_space_t *as, virt_addr_t vaddr, uint32_t access) {
    (void)access;
    (void)as;
    (void)vaddr;
    return K_ERR_UNSUPPORTED;
}

/* Address space region & lifecycle stubs */
int aspace_create(address_space_t **out_aspace, uint32_t flags) {
    (void)flags;
    if (out_aspace) {
        *out_aspace = &kernel_space;
    }
    return K_OK;
}

int aspace_destroy(address_space_t *aspace) {
    (void)aspace;
    return K_OK;
}

int aspace_clone(address_space_t *src, address_space_t **out_clone, uint32_t clone_flags) {
    (void)src;
    (void)clone_flags;
    if (out_clone) {
        *out_clone = &kernel_space;
    }
    return K_OK;
}

void mm_switch_active_aspace(uint32_t core_id, address_space_t *prev_as, address_space_t *next_as) {
    (void)core_id;
    (void)prev_as;
    (void)next_as;
}

bool mm_idle_may_stay_in(const address_space_t *aspace) {
    (void)aspace;
    return false;
}

void vm_debug_validate_active_tracking(void) {
    /* No active tracking in stub/MPU memory model */
}

int aspace_region_reserve(address_space_t *aspace,
                          uintptr_t base,
                          size_t length,
                          uint32_t prot,
                          uint32_t map_flags,
                          vm_inherit_t inherit,
                          vm_region_t **out_region) {
    (void)aspace;
    (void)base;
    (void)length;
    (void)prot;
    (void)map_flags;
    (void)inherit;
    if (out_region) {
        *out_region = NULL;
    }
    return K_OK;
}

int aspace_region_detach(address_space_t *aspace, uintptr_t base) {
    (void)aspace;
    (void)base;
    return K_OK;
}

/* Without address spaces only the shape of the range can be checked. */
kstatus_t mm_user_range_validate_current(uintptr_t ptr, size_t len, uint32_t access) {
    (void)access;
    if (len == 0U) return K_OK;
    return (ptr >= 0x1000U && len - 1U <= UINTPTR_MAX - ptr) ? K_OK : K_ERR_FAULT;
}

/* Private memory of a program needs an address space of its own */
kstatus_t demand_region_reserve(address_space_t *aspace, uintptr_t base, size_t length,
                                uint32_t prot, uint32_t map_flags, vm_inherit_t inherit,
                                vm_region_t **out_region) {
    (void)aspace; (void)base; (void)length; (void)prot; (void)map_flags; (void)inherit;
    (void)out_region;
    return K_ERR_UNSUPPORTED;
}

kstatus_t demand_region_protect(address_space_t *aspace, vm_region_t *region, uint32_t prot) {
    (void)aspace; (void)region; (void)prot;
    return K_ERR_UNSUPPORTED;
}

kstatus_t demand_region_close(address_space_t *aspace, vm_region_t *region) {
    (void)aspace; (void)region;
    return K_ERR_UNSUPPORTED;
}

#if !defined(BHARAT_PROFILE_MPU_ONLY)
uint32_t aspace_begin_change(address_space_t *aspace) { (void)aspace; return 0U; }
void aspace_end_change(address_space_t *aspace, uint32_t begun) { (void)aspace; (void)begun; }
void aspace_wait_for_change(address_space_t *aspace) { (void)aspace; }
#endif

void aspace_mark_poisoned(address_space_t *aspace) {
    if (aspace) {
        aspace->state = ASPACE_STATE_POISONED;
    }
}

vm_object_t *vm_object_create_dma(phys_addr_t phys_base, size_t size, uint32_t dma_flags, uint32_t numa_node, uint32_t flags) {
    (void)phys_base; (void)size; (void)dma_flags; (void)numa_node; (void)flags;
    return NULL;
}

void vm_object_release(vm_object_t *obj) {
    (void)obj;
}

int aspace_region_attach(address_space_t *aspace,
                         uintptr_t base,
                         size_t length,
                         uint32_t prot,
                         uint32_t map_flags,
                         vm_inherit_t inherit,
                         vm_object_t *object,
                         uint64_t object_offset,
                         vm_region_t **out_region) {
    (void)aspace; (void)base; (void)length; (void)prot; (void)map_flags; (void)inherit; (void)object; (void)object_offset; (void)out_region;
    return -1;
}

int tlb_invalidate_all(vm_aspace_t *as, uintptr_t va, size_t len, tlb_inv_kind_t kind) {
    (void)as; (void)va; (void)len; (void)kind;
    return K_OK;
}

#if defined(BHARAT_PROFILE_NONE)
#include "mm/mem_account.h"
kstatus_t aspace_set_account(address_space_t *aspace, mem_account_t *account) {
    (void)aspace; (void)account;
    return K_OK;
}
kstatus_t demand_copy_memory(address_space_t *to, address_space_t *from, demand_copy_t how) {
    (void)to; (void)from; (void)how;
    return K_ERR_UNSUPPORTED;
}
kstatus_t demand_region_fill(address_space_t *aspace, vm_region_t *region, uintptr_t address, uint32_t access) {
    (void)aspace; (void)region; (void)address; (void)access;
    return K_ERR_UNSUPPORTED;
}
uint64_t aspace_get_active_mask(address_space_t *aspace) {
    (void)aspace;
    return 1ULL;
}
kstatus_t aspace_find_free_from(address_space_t *aspace, uintptr_t start, size_t length, uintptr_t *out_base) {
    (void)aspace; (void)start; (void)length; (void)out_base;
    return K_ERR_UNSUPPORTED;
}
#endif
