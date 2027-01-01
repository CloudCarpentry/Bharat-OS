/* SPDX-License-Identifier: MIT */
#include "windows_internal.h"

#include "process/user_thread.h"
#include "syscall/usercopy.h"
#include "time/ktime.h"

/*
 * Windows NT Synchronization & Wait Primitives.
 *
 * Built over Bharat-OS native wait mechanisms (user_word_wait / thread_wake /
 * monotonic bh_ktime_now deadlines) with clean seams for BH-PT-008's universal
 * park/unpark engine.
 */

#define NT_100NS_TO_NS  100ULL

void win_sync_signal_object(const bh_process_t *proc, win_object_header_t *obj, bool wake_all) {
    if (!obj) {
        return;
    }
    obj->signaled = 1U;
    if (proc) {
        const uint32_t max_wake = wake_all ? UINT32_MAX : 1U;
        (void)thread_wake(proc, THREAD_WAIT_WORD, (uint64_t)(uintptr_t)&obj->signaled,
                          UINT32_MAX, max_wake);
    }
}

/*
 * NtCreateEvent(EventHandleOutPtr, DesiredAccess, EventType, InitialState)
 */
bh_operation_result_t win_sys_nt_create_event(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }
    const uintptr_t out_handle_va = ctx->regs.arg[0];
    const nt_access_mask_t desired_access = (nt_access_mask_t)ctx->regs.arg[1];
    const uint32_t event_type = (uint32_t)ctx->regs.arg[2];
    const uint32_t initial_state = (uint32_t)ctx->regs.arg[3];

    if (out_handle_va == 0U ||
        (event_type != NT_NOTIFICATION_EVENT && event_type != NT_SYNCHRONIZATION_EVENT)) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }

    win_process_state_t *st = windows_get_or_create_process_state(ctx->process);
    if (!st) {
        return bh_op_result_value(NT_STATUS_NO_MEMORY);
    }

    uint32_t slot = 0U;
    uint32_t gen = 0U;
    nt_status_t status = win_object_alloc(st, WIN_OBJ_EVENT, 0U, &slot, &gen);
    if (!NT_SUCCESS(status)) {
        return bh_op_result_value(status);
    }

    win_object_header_t *obj = win_object_get(st, slot, gen);
    obj->event_type = (nt_event_type_t)event_type;
    obj->signaled = (initial_state != 0U) ? 1U : 0U;

    const nt_access_mask_t access =
        (desired_access != 0U) ? desired_access : NT_EVENT_ALL_ACCESS;
    nt_handle_t handle = NT_HANDLE_NULL;
    status = win_handle_alloc(st, slot, gen, access, 0U, &handle);
    if (!NT_SUCCESS(status)) {
        win_object_unref(obj);
        return bh_op_result_value(status);
    }

    /* Transfer initial creation ownership to the handle table. */
    win_object_unref(obj);

    if (bh_copy_to_user((void *)out_handle_va, &handle, sizeof(handle)) != BH_OK) {
        (void)win_handle_close_internal(st, handle);
        return bh_op_result_value(NT_STATUS_ACCESS_VIOLATION);
    }

    return bh_op_result_value(NT_STATUS_SUCCESS);
}

/*
 * NtSetEvent(EventHandle, PreviousStateOutPtr)
 */
bh_operation_result_t win_sys_nt_set_event(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }
    win_process_state_t *st = windows_get_or_create_process_state(ctx->process);
    if (!st) {
        return bh_op_result_value(NT_STATUS_NO_MEMORY);
    }

    const nt_handle_t handle = (nt_handle_t)ctx->regs.arg[0];
    const uintptr_t prev_va = ctx->regs.arg[1];

    win_object_header_t *obj = NULL;
    nt_status_t status = win_handle_resolve(st, ctx->thread, handle, WIN_OBJ_EVENT,
                                            NT_EVENT_MODIFY_STATE, &obj, NULL);
    if (!NT_SUCCESS(status)) {
        return bh_op_result_value(status);
    }

    const int32_t prev = (int32_t)obj->signaled;
    const bool wake_all = (obj->event_type == NT_NOTIFICATION_EVENT);
    win_sync_signal_object(ctx->process, obj, wake_all);

    if (prev_va != 0U) {
        if (bh_copy_to_user((void *)prev_va, &prev, sizeof(prev)) != BH_OK) {
            return bh_op_result_value(NT_STATUS_ACCESS_VIOLATION);
        }
    }

    return bh_op_result_value(NT_STATUS_SUCCESS);
}

