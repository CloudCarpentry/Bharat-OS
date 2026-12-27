/* SPDX-License-Identifier: MIT */
#include "windows_internal.h"

#include "lib/base/string.h"
#include "syscall/usercopy.h"

/*
 * Capability-backed NT HANDLE table and retained-lifetime object management.
 *
 * Security invariants:
 * - Every real NT HANDLE maps to a generation-checked object slot bound to a
 *   Bharat-OS capability ID and explicit NT ACCESS_MASK.
 * - NtDuplicateObject can never escalate granted_access beyond the source handle.
 * - Object headers remain valid after thread/process execution ends until all
 *   open handles are closed via NtClose (retained exit-status semantics).
 */

static uint32_t alloc_generation(win_process_state_t *st) {
    uint32_t gen = st->next_generation++;
    if (gen == 0U) {
        gen = st->next_generation++;
    }
    return gen;
}

nt_status_t win_object_alloc(win_process_state_t *st, win_obj_type_t type,
                             uint32_t backing_cap, uint32_t *out_slot, uint32_t *out_gen) {
    if (!st || type == WIN_OBJ_NONE || !out_slot || !out_gen) {
        return NT_STATUS_INVALID_PARAMETER;
    }

    for (uint32_t i = 0U; i < WIN_MAX_OBJECTS; ++i) {
        if (!st->objects[i].in_use) {
            win_object_header_t *obj = &st->objects[i];
            memset(obj, 0, sizeof(*obj));
            obj->type = type;
            obj->in_use = 1U;
            obj->generation = alloc_generation(st);
            obj->ref_count = 1U;
            obj->handle_count = 0U;
            obj->backing_cap = backing_cap;
            obj->exit_status = NT_STATUS_PENDING;
            *out_slot = i;
            *out_gen = obj->generation;
            return NT_STATUS_SUCCESS;
        }
    }

    return NT_STATUS_INSUFFICIENT_RESOURCES;
}

win_object_header_t *win_object_get(win_process_state_t *st, uint32_t slot, uint32_t gen) {
    if (!st || slot >= WIN_MAX_OBJECTS || gen == 0U) {
        return NULL;
    }
    win_object_header_t *obj = &st->objects[slot];
    if (!obj->in_use || obj->generation != gen) {
        return NULL;
    }
    return obj;
}

void win_object_ref(win_object_header_t *obj) {
    if (obj && obj->in_use && obj->ref_count < UINT32_MAX) {
        obj->ref_count++;
    }
}

void win_object_unref(win_object_header_t *obj) {
    if (!obj || !obj->in_use) {
        return;
    }
    if (obj->ref_count > 0U) {
        obj->ref_count--;
    }
    if (obj->ref_count == 0U) {
        obj->in_use = 0U;
        obj->type = WIN_OBJ_NONE;
        obj->backing_cap = 0U;
    }
}

static bool handle_to_slot(nt_handle_t handle, uint32_t *out_slot) {
    if (handle == NT_HANDLE_NULL || (handle % WIN_HANDLE_STEP) != 0U) {
        return false;
    }
    const uint64_t idx = (handle / WIN_HANDLE_STEP) - 1ULL;
    if (idx >= WIN_MAX_HANDLES) {
        return false;
    }
    *out_slot = (uint32_t)idx;
    return true;
}

static nt_handle_t slot_to_handle(uint32_t slot) {
    return (nt_handle_t)(slot + 1U) * WIN_HANDLE_STEP;
}

nt_status_t win_handle_alloc(win_process_state_t *st, uint32_t obj_slot, uint32_t obj_gen,
                             nt_access_mask_t granted_access, uint32_t flags,
                             nt_handle_t *out_handle) {
    if (!st || !out_handle) {
        return NT_STATUS_INVALID_PARAMETER;
    }
    win_object_header_t *obj = win_object_get(st, obj_slot, obj_gen);
    if (!obj) {
        return NT_STATUS_INVALID_HANDLE;
    }

    for (uint32_t i = 0U; i < WIN_MAX_HANDLES; ++i) {
        if (!st->handles[i].in_use) {
            st->handles[i].in_use = 1U;
            st->handles[i].obj_slot = obj_slot;
            st->handles[i].obj_generation = obj_gen;
            st->handles[i].granted_access = granted_access;
            st->handles[i].flags = flags;
            win_object_ref(obj);
            obj->handle_count++;
            *out_handle = slot_to_handle(i);
            return NT_STATUS_SUCCESS;
        }
    }

    return NT_STATUS_INSUFFICIENT_RESOURCES;
}

