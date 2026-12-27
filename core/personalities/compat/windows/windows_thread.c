/* SPDX-License-Identifier: MIT */
#include "windows_internal.h"

#include "lib/base/string.h"
#include "process/user_thread.h"
#include "syscall/usercopy.h"
#include "time/ktime.h"

/*
 * Windows NT Thread & Process Lifecycle Syscalls.
 *
 * Maps directly onto Bharat-OS's native user_thread primitives (process/user_thread.h)
 * without introducing a separate scheduler or process database.
 */

#define NT_100NS_TO_NS          100ULL
#define WIN_STACK_ALIGN_MASK    0xFULL /* 16-byte stack alignment */

extern bh_operation_result_t bh_sys_thread_exit(bh_syscall_ctx_t *ctx);

win_object_header_t *windows_ensure_thread_object(win_process_state_t *st, bh_thread_t *thread) {
    if (!st || !thread) {
        return NULL;
    }

    uint32_t slot = 0U;
    uint32_t gen = 0U;
    if (win_unpack_obj_token(thread->personality_data[WIN_THREAD_DATA_OBJ_TOKEN], &slot, &gen)) {
        win_object_header_t *existing = win_object_get(st, slot, gen);
        if (existing && existing->type == WIN_OBJ_THREAD) {
            return existing;
        }
    }

    if (win_object_alloc(st, WIN_OBJ_THREAD, 0U, &slot, &gen) != NT_STATUS_SUCCESS) {
        return NULL;
    }
    win_object_header_t *obj = win_object_get(st, slot, gen);
    if (!obj) {
        return NULL;
    }
    obj->kernel_id = thread->thread_id;
    obj->aux_va = thread->personality_data[WIN_THREAD_DATA_TEB_VA];
    obj->exit_status = NT_STATUS_PENDING;
    obj->signaled = 0U;
    obj->terminated = 0U;

    thread->personality_data[WIN_THREAD_DATA_OBJ_TOKEN] = win_pack_obj_token(slot, gen);
    return obj;
}

static const bh_thread_t *another_live_thread(const bh_syscall_ctx_t *ctx) {
    uint32_t cursor = 0U;
    const bh_thread_t *thread;
    do {
        thread = process_next_thread(ctx->process->process_id, &cursor);
    } while (thread && thread == ctx->thread);
    return thread;
}

/*
 * NtCreateThreadEx(ArgsPtr)
 *
 * Validates user stack bounds/alignment, copies arguments safely before use (TOCTOU-safe),
 * creates a native Bharat-OS thread, attaches optional TEB pointer, allocates a capability-backed
 * thread handle, and rolls back completely if user_thread_release() fails.
 */