/*
 * NtResetEvent(EventHandle, PreviousStateOutPtr)
 */
bh_operation_result_t win_sys_nt_reset_event(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }
    win_process_state_t *st = windows_get_or_create_process_state(ctx->process);
    if (!st) {
        return bh_op_result_value(NT_STATUS_NO_MEMORY);
    }

    const nt_handle_t handle = (nt_handle_t)ctx->regs.arg[0];
    const uintptr_t prev_va = ctx->regs.arg[1];

    win_object_header_t *obj = NULL;
    nt_status_t status = win_handle_resolve(st, ctx->thread, handle, WIN_OBJ_EVENT,
                                            NT_EVENT_MODIFY_STATE, &obj, NULL);
    if (!NT_SUCCESS(status)) {
        return bh_op_result_value(status);
    }

    const int32_t prev = (int32_t)obj->signaled;
    obj->signaled = 0U;

    if (prev_va != 0U) {
        if (bh_copy_to_user((void *)prev_va, &prev, sizeof(prev)) != BH_OK) {
            return bh_op_result_value(NT_STATUS_ACCESS_VIOLATION);
        }
    }

    return bh_op_result_value(NT_STATUS_SUCCESS);
}

/*
 * NtClearEvent(EventHandle)
 */
bh_operation_result_t win_sys_nt_clear_event(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }
    win_process_state_t *st = windows_get_or_create_process_state(ctx->process);
    if (!st) {
        return bh_op_result_value(NT_STATUS_NO_MEMORY);
    }

    const nt_handle_t handle = (nt_handle_t)ctx->regs.arg[0];
    win_object_header_t *obj = NULL;
    nt_status_t status = win_handle_resolve(st, ctx->thread, handle, WIN_OBJ_EVENT,
                                            NT_EVENT_MODIFY_STATE, &obj, NULL);
    if (!NT_SUCCESS(status)) {
        return bh_op_result_value(status);
    }

    obj->signaled = 0U;
    return bh_op_result_value(NT_STATUS_SUCCESS);
}

static bool try_consume_signal(win_object_header_t *obj) {
    if (!obj || obj->signaled == 0U) {
        return false;
    }
    if (obj->type == WIN_OBJ_EVENT && obj->event_type == NT_SYNCHRONIZATION_EVENT) {
        obj->signaled = 0U;
    }
    return true;
}

/*
 * NtWaitForSingleObject(Handle, Alertable, TimeoutPtr)
 *
 * Supports waitable WIN_OBJ_EVENT, WIN_OBJ_THREAD, and WIN_OBJ_PROCESS handles.
 * Uses monotonic bh_ktime_now() deadlines (zero spin-count waits).
 */
bh_operation_result_t win_sys_nt_wait_for_single_object(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }
    win_process_state_t *st = windows_get_or_create_process_state(ctx->process);
    if (!st) {
        return bh_op_result_value(NT_STATUS_NO_MEMORY);
    }

    const nt_handle_t handle = (nt_handle_t)ctx->regs.arg[0];
    const uintptr_t timeout_va = ctx->regs.arg[2];

    win_object_header_t *obj = NULL;
    nt_status_t status = win_handle_resolve(st, ctx->thread, handle, WIN_OBJ_NONE,
                                            NT_SYNCHRONIZE, &obj, NULL);
    if (!NT_SUCCESS(status)) {
        return bh_op_result_value(status);
    }

    if (obj->type != WIN_OBJ_EVENT && obj->type != WIN_OBJ_THREAD &&
        obj->type != WIN_OBJ_PROCESS) {
        return bh_op_result_value(NT_STATUS_OBJECT_TYPE_MISMATCH);
    }

    /* Fast path: object is already signaled. */
    if (try_consume_signal(obj)) {
        return bh_op_result_value(NT_STATUS_WAIT_0);
    }

    bool infinite = true;
    uint64_t deadline = UINT64_MAX;
    if (timeout_va != 0U) {
        nt_large_integer_t interval = 0;
        if (bh_copy_from_user(&interval, (const void *)timeout_va, sizeof(interval)) != BH_OK) {
            return bh_op_result_value(NT_STATUS_ACCESS_VIOLATION);
        }
        if (interval == 0) {
            return bh_op_result_value(NT_STATUS_TIMEOUT);
        }
        if (interval > 0) {
            return bh_op_result_value(NT_STATUS_NOT_IMPLEMENTED);
        }
        infinite = false;
        const uint64_t rel_100ns = (uint64_t)(-(interval + 1)) + 1ULL;
        const uint64_t delay_ns = (rel_100ns >= (UINT64_MAX / NT_100NS_TO_NS))
                                      ? UINT64_MAX
                                      : (rel_100ns * NT_100NS_TO_NS);
        const uint64_t now = bh_ktime_now();
        deadline = (delay_ns > UINT64_MAX - now) ? UINT64_MAX : (now + delay_ns);
    }

    /* Native thread join fast-path for infinite thread waits. */
    if (infinite && obj->type == WIN_OBJ_THREAD && obj->kernel_id != 0U) {
        (void)user_thread_wait_for_end(ctx->process, obj->kernel_id);
        return bh_op_result_value(NT_STATUS_WAIT_0);
    }

    /*
     * BH-PT-008 seam: Replace timed sleep loop with keyed kernel waitqueue park
     * once the unified Bharat synchronization engine lands.
     */
    while (infinite || bh_ktime_now() < deadline) {
        if (try_consume_signal(obj)) {
            return bh_op_result_value(NT_STATUS_WAIT_0);
        }
        sched_sleep(1U);
    }

    if (try_consume_signal(obj)) {
        return bh_op_result_value(NT_STATUS_WAIT_0);
    }
    return bh_op_result_value(NT_STATUS_TIMEOUT);
}

