#include "linux_schedule.h"
#include "linux_personality.h"
#include "bh_personality_registry.h"
#include "bh_personality.h"
#include "linux_errno.h"
#include "linux_compat.h"
#include "linux_start.h"
#include "linux_copy.h"
#include "linux_exec.h"
#include "linux_signal.h"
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

static long linux_normalize_syscall_return(bh_operation_result_t result) {
    if (result.domain == BH_STATUS_DOMAIN_KSTATUS) {
        return -linux_errno_from_bh_status((kstatus_t)result.value);
    }
    return result.value;
}

static const personality_ops_t linux_personality_ops = {
    .handle_syscall = linux_handle_syscall,
    .handle_user_fault = linux_handle_user_fault,
    .before_user_return = linux_before_user_return,
    .normalize_syscall_return = linux_normalize_syscall_return,
    .prepare_start = linux_prepare_start,
    .start_priority = LINUX_NORMAL_PRIORITY,
    .offer_executable = linux_offer_executable,
    .set_copy_strategy = linux_set_copy_strategy,
    .threads_ended = linux_program_ended,
    .process_ended = linux_destroy_process_state,
};

const personality_ops_t *personality_linux_get_ops(void) {
    return &linux_personality_ops;
}

/* mmap() of a file needs file mappings. No CPU has them yet, and the call fails. */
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
