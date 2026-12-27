/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_WINDOWS_INTERNAL_H
#define BHARAT_WINDOWS_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nt_status.h"
#include "nt_syscall_numbers.h"
#include "nt_types.h"
#include "sched/sched.h"
#include "trap/syscall_context.h"

/*
 * Bharat-OS Windows/NT Personality Internal State
 *
 * Ownership model:
 * - All per-process Windows state lives in proc->personality_data and is owned
 *   by the process's home CPU (freed in personality_ops_t.process_ended).
 * - No global mutable tables exist across processes or CPUs.
 * - Per-thread personality_data[2] stores:
 *     [0] WIN_THREAD_DATA_TEB_VA:    userspace TEB virtual address
 *     [1] WIN_THREAD_DATA_OBJ_TOKEN: packed (generation << 32) | (slot + 1)
 */

#define WIN_THREAD_DATA_TEB_VA      0U
#define WIN_THREAD_DATA_OBJ_TOKEN   1U

#define WIN_MAX_HANDLES             64U
#define WIN_MAX_OBJECTS             64U

#define WIN_HANDLE_FLAG_INHERIT             (1U << 0)
#define WIN_HANDLE_FLAG_PROTECT_FROM_CLOSE  (1U << 1)

/* NT handles are multiples of 4 starting at 0x4 */
#define WIN_HANDLE_STEP             4U

typedef enum win_obj_type {
    WIN_OBJ_NONE = 0,
    WIN_OBJ_PROCESS = 1,
    WIN_OBJ_THREAD = 2,
    WIN_OBJ_EVENT = 3,
    WIN_OBJ_PORT = 4,
    WIN_OBJ_CAPABILITY = 5,
} win_obj_type_t;

typedef struct win_object_header {
    win_obj_type_t  type;
    uint32_t        in_use;
    uint32_t        generation;
    uint32_t        ref_count;      /* handle + execution references */
    uint32_t        handle_count;   /* open NT handles referencing this object */
    uint32_t        backing_cap;    /* Bharat-OS capability token */
    uint32_t        signaled;       /* 0 = nonsignaled, 1 = signaled */
    nt_status_t     exit_status;    /* retained post-exit status for process/thread */
    uint64_t        kernel_id;      /* native process_id or thread_id */
    uint64_t        aux_va;         /* PEB VA (process) or TEB VA (thread) */
    nt_event_type_t event_type;     /* manual vs auto reset for WIN_OBJ_EVENT */
    uint8_t         terminated;     /* execution ended; retained until ref_count == 0 */
    uint8_t         reserved[3];
} win_object_header_t;

typedef struct win_handle_entry {
    uint32_t         in_use;
    uint32_t         obj_slot;
    uint32_t         obj_generation;
    nt_access_mask_t granted_access;
    uint32_t         flags;
} win_handle_entry_t;

typedef struct win_process_state {
    uint32_t            self_proc_slot;
    uint32_t            self_proc_gen;
    uint32_t            active_thread_count;
    uint32_t            next_generation;
    uint64_t            peb_va;
    win_object_header_t objects[WIN_MAX_OBJECTS];
    win_handle_entry_t  handles[WIN_MAX_HANDLES];
} win_process_state_t;

/* Pack/unpack object slot + generation for bh_thread_t.personality_data[1] */
static inline uint64_t win_pack_obj_token(uint32_t slot, uint32_t gen) {
    return (((uint64_t)gen) << 32) | (uint64_t)(slot + 1U);
}

static inline bool win_unpack_obj_token(uint64_t token, uint32_t *out_slot, uint32_t *out_gen) {
    const uint32_t raw_slot = (uint32_t)(token & 0xFFFFFFFFU);
    if (raw_slot == 0U || raw_slot > WIN_MAX_OBJECTS) {
        return false;
    }
    *out_slot = raw_slot - 1U;
    *out_gen = (uint32_t)(token >> 32);
    return true;
}