/*
 * NtWaitForAlertByThreadId(Address, ExpectedValue, TimeoutPtr)
 * Keyed userspace word wait backing Win32 WaitOnAddress().
 */
bh_operation_result_t win_sys_nt_wait_for_alert_by_thread_id(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }

    const uintptr_t address = ctx->regs.arg[0];
    const uint32_t expected = (uint32_t)ctx->regs.arg[1];
    const uintptr_t timeout_va = ctx->regs.arg[2];

    if (address == 0U || (address % sizeof(uint32_t)) != 0U) {
        return bh_op_result_value(NT_STATUS_DATATYPE_MISALIGNMENT);
    }

    uint64_t until = THREAD_WAIT_FOREVER;
    if (timeout_va != 0U) {
        nt_large_integer_t interval = 0;
        if (bh_copy_from_user(&interval, (const void *)timeout_va, sizeof(interval)) != BH_OK) {
            return bh_op_result_value(NT_STATUS_ACCESS_VIOLATION);
        }
        if (interval > 0) {
            return bh_op_result_value(NT_STATUS_NOT_IMPLEMENTED);
        }
        if (interval == 0) {
            until = 0U;
        } else {
            const uint64_t rel_100ns = (uint64_t)(-(interval + 1)) + 1ULL;
            const uint64_t delay_ns = (rel_100ns >= (UINT64_MAX / NT_100NS_TO_NS))
                                          ? UINT64_MAX
                                          : (rel_100ns * NT_100NS_TO_NS);
            const uint64_t now = bh_ktime_now();
            until = sched_time_at_ns(delay_ns > UINT64_MAX - now ? UINT64_MAX : now + delay_ns);
        }
    }

    const kstatus_t st = user_word_wait(address, expected, UINT32_MAX, until);
    if (st == K_OK) {
        return bh_op_result_value(NT_STATUS_SUCCESS);
    }
    if (st == K_ERR_AGAIN) {
        /* Value already changed before parking: Wake/WaitOnAddress completes cleanly. */
        return bh_op_result_value(NT_STATUS_SUCCESS);
    }
    if (st == K_ERR_TIMEOUT) {
        return bh_op_result_value(NT_STATUS_TIMEOUT);
    }
    return bh_op_result_value(nt_status_from_bh_status(st));
}

/*
 * NtAlertThreadByThreadId(Address, WakeCount)
 * Keyed wake backing Win32 WakeByAddressSingle() (WakeCount=1) and
 * WakeByAddressAll() (WakeCount=UINT32_MAX).
 */
bh_operation_result_t win_sys_nt_alert_thread_by_thread_id(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }

    const uintptr_t address = ctx->regs.arg[0];
    const uint32_t wake_count = (uint32_t)ctx->regs.arg[1];

    if (address == 0U || (address % sizeof(uint32_t)) != 0U) {
        return bh_op_result_value(NT_STATUS_DATATYPE_MISALIGNMENT);
    }

    const uint32_t count = (wake_count == 0U) ? 1U : wake_count;
    (void)thread_wake(ctx->process, THREAD_WAIT_WORD, address, UINT32_MAX, count);
    return bh_op_result_value(NT_STATUS_SUCCESS);
}
