#include "linux_personality.h"
#include "bh_personality_registry.h"
#include "bh_personality.h"
#include "linux_errno.h"
#include "linux_compat.h"
#include "linux_start.h"
#include "linux_exec.h"
#include "mm/mem_model.h"
#include <stddef.h>

extern const bh_personality_syscall_table_t bh_linux_syscall_table;
extern long bh_syscall_gate(trap_frame_t *frame, const trap_info_t *info);

const bh_personality_syscall_table_t *personality_linux_get_table(void) {
    return &bh_linux_syscall_table;
}

static long linux_handle_syscall(bh_thread_t *thread, trap_frame_t *frame, const trap_info_t *info) {
    (void)thread;
    return bh_syscall_gate(frame, info);
}

static int linux_handle_user_fault(bh_thread_t *thread, trap_frame_t *frame, const trap_info_t *info) {
    (void)thread; (void)frame; (void)info;
    return -1;
}

static int linux_map_fault_to_signal(const trap_info_t *info) {
    (void)info;
    return 11; // SIGSEGV
}

static long linux_normalize_syscall_return(bh_operation_result_t result) {
    if (result.domain == BH_STATUS_DOMAIN_KSTATUS) {
        return -linux_errno_from_bh_status((kstatus_t)result.value);
    }
    return result.value;
}

static const personality_ops_t linux_personality_ops = {
    .handle_syscall = linux_handle_syscall,
    .handle_user_fault = linux_handle_user_fault,
    .map_fault_to_signal = linux_map_fault_to_signal,
    .normalize_syscall_return = linux_normalize_syscall_return,
    .prepare_start = linux_prepare_start,
    .offer_executable = linux_offer_executable,
    .threads_ended = linux_program_ended,
    .process_ended = linux_destroy_process_state,
};

const personality_ops_t *personality_linux_get_ops(void) {
    return &linux_personality_ops;
}

/* fork() would need copy on write, and mmap() of a file file mappings. There is neither
 * on any CPU yet, and both calls fail. */
static const bh_vm_caps_t linux_mmu_requirements = {
    .address_translation = true,
    .per_process_aspace  = true,
    .page_permissions    = true,
    .execute_protection  = true,
};

static const bh_vm_caps_t linux_nommu_requirements = {
    .page_permissions    = true,
    .execute_protection  = true,
    .mpu_regions         = true,
};

void linux_personality_init(void) {
    if (bh_vm_satisfies(&linux_mmu_requirements) || bh_vm_satisfies(&linux_nommu_requirements)) {
        bh_personality_registry_register(BH_PERSONALITY_LINUX, &linux_personality_ops);
    }
}