bh_operation_result_t win_sys_nt_create_thread_ex(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process || !ctx->thread) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }

    const uintptr_t args_va = ctx->regs.arg[0];
    if (args_va == 0U) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }

    nt_create_thread_ex_args_t args;
    memset(&args, 0, sizeof(args));
    if (bh_copy_from_user(&args, (const void *)args_va, sizeof(args)) != BH_OK) {
        return bh_op_result_value(NT_STATUS_ACCESS_VIOLATION);
    }

    /* Validate start routine and 16-byte aligned user stack. */
    if (args.start_routine == 0U || args.stack_top == 0U) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }
    if ((args.stack_top & WIN_STACK_ALIGN_MASK) != 0U) {
        return bh_op_result_value(NT_STATUS_DATATYPE_MISALIGNMENT);
    }
    if ((args.create_flags & ~NT_THREAD_CREATE_FLAG_CREATE_SUSPENDED) != 0U) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }

    win_process_state_t *st = windows_get_or_create_process_state(ctx->process);
    if (!st) {
        return bh_op_result_value(NT_STATUS_NO_MEMORY);
    }

    win_object_header_t *proc_obj = windows_get_self_process_object(st);
    if (proc_obj && proc_obj->terminated) {
        return bh_op_result_value(NT_STATUS_PROCESS_IS_TERMINATING);
    }

    arch_user_entry_t entry;
    memset(&entry, 0, sizeof(entry));
    const kstatus_t entry_status =
        arch_user_entry_copy(&entry, ctx->process->addr_space, ctx->frame, (uintptr_t)args.stack_top);
    if (entry_status != K_OK) {
        return bh_op_result_value(nt_status_from_bh_status(entry_status));
    }

    const uintptr_t teb_tp = (uintptr_t)args.teb_va;
    const bool tp_in_regs =
        (teb_tp != 0U) ? arch_user_entry_set_thread_pointer(&entry, &teb_tp) : false;

    /* Fail immediately on quota/resource exhaustion (no arbitrary sleep retries). */
    bh_thread_t *thread = user_thread_create(ctx->process, &entry);
    if (!thread) {
        return bh_op_result_value(NT_STATUS_INSUFFICIENT_RESOURCES);
    }

    if (teb_tp != 0U && !tp_in_regs) {
        const kstatus_t tp_status = sched_give_thread_pointer(thread, teb_tp);
        if (tp_status != K_OK) {
            (void)thread_destroy(thread);
            return bh_op_result_value(nt_status_from_bh_status(tp_status));
        }
    }

    thread->personality_data[WIN_THREAD_DATA_TEB_VA] = args.teb_va;

    uint32_t obj_slot = 0U;
    uint32_t obj_gen = 0U;
    nt_status_t status = win_object_alloc(st, WIN_OBJ_THREAD, 0U, &obj_slot, &obj_gen);
    if (!NT_SUCCESS(status)) {
        (void)thread_destroy(thread);
        return bh_op_result_value(status);
    }

    win_object_header_t *thread_obj = win_object_get(st, obj_slot, obj_gen);
    thread_obj->kernel_id = thread->thread_id;
    thread_obj->aux_va = args.teb_va;
    thread_obj->exit_status = NT_STATUS_PENDING;
    thread->personality_data[WIN_THREAD_DATA_OBJ_TOKEN] = win_pack_obj_token(obj_slot, obj_gen);

    const nt_access_mask_t access =
        (args.desired_access != 0U) ? args.desired_access : NT_THREAD_ALL_ACCESS;
    nt_handle_t handle = NT_HANDLE_NULL;
    status = win_handle_alloc(st, obj_slot, obj_gen, access, 0U, &handle);
    if (!NT_SUCCESS(status)) {
        win_object_unref(thread_obj);
        (void)thread_destroy(thread);
        return bh_op_result_value(status);
    }

    if (args.teb_va != 0U) {
        const uint64_t stack_limit =
            (args.stack_size != 0U && args.stack_top > args.stack_size)
                ? (args.stack_top - args.stack_size)
                : 0U;
        status = win_teb_init_user((uintptr_t)args.teb_va, args.stack_top, stack_limit,
                                   ctx->process->process_id, thread->thread_id, st->peb_va);
        if (!NT_SUCCESS(status)) {
            (void)win_handle_close_internal(st, handle);
            win_object_unref(thread_obj);
            (void)thread_destroy(thread);
            return bh_op_result_value(status);
        }
    }

    if (args.out_handle_va != 0U) {
        if (bh_copy_to_user((void *)(uintptr_t)args.out_handle_va, &handle, sizeof(handle)) != BH_OK) {
            (void)win_handle_close_internal(st, handle);
            win_object_unref(thread_obj);
            (void)thread_destroy(thread);
            return bh_op_result_value(NT_STATUS_ACCESS_VIOLATION);
        }
    }

    const kstatus_t rel_status = user_thread_release(thread, 0U, 0U);
    if (rel_status != K_OK) {
        /* Explicit rollback: do not leave a valid handle for a thread that never started. */
        if (args.out_handle_va != 0U) {
            const nt_handle_t null_handle = NT_HANDLE_NULL;
            (void)bh_copy_to_user((void *)(uintptr_t)args.out_handle_va, &null_handle, sizeof(null_handle));
        }
        (void)win_handle_close_internal(st, handle);
        win_object_unref(thread_obj);
        return bh_op_result_value(nt_status_from_bh_status(rel_status));
    }

    st->active_thread_count++;
    return bh_op_result_value(NT_STATUS_SUCCESS);
}

/*
 * NtTerminateThread(ThreadHandle, ExitStatus)
 *
 * Marks the thread object terminated + signaled with retained exit_status so open
 * HANDLEs remain valid for NtWaitForSingleObject / NtQueryInformationThread until NtClose.
 */
bh_operation_result_t win_sys_nt_terminate_thread(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process || !ctx->thread) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }

    win_process_state_t *st = windows_get_or_create_process_state(ctx->process);
    if (!st) {
        return bh_op_result_value(NT_STATUS_NO_MEMORY);
    }

    const nt_handle_t handle = (nt_handle_t)ctx->regs.arg[0];
    const nt_status_t exit_status = (nt_status_t)ctx->regs.arg[1];

    /* NT allows NULL handle in NtTerminateThread to mean current thread. */
    const nt_handle_t effective = (handle == NT_HANDLE_NULL) ? NT_CURRENT_THREAD_HANDLE : handle;

    win_object_header_t *obj = NULL;
    nt_status_t status = win_handle_resolve(st, ctx->thread, effective, WIN_OBJ_THREAD,
                                            NT_THREAD_TERMINATE, &obj, NULL);
    if (!NT_SUCCESS(status)) {
        return bh_op_result_value(status);
    }

    obj->exit_status = exit_status;
    obj->terminated = 1U;
    win_sync_signal_object(ctx->process, obj, true);

    const bool is_self = (effective == NT_CURRENT_THREAD_HANDLE) ||
                         (obj->kernel_id == ctx->thread->thread_id);
    if (!is_self) {
        return bh_op_result_value(NT_STATUS_NOT_IMPLEMENTED);
    }

    if (st->active_thread_count > 0U) {
        st->active_thread_count--;
    }

    /*
     * BH-PT-001 seam: Until independent process/primary-thread lifetimes land in the
     * core scheduler, keep primary thread alive until sibling threads finish so
     * ExitThread() on the main thread does not prematurely kill the process.
     */
    if (ctx->process->main_thread == ctx->thread) {
        const bh_thread_t *other;
        while ((other = another_live_thread(ctx)) != NULL) {
            (void)user_thread_wait_for_end(ctx->process, other->thread_id);
        }
    }

    /* Release the execution reference (open handles still retain obj). */
    win_object_unref(obj);
    return bh_sys_thread_exit(ctx);
}

