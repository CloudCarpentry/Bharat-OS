#include "process/process_copy.h"

#include "arch/arch_ext_state.h"
#include "lib/base/string.h"
#include "mm/aspace.h"
#include "mm/demand_region.h"
#include "mm/physmap.h"
#include "mm/vm_mapping.h"
#include "process/user_thread.h"

__attribute__((weak)) bool arch_ext_state_copy_current(struct bh_thread *to) {
    (void)to;
    return false;
}

static kstatus_t copy_thread(bh_process_t *copy, const trap_frame_t *frame, uintptr_t user_sp,
                             const uintptr_t *thread_pointer) {
    arch_user_entry_t entry = {0};
    kstatus_t status = arch_user_entry_copy(&entry, copy->addr_space, frame, user_sp);
    if (status != K_OK) return status;
    const bool in_registers = arch_user_entry_set_thread_pointer(&entry, thread_pointer);
    bh_thread_t *thread = user_thread_create(copy, &entry);
    if (!thread) return K_ERR_NO_RESOURCES;
    copy->main_thread = thread;
    if (!arch_ext_state_copy_current(thread)) return K_ERR_UNSUPPORTED;
    /* Refuses an address that the CPU would fault on */
    if (!in_registers &&
        sched_give_thread_pointer(thread, thread_pointer ? *thread_pointer
                                                         : sched_thread_pointer()) != K_OK)
        return K_ERR_DENIED;
    return K_OK;
}

kstatus_t process_copy_current(const trap_frame_t *frame, uintptr_t user_sp,
                               const uintptr_t *thread_pointer, demand_copy_t how,
                               bh_process_t **out) {
    const bh_process_t *original = sched_current_thread()->process;
    aspace_wait_for_change(original->addr_space); /* the copy is made in one piece */
    if (__atomic_load_n(&original->ending, __ATOMIC_ACQUIRE)) return K_ERR_BAD_STATE;
    bh_process_t *copy = NULL;
    kstatus_t status = process_create_copy(original, &copy);
    if (status != K_OK) return status;
    status = demand_copy_memory(copy->addr_space, original->addr_space, how);
    if (status == K_OK) status = copy_thread(copy, frame, user_sp, thread_pointer);
    if (status != K_OK) {
        process_copy_discard(copy);
        return status;
    }
    *out = copy;
    return K_OK;
}

void process_copy_discard(bh_process_t *copy) {
    copy->unattended = true; /* if a CPU does not answer now, it is destroyed later */
    const uint32_t begun = sched_begin_long_work();
    if (copy->main_thread) (void)thread_destroy(copy->main_thread);
    (void)process_destroy(copy);
    sched_end_long_work(begun);
}

kstatus_t process_copy_write(const bh_process_t *copy, uintptr_t address, const void *bytes,
                             size_t size) {
    const size_t offset = address & (PAGE_SIZE - 1U);
    uintptr_t physical = 0U;
    uint32_t prot = 0U;
    if (size > PAGE_SIZE - offset) return K_ERR_INVALID_ARG;
    vm_region_t *region = aspace_lookup_region(copy->addr_space, address);
    if (!region || (region->region_flags & VM_REGION_FLAG_DEMAND) == 0U ||
        demand_region_fill(copy->addr_space, region, address, VM_PROT_WRITE) != K_OK)
        return K_ERR_FAULT;
    if (prot_domain_query_region(copy->addr_space->prot_domain, address - offset, &physical,
                                 &prot) != K_OK ||
        (prot & (VM_PROT_USER | VM_PROT_WRITE)) != (VM_PROT_USER | VM_PROT_WRITE))
        return K_ERR_FAULT;
    uint8_t *view = physmap_phys_to_virt((phys_addr_t)physical);
    if (!view) return K_ERR_FAULT;
    memcpy(view + offset, bytes, size);
    return K_OK;
}
