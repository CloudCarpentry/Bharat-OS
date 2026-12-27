/* SPDX-License-Identifier: MIT */
#include "windows_internal.h"

#include "lib/base/string.h"
#include "syscall/usercopy.h"

/*
 * Minimal Windows PEB / TEB initialization helpers.
 * All structures are populated strictly via fault-safe bh_copy_to_user().
 */

nt_status_t win_teb_init_user(uintptr_t teb_va, uint64_t stack_base, uint64_t stack_limit,
                              uint64_t pid, uint64_t tid, uint64_t peb_va) {
    if (teb_va == 0U) {
        return NT_STATUS_INVALID_PARAMETER;
    }

    nt_teb_min_t teb;
    memset(&teb, 0, sizeof(teb));
    teb.stack_base_va = stack_base;
    teb.stack_limit_va = stack_limit;
    teb.self_va = (uint64_t)teb_va;
    teb.client_id.unique_process = pid;
    teb.client_id.unique_thread = tid;
    teb.peb_va = peb_va;
    teb.last_error_value = 0U;

    if (bh_copy_to_user((void *)teb_va, &teb, sizeof(teb)) != BH_OK) {
        return NT_STATUS_ACCESS_VIOLATION;
    }
    return NT_STATUS_SUCCESS;
}

nt_status_t win_peb_init_user(uintptr_t peb_va, uint64_t image_base, uint32_t num_cpus) {
    if (peb_va == 0U) {
        return NT_STATUS_INVALID_PARAMETER;
    }

    nt_peb_min_t peb;
    memset(&peb, 0, sizeof(peb));
    peb.image_base_address = image_base;
    peb.os_major_version = 10U;
    peb.os_minor_version = 0U;
    peb.os_build_number = 19041U;
    peb.number_of_processors = (num_cpus != 0U) ? num_cpus : 1U;

    if (bh_copy_to_user((void *)peb_va, &peb, sizeof(peb)) != BH_OK) {
        return NT_STATUS_ACCESS_VIOLATION;
    }
    return NT_STATUS_SUCCESS;
}

/*
 * NtGetCurrentTeb(OutTebVaPtr) - Path B CPU-local syscall (runs_on_any_cpu = true).
 */
bh_operation_result_t win_sys_nt_get_current_teb(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->thread) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }

    const uintptr_t out_va = ctx->regs.arg[0];
    const uint64_t teb_va = ctx->thread->personality_data[WIN_THREAD_DATA_TEB_VA];
    if (out_va == 0U) {
        return bh_op_result_value(NT_STATUS_INVALID_PARAMETER);
    }

    if (bh_copy_to_user((void *)out_va, &teb_va, sizeof(teb_va)) != BH_OK) {
        return bh_op_result_value(NT_STATUS_ACCESS_VIOLATION);
    }
    return bh_op_result_value(NT_STATUS_SUCCESS);
}