/*
 * NtTerminateProcess(ProcessHandle, ExitStatus)
 */
bh_operation_result_t win_sys_nt_terminate_process(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process || !ctx->thread) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }

    win_process_state_t *st = windows_get_or_create_process_state(ctx->process);
    if (!st) {
        return bh_op_result_value(NT_STATUS_NO_MEMORY);
    }

    const nt_handle_t handle = (nt_handle_t)ctx->regs.arg[0];
    const nt_status_t exit_status = (nt_status_t)ctx->regs.arg[1];
    const nt_handle_t effective = (handle == NT_HANDLE_NULL) ? NT_CURRENT_PROCESS_HANDLE : handle;

    win_object_header_t *obj = NULL;
    nt_status_t status = win_handle_resolve(st, ctx->thread, effective, WIN_OBJ_PROCESS,
                                            NT_PROCESS_TERMINATE, &obj, NULL);
    if (!NT_SUCCESS(status)) {
        return bh_op_result_value(status);
    }

    obj->exit_status = exit_status;
    obj->terminated = 1U;
    win_sync_signal_object(ctx->process, obj, true);

    (void)process_end_threads(ctx->process);
    return bh_sys_thread_exit(ctx);
}

/*
 * NtQueryInformationProcess(ProcessHandle, ProcessInformationClass,
 *                           ProcessInformation, ProcessInformationLength, ReturnLength)
 */
bh_operation_result_t win_sys_nt_query_information_process(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }
    win_process_state_t *st = windows_get_or_create_process_state(ctx->process);
    if (!st) {
        return bh_op_result_value(NT_STATUS_NO_MEMORY);
    }

    const nt_handle_t handle = (nt_handle_t)ctx->regs.arg[0];
    const uint32_t info_class = (uint32_t)ctx->regs.arg[1];
    const uintptr_t info_va = ctx->regs.arg[2];
    const uint32_t info_len = (uint32_t)ctx->regs.arg[3];
    const uintptr_t ret_len_va = ctx->regs.arg[4];

    if (info_class != NT_PROCESS_BASIC_INFORMATION) {
        return bh_op_result_value(NT_STATUS_INVALID_INFO_CLASS);
    }

    win_object_header_t *obj = NULL;
    nt_status_t status = win_handle_resolve(st, ctx->thread, handle, WIN_OBJ_PROCESS,
                                            NT_PROCESS_QUERY_INFORMATION, &obj, NULL);
    if (!NT_SUCCESS(status)) {
        return bh_op_result_value(status);
    }

    const uint32_t required = (uint32_t)sizeof(nt_process_basic_info_t);
    if (info_len < required || info_va == 0U) {
        if (ret_len_va != 0U) {
            (void)bh_copy_to_user((void *)ret_len_va, &required, sizeof(required));
        }
        return bh_op_result_value(NT_STATUS_INFO_LENGTH_MISMATCH);
    }

    nt_process_basic_info_t info;
    memset(&info, 0, sizeof(info));
    info.exit_status = obj->exit_status;
    info.peb_base_address = st->peb_va;
    info.affinity_mask = ctx->thread ? sched_allowed_cpus(ctx->thread) : 1ULL;
    info.base_priority = 8; /* Normal Win32 priority class */
    info.unique_process_id = obj->kernel_id;
    info.inherited_from_unique_process_id = 0ULL;

    if (bh_copy_to_user((void *)info_va, &info, sizeof(info)) != BH_OK) {
        return bh_op_result_value(NT_STATUS_ACCESS_VIOLATION);
    }
    if (ret_len_va != 0U) {
        if (bh_copy_to_user((void *)ret_len_va, &required, sizeof(required)) != BH_OK) {
            return bh_op_result_value(NT_STATUS_ACCESS_VIOLATION);
        }
    }

    return bh_op_result_value(NT_STATUS_SUCCESS);
}

