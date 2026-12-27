/* SPDX-License-Identifier: MIT */
#include "win_compat.h"
#include "windows_internal.h"

#include "bh_personality.h"
#include "bh_personality_registry.h"
#include "mm/mem_model.h"
#include "personality_ops.h"
#include "trap/syscall_context.h"

extern long bh_syscall_gate(trap_frame_t *frame, const trap_info_t *info);
struct bh_process *sched_current_process(void);

static long windows_handle_syscall(bh_thread_t *thread, trap_frame_t *frame, const trap_info_t *info) {
    (void)thread;
    return bh_syscall_gate(frame, info);
}

static int windows_handle_user_fault(bh_thread_t *thread, trap_frame_t *frame, const trap_info_t *info) {
    (void)thread;
    (void)frame;
    (void)info;
    return -1;
}

static int windows_map_fault_to_signal(const trap_info_t *info) {
    (void)info;
    return (int)NT_STATUS_ACCESS_VIOLATION;
}

static long windows_normalize_syscall_return(bh_operation_result_t result) {
    if (result.domain == BH_STATUS_DOMAIN_KSTATUS) {
        return (long)nt_status_from_bh_status((kstatus_t)result.value);
    }
    return (long)result.value;
}

/*
 * PE32/PE32+ executable loading is not yet implemented; fail closed so the loader
 * never starts an invalid Windows image.
 */
static kstatus_t windows_prepare_start(const personality_start_t *start, uintptr_t *out_sp) {
    (void)start;
    (void)out_sp;
    return K_ERR_UNSUPPORTED;
}

static const personality_ops_t windows_personality_ops = {
    .handle_syscall = windows_handle_syscall,
    .handle_user_fault = windows_handle_user_fault,
    .map_fault_to_signal = windows_map_fault_to_signal,
    .normalize_syscall_return = windows_normalize_syscall_return,
    .prepare_start = windows_prepare_start,
    .process_ended = windows_destroy_process_state,
};

static const bh_vm_caps_t windows_mmu_requirements = {
    .address_translation = true,
    .per_process_aspace = true,
    .page_permissions = true,
    .execute_protection = true,
};

static const bh_vm_caps_t windows_nommu_requirements = {
    .page_permissions = true,
    .execute_protection = true,
    .mpu_regions = true,
};

void windows_personality_init(void) {
    if (bh_vm_satisfies(&windows_mmu_requirements) || bh_vm_satisfies(&windows_nommu_requirements)) {
        bh_personality_registry_register(BH_PERSONALITY_WINDOWS_NT, &windows_personality_ops);
    }
}

int winnt_subsys_init(subsys_instance_t *env) {
    if (!env) {
        return -1;
    }

    if (env->type != SUBSYS_TYPE_WINDOWS) {
        return -2;
    }

    env->memory_limit_mb = (env->memory_limit_mb == 0U) ? 2048U : env->memory_limit_mb;
    return 0;
}

int winnt_map_handle_to_capability(subsys_instance_t *env, nt_handle_t *out_handle, uint32_t cap) {
    if (!env || env->type != SUBSYS_TYPE_WINDOWS || !out_handle) {
        return -1;
    }

    bh_process_t *curr = sched_current_process();
    win_process_state_t *st = windows_get_or_create_process_state(curr);
    if (!st) {
        return -2;
    }

    uint32_t slot = 0U;
    uint32_t gen = 0U;
    if (!NT_SUCCESS(win_object_alloc(st, WIN_OBJ_CAPABILITY, cap, &slot, &gen))) {
        return -3;
    }

    nt_handle_t handle = NT_HANDLE_NULL;
    nt_status_t status =
        win_handle_alloc(st, slot, gen, NT_GENERIC_READ | NT_GENERIC_WRITE | NT_SYNCHRONIZE,
                         0U, &handle);
    win_object_header_t *obj = win_object_get(st, slot, gen);
    if (obj) {
        win_object_unref(obj);
    }
    if (!NT_SUCCESS(status)) {
        return -4;
    }

    *out_handle = handle;
    return 0;
}

int winnt_handle_lpc(subsys_instance_t *env, nt_handle_t port_handle, void *message_buffer) {
    (void)env;
    (void)port_handle;
    (void)message_buffer;
    return (int)NT_STATUS_NOT_IMPLEMENTED;
}

const personality_ops_t *personality_windows_get_ops(void) {
    return &windows_personality_ops;
}
