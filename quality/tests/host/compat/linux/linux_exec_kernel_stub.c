/* What linux_exec.c and linux_copy.c need from the kernel, for tests that replace and copy no
 * program */
#include "capability.h"
#include "mm/demand_region.h"
#include "process/executable_image.h"
#include "process/process_replace.h"

__attribute__((weak)) int cap_table_lookup(const capability_table_t *table, uint32_t cap,
                                           cap_type_t type, cap_rights_mask_t rights,
                                           capability_entry_t *out) {
    (void)table; (void)cap; (void)type; (void)rights; (void)out;
    return -1;
}
kstatus_t cap_table_inherit(const capability_table_t *from, uint32_t cap, capability_table_t *to,
                            cap_rights_mask_t rights, uint32_t *out) {
    (void)from; (void)cap; (void)to; (void)rights; (void)out;
    return K_ERR_CAP_STALE;
}
bool demand_can_copy(const address_space_t *aspace, demand_copy_t how) { (void)aspace; (void)how; return false; }
kstatus_t vm_choose_copied(address_space_t *aspace, uintptr_t address, size_t length, uint32_t set,
                           uint32_t clear) {
    (void)aspace; (void)address; (void)length; (void)set; (void)clear;
    return K_ERR_UNSUPPORTED;
}
void executable_image_acquire(uint64_t image) { (void)image; }
void executable_image_release(uint64_t image) { (void)image; }
void sched_finish_kernel_work_first(void) {}
kstatus_t process_replace_prepare(const bh_user_image_t *image, process_replacement_t *out) {
    (void)image; (void)out;
    return K_ERR_UNSUPPORTED;
}
bh_thread_t *process_replace_thread(const process_replacement_t *next) { (void)next; return NULL; }
void process_replace_finish(process_replacement_t *next) { (void)next; for (;;) {} }