nt_status_t win_handle_resolve(win_process_state_t *st, bh_thread_t *current_thread,
                               nt_handle_t handle, win_obj_type_t expected_type,
                               nt_access_mask_t required_access,
                               win_object_header_t **out_obj,
                               nt_access_mask_t *out_granted_access) {
    if (!st || !out_obj) {
        return NT_STATUS_INVALID_PARAMETER;
    }

    if (handle == NT_CURRENT_PROCESS_HANDLE) {
        win_object_header_t *proc_obj = windows_get_self_process_object(st);
        if (!proc_obj) {
            return NT_STATUS_INVALID_HANDLE;
        }
        if (expected_type != WIN_OBJ_NONE && expected_type != WIN_OBJ_PROCESS) {
            return NT_STATUS_OBJECT_TYPE_MISMATCH;
        }
        *out_obj = proc_obj;
        if (out_granted_access) {
            *out_granted_access = NT_PROCESS_ALL_ACCESS;
        }
        return NT_STATUS_SUCCESS;
    }

    if (handle == NT_CURRENT_THREAD_HANDLE) {
        if (!current_thread) {
            return NT_STATUS_INVALID_HANDLE;
        }
        win_object_header_t *thread_obj = windows_ensure_thread_object(st, current_thread);
        if (!thread_obj) {
            return NT_STATUS_INSUFFICIENT_RESOURCES;
        }
        if (expected_type != WIN_OBJ_NONE && expected_type != WIN_OBJ_THREAD) {
            return NT_STATUS_OBJECT_TYPE_MISMATCH;
        }
        *out_obj = thread_obj;
        if (out_granted_access) {
            *out_granted_access = NT_THREAD_ALL_ACCESS;
        }
        return NT_STATUS_SUCCESS;
    }

    uint32_t slot = 0U;
    if (!handle_to_slot(handle, &slot)) {
        return NT_STATUS_INVALID_HANDLE;
    }

    const win_handle_entry_t *entry = &st->handles[slot];
    if (!entry->in_use) {
        return NT_STATUS_INVALID_HANDLE;
    }

    win_object_header_t *obj = win_object_get(st, entry->obj_slot, entry->obj_generation);
    if (!obj) {
        return NT_STATUS_INVALID_HANDLE;
    }

    if (expected_type != WIN_OBJ_NONE && obj->type != expected_type) {
        return NT_STATUS_OBJECT_TYPE_MISMATCH;
    }

    if (required_access != 0U &&
        (entry->granted_access & required_access) != required_access) {
        return NT_STATUS_ACCESS_DENIED;
    }

    *out_obj = obj;
    if (out_granted_access) {
        *out_granted_access = entry->granted_access;
    }
    return NT_STATUS_SUCCESS;
}

nt_status_t win_handle_close_internal(win_process_state_t *st, nt_handle_t handle) {
    if (!st) {
        return NT_STATUS_INVALID_PARAMETER;
    }
    /* Closing pseudo-handles is a no-op returning success in NT. */
    if (handle == NT_CURRENT_PROCESS_HANDLE || handle == NT_CURRENT_THREAD_HANDLE) {
        return NT_STATUS_SUCCESS;
    }

    uint32_t slot = 0U;
    if (!handle_to_slot(handle, &slot)) {
        return NT_STATUS_INVALID_HANDLE;
    }

    win_handle_entry_t *entry = &st->handles[slot];
    if (!entry->in_use) {
        return NT_STATUS_INVALID_HANDLE;
    }
    if ((entry->flags & WIN_HANDLE_FLAG_PROTECT_FROM_CLOSE) != 0U) {
        return NT_STATUS_HANDLE_NOT_CLOSABLE;
    }

    win_object_header_t *obj = win_object_get(st, entry->obj_slot, entry->obj_generation);
    entry->in_use = 0U;
    entry->obj_slot = 0U;
    entry->obj_generation = 0U;
    entry->granted_access = 0U;
    entry->flags = 0U;

    if (obj) {
        if (obj->handle_count > 0U) {
            obj->handle_count--;
        }
        win_object_unref(obj);
    }

    return NT_STATUS_SUCCESS;
}

bh_operation_result_t win_sys_nt_close(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }
    win_process_state_t *st = windows_get_or_create_process_state(ctx->process);
    if (!st) {
        return bh_op_result_value(NT_STATUS_NO_MEMORY);
    }
    const nt_handle_t handle = (nt_handle_t)ctx->regs.arg[0];
    return bh_op_result_value(win_handle_close_internal(st, handle));
}