/* Process state lifecycle (windows_process.c) */
win_process_state_t *windows_get_or_create_process_state(bh_process_t *proc);
void windows_destroy_process_state(bh_process_t *proc);
win_object_header_t *windows_get_self_process_object(win_process_state_t *st);

/* Object & handle management (windows_handle.c) */
nt_status_t win_object_alloc(win_process_state_t *st, win_obj_type_t type,
                             uint32_t backing_cap, uint32_t *out_slot, uint32_t *out_gen);
win_object_header_t *win_object_get(win_process_state_t *st, uint32_t slot, uint32_t gen);
void win_object_ref(win_object_header_t *obj);
void win_object_unref(win_object_header_t *obj);

nt_status_t win_handle_alloc(win_process_state_t *st, uint32_t obj_slot, uint32_t obj_gen,
                             nt_access_mask_t granted_access, uint32_t flags,
                             nt_handle_t *out_handle);
nt_status_t win_handle_resolve(win_process_state_t *st, bh_thread_t *current_thread,
                               nt_handle_t handle, win_obj_type_t expected_type,
                               nt_access_mask_t required_access,
                               win_object_header_t **out_obj,
                               nt_access_mask_t *out_granted_access);
nt_status_t win_handle_close_internal(win_process_state_t *st, nt_handle_t handle);

/* Handle syscalls (windows_handle.c) */
bh_operation_result_t win_sys_nt_close(bh_syscall_ctx_t *ctx);
bh_operation_result_t win_sys_nt_duplicate_object(bh_syscall_ctx_t *ctx);
bh_operation_result_t win_sys_nt_query_object(bh_syscall_ctx_t *ctx);

/* Thread & process lifecycle syscalls (windows_thread.c) */
bh_operation_result_t win_sys_nt_create_thread_ex(bh_syscall_ctx_t *ctx);
bh_operation_result_t win_sys_nt_terminate_thread(bh_syscall_ctx_t *ctx);
bh_operation_result_t win_sys_nt_terminate_process(bh_syscall_ctx_t *ctx);
bh_operation_result_t win_sys_nt_query_information_process(bh_syscall_ctx_t *ctx);
bh_operation_result_t win_sys_nt_query_information_thread(bh_syscall_ctx_t *ctx);
bh_operation_result_t win_sys_nt_yield_execution(bh_syscall_ctx_t *ctx);
bh_operation_result_t win_sys_nt_delay_execution(bh_syscall_ctx_t *ctx);
win_object_header_t *windows_ensure_thread_object(win_process_state_t *st, bh_thread_t *thread);

/* Synchronization syscalls (windows_sync.c) */
bh_operation_result_t win_sys_nt_create_event(bh_syscall_ctx_t *ctx);
bh_operation_result_t win_sys_nt_set_event(bh_syscall_ctx_t *ctx);
bh_operation_result_t win_sys_nt_reset_event(bh_syscall_ctx_t *ctx);
bh_operation_result_t win_sys_nt_clear_event(bh_syscall_ctx_t *ctx);
bh_operation_result_t win_sys_nt_wait_for_single_object(bh_syscall_ctx_t *ctx);
bh_operation_result_t win_sys_nt_wait_for_alert_by_thread_id(bh_syscall_ctx_t *ctx);
bh_operation_result_t win_sys_nt_alert_thread_by_thread_id(bh_syscall_ctx_t *ctx);
void win_sync_signal_object(const bh_process_t *proc, win_object_header_t *obj, bool wake_all);

/* TEB/PEB helpers (windows_teb_peb.c) */
nt_status_t win_teb_init_user(uintptr_t teb_va, uint64_t stack_base, uint64_t stack_limit,
                              uint64_t pid, uint64_t tid, uint64_t peb_va);
nt_status_t win_peb_init_user(uintptr_t peb_va, uint64_t image_base, uint32_t num_cpus);
bh_operation_result_t win_sys_nt_get_current_teb(bh_syscall_ctx_t *ctx);

#endif /* BHARAT_WINDOWS_INTERNAL_H */