/*
 * NtQueryInformationThread(ThreadHandle, ThreadInformationClass,
 *                          ThreadInformation, ThreadInformationLength, ReturnLength)
 */
bh_operation_result_t win_sys_nt_query_information_thread(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }
    win_process_state_t *st = windows_get_or_create_process_state(ctx->process);
    if (!st) {
        return bh_op_result_value(NT_STATUS_NO_MEMORY);
    }

    const nt_handle_t handle = (nt_handle_t)ctx->regs.arg[0];
    const uint32_t info_class = (uint32_t)ctx->regs.arg[1];
    const uintptr_t info_va = ctx->regs.arg[2];
    const uint32_t info_len = (uint32_t)ctx->regs.arg[3];
    const uintptr_t ret_len_va = ctx->regs.arg[4];

    if (info_class != NT_THREAD_BASIC_INFORMATION) {
        return bh_op_result_value(NT_STATUS_INVALID_INFO_CLASS);
    }

    win_object_header_t *obj = NULL;
    nt_status_t status = win_handle_resolve(st, ctx->thread, handle, WIN_OBJ_THREAD,
                                            NT_THREAD_QUERY_INFORMATION, &obj, NULL);
    if (!NT_SUCCESS(status)) {
        return bh_op_result_value(status);
    }

    const uint32_t required = (uint32_t)sizeof(nt_thread_basic_info_t);
    if (info_len < required || info_va == 0U) {
        if (ret_len_va != 0U) {
            (void)bh_copy_to_user((void *)ret_len_va, &required, sizeof(required));
        }
        return bh_op_result_value(NT_STATUS_INFO_LENGTH_MISMATCH);
    }

    nt_thread_basic_info_t info;
    memset(&info, 0, sizeof(info));
    info.exit_status = obj->exit_status;
    info.teb_base_address = obj->aux_va;
    info.client_id.unique_process = ctx->process->process_id;
    info.client_id.unique_thread = obj->kernel_id;
    info.affinity_mask = ctx->thread ? sched_allowed_cpus(ctx->thread) : 1ULL;
    info.priority = 8;
    info.base_priority = 8;

    if (bh_copy_to_user((void *)info_va, &info, sizeof(info)) != BH_OK) {
        return bh_op_result_value(NT_STATUS_ACCESS_VIOLATION);
    }
    if (ret_len_va != 0U) {
        if (bh_copy_to_user((void *)ret_len_va, &required, sizeof(required)) != BH_OK) {
            return bh_op_result_value(NT_STATUS_ACCESS_VIOLATION);
        }
    }

    return bh_op_result_value(NT_STATUS_SUCCESS);
}

/*
 * NtYieldExecution() - Path B CPU-local syscall (runs_on_any_cpu = true).
 */
bh_operation_result_t win_sys_nt_yield_execution(bh_syscall_ctx_t *ctx) {
    (void)ctx;
    bh_thread_yield();
    return bh_op_result_value(NT_STATUS_SUCCESS);
}

/*
 * NtDelayExecution(Alertable, DelayIntervalPtr)
 * Uses monotonic bh_ktime_now() deadlines (zero spin-count waits).
 * Negative NT interval = relative delay in 100ns units; 0 = yield.
 */
bh_operation_result_t win_sys_nt_delay_execution(bh_syscall_ctx_t *ctx) {
    if (!ctx) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }
    const uintptr_t interval_va = ctx->regs.arg[1];
    if (interval_va == 0U) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }

    nt_large_integer_t interval = 0;
    if (bh_copy_from_user(&interval, (const void *)interval_va, sizeof(interval)) != BH_OK) {
        return bh_op_result_value(NT_STATUS_ACCESS_VIOLATION);
    }

    if (interval == 0) {
        bh_thread_yield();
        return bh_op_result_value(NT_STATUS_SUCCESS);
    }

    /* Positive values are absolute NT FILETIME (1601 epoch), unsupported without RTC epoch. */
    if (interval > 0) {
        return bh_op_result_value(NT_STATUS_NOT_IMPLEMENTED);
    }

    const uint64_t rel_100ns = (uint64_t)(-(interval + 1)) + 1ULL;
    const uint64_t delay_ns = (rel_100ns >= (UINT64_MAX / NT_100NS_TO_NS))
                                  ? UINT64_MAX
                                  : (rel_100ns * NT_100NS_TO_NS);
    const uint64_t now = bh_ktime_now();
    const uint64_t deadline = (delay_ns > UINT64_MAX - now) ? UINT64_MAX : (now + delay_ns);

    while (bh_ktime_now() < deadline) {
        const uint64_t remaining = deadline - bh_ktime_now();
        const uint64_t ticks = sched_ticks_for_ns(remaining);
        sched_sleep(ticks != 0U ? ticks : 1U);
    }

    return bh_op_result_value(NT_STATUS_SUCCESS);
}