/*
 * NtDuplicateObject(SourceProcessHandle, SourceHandle, TargetProcessHandle,
 *                   TargetHandlePtr, DesiredAccess, Options)
 * Currently supports intra-process duplication (pseudo-handle self process).
 */
bh_operation_result_t win_sys_nt_duplicate_object(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }
    win_process_state_t *st = windows_get_or_create_process_state(ctx->process);
    if (!st) {
        return bh_op_result_value(NT_STATUS_NO_MEMORY);
    }

    const nt_handle_t src_proc = (nt_handle_t)ctx->regs.arg[0];
    const nt_handle_t src_handle = (nt_handle_t)ctx->regs.arg[1];
    const nt_handle_t dst_proc = (nt_handle_t)ctx->regs.arg[2];
    const uintptr_t out_handle_va = ctx->regs.arg[3];
    const nt_access_mask_t desired_access = (nt_access_mask_t)ctx->regs.arg[4];
    const uint32_t options = (uint32_t)ctx->regs.arg[5];

    if (src_proc != NT_CURRENT_PROCESS_HANDLE || dst_proc != NT_CURRENT_PROCESS_HANDLE) {
        return bh_op_result_value(NT_STATUS_NOT_IMPLEMENTED);
    }

    win_object_header_t *obj = NULL;
    nt_access_mask_t src_access = 0U;
    nt_status_t status =
        win_handle_resolve(st, ctx->thread, src_handle, WIN_OBJ_NONE, 0U, &obj, &src_access);
    if (!NT_SUCCESS(status)) {
        return bh_op_result_value(status);
    }

    /* Enforce capability monotonicity: never escalate rights beyond source handle. */
    nt_access_mask_t new_access = src_access;
    if ((options & NT_DUPLICATE_SAME_ACCESS) == 0U) {
        if ((desired_access & ~src_access) != 0U) {
            return bh_op_result_value(NT_STATUS_ACCESS_DENIED);
        }
        new_access = desired_access;
    }

    const uint32_t obj_slot = (uint32_t)(obj - st->objects);
    uint32_t new_flags = 0U;
    if ((options & NT_DUPLICATE_SAME_ATTRIBUTES) != 0U) {
        uint32_t src_slot = 0U;
        if (handle_to_slot(src_handle, &src_slot) && st->handles[src_slot].in_use) {
            new_flags = st->handles[src_slot].flags;
        }
    }

    nt_handle_t new_handle = NT_HANDLE_NULL;
    status = win_handle_alloc(st, obj_slot, obj->generation, new_access, new_flags, &new_handle);
    if (!NT_SUCCESS(status)) {
        return bh_op_result_value(status);
    }

    if (out_handle_va != 0U) {
        if (bh_copy_to_user((void *)out_handle_va, &new_handle, sizeof(new_handle)) != BH_OK) {
            (void)win_handle_close_internal(st, new_handle);
            return bh_op_result_value(NT_STATUS_ACCESS_VIOLATION);
        }
    }

    if ((options & NT_DUPLICATE_CLOSE_SOURCE) != 0U) {
        (void)win_handle_close_internal(st, src_handle);
    }

    return bh_op_result_value(NT_STATUS_SUCCESS);
}

/*
 * NtQueryObject(Handle, ObjectInformationClass, ObjectInformation,
 *               ObjectInformationLength, ReturnLength)
 */
bh_operation_result_t win_sys_nt_query_object(bh_syscall_ctx_t *ctx) {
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

    if (info_class != NT_OBJECT_BASIC_INFORMATION) {
        return bh_op_result_value(NT_STATUS_INVALID_INFO_CLASS);
    }

    win_object_header_t *obj = NULL;
    nt_access_mask_t granted_access = 0U;
    nt_status_t status =
        win_handle_resolve(st, ctx->thread, handle, WIN_OBJ_NONE, 0U, &obj, &granted_access);
    if (!NT_SUCCESS(status)) {
        return bh_op_result_value(status);
    }

    const uint32_t required = (uint32_t)sizeof(nt_object_basic_info_t);
    if (info_len < required || info_va == 0U) {
        if (ret_len_va != 0U) {
            (void)bh_copy_to_user((void *)ret_len_va, &required, sizeof(required));
        }
        return bh_op_result_value(NT_STATUS_INFO_LENGTH_MISMATCH);
    }

    nt_object_basic_info_t info;
    memset(&info, 0, sizeof(info));
    info.granted_access = granted_access;
    info.handle_count = obj->handle_count;
    info.pointer_count = obj->ref_count;
    info.object_type = (uint32_t)obj->type;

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
