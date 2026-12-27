/* SPDX-License-Identifier: MIT */
#include "windows_internal.h"
#include "bharat/personality/personality_interface.h"

/*
 * Windows NT Personality Syscall Table (ABI v1).
 *
 * All unimplemented syscalls fail closed with NT_STATUS_NOT_IMPLEMENTED.
 * Path B CPU-local syscalls (NtYieldExecution, NtGetCurrentTeb) are marked
 * via windows_runs_on_any_cpu() so they avoid unnecessary home-CPU migration.
 */

static bh_operation_result_t win_sys_unsupported(bh_syscall_ctx_t *ctx) {
    (void)ctx;
    return bh_op_result_value(NT_STATUS_NOT_IMPLEMENTED);
}

static bool windows_runs_on_any_cpu(uint32_t nr) {
    switch (nr) {
        case WIN_SYS_NT_YIELD_EXECUTION:
        case WIN_SYS_NT_GET_CURRENT_TEB:
            return true;
        default:
            return false;
    }
}

#define WIN_SYS_ENTRY(id, sym, cls, nargs, flg, fn)                             \
    [id] = {                                                                    \
        .nr = (id),                                                             \
        .name = (sym),                                                          \
        .class_id = (cls),                                                      \
        .arg_count = (nargs),                                                   \
        .flags = (BH_SYSCALL_F_COMPAT | (flg)),                                 \
        .required_rights = 0U,                                                  \
        .cap_arg_index = BH_SYS_CAP_INDEX_NONE,                                 \
        .required_cap_type = 0U,                                                \
        .cap_source_kind = BH_SYS_CAP_SOURCE_NONE,                              \
        .cap_source_field = NULL,                                               \
        .cap_val_phase = BH_SYS_CAP_VAL_NONE,                                   \
        .handler = (fn),                                                        \
    }

static const bh_syscall_meta_t windows_syscall_table[WIN_SYS_TABLE_COUNT] = {
    WIN_SYS_ENTRY(WIN_SYS_NT_UNSUPPORTED, "NtUnsupported",
                  BH_SYS_CLASS_NONE, 0U, 0U, win_sys_unsupported),
    WIN_SYS_ENTRY(WIN_SYS_NT_CLOSE, "NtClose",
                  BH_SYS_CLASS_CAPABILITY, 1U, 0U, win_sys_nt_close),
    WIN_SYS_ENTRY(WIN_SYS_NT_DUPLICATE_OBJECT, "NtDuplicateObject",
                  BH_SYS_CLASS_CAPABILITY, 6U, BH_SYSCALL_F_USER_WRITE, win_sys_nt_duplicate_object),
    WIN_SYS_ENTRY(WIN_SYS_NT_QUERY_OBJECT, "NtQueryObject",
                  BH_SYS_CLASS_CAPABILITY, 5U, BH_SYSCALL_F_USER_WRITE, win_sys_nt_query_object),
    WIN_SYS_ENTRY(WIN_SYS_NT_WAIT_FOR_SINGLE_OBJECT, "NtWaitForSingleObject",
                  BH_SYS_CLASS_IPC, 3U, BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ,
                  win_sys_nt_wait_for_single_object),
    WIN_SYS_ENTRY(WIN_SYS_NT_CREATE_EVENT, "NtCreateEvent",
                  BH_SYS_CLASS_IPC, 4U, BH_SYSCALL_F_USER_WRITE, win_sys_nt_create_event),
    WIN_SYS_ENTRY(WIN_SYS_NT_SET_EVENT, "NtSetEvent",
                  BH_SYS_CLASS_IPC, 2U, BH_SYSCALL_F_USER_WRITE, win_sys_nt_set_event),
    WIN_SYS_ENTRY(WIN_SYS_NT_RESET_EVENT, "NtResetEvent",
                  BH_SYS_CLASS_IPC, 2U, BH_SYSCALL_F_USER_WRITE, win_sys_nt_reset_event),
    WIN_SYS_ENTRY(WIN_SYS_NT_CLEAR_EVENT, "NtClearEvent",
                  BH_SYS_CLASS_IPC, 1U, 0U, win_sys_nt_clear_event),
    WIN_SYS_ENTRY(WIN_SYS_NT_QUERY_INFORMATION_PROCESS, "NtQueryInformationProcess",
                  BH_SYS_CLASS_PROCESS, 5U, BH_SYSCALL_F_USER_WRITE,
                  win_sys_nt_query_information_process),
    WIN_SYS_ENTRY(WIN_SYS_NT_QUERY_INFORMATION_THREAD, "NtQueryInformationThread",
                  BH_SYS_CLASS_PROCESS, 5U, BH_SYSCALL_F_USER_WRITE,
                  win_sys_nt_query_information_thread),
    WIN_SYS_ENTRY(WIN_SYS_NT_TERMINATE_PROCESS, "NtTerminateProcess",
                  BH_SYS_CLASS_PROCESS, 2U, 0U, win_sys_nt_terminate_process),
    WIN_SYS_ENTRY(WIN_SYS_NT_TERMINATE_THREAD, "NtTerminateThread",
                  BH_SYS_CLASS_PROCESS, 2U, 0U, win_sys_nt_terminate_thread),
    WIN_SYS_ENTRY(WIN_SYS_NT_CREATE_THREAD_EX, "NtCreateThreadEx",
                  BH_SYS_CLASS_PROCESS, 1U, BH_SYSCALL_F_USER_READ | BH_SYSCALL_F_USER_WRITE,
                  win_sys_nt_create_thread_ex),
    WIN_SYS_ENTRY(WIN_SYS_NT_YIELD_EXECUTION, "NtYieldExecution",
                  BH_SYS_CLASS_PROCESS, 0U, BH_SYSCALL_F_FAST, win_sys_nt_yield_execution),
    WIN_SYS_ENTRY(WIN_SYS_NT_DELAY_EXECUTION, "NtDelayExecution",
                  BH_SYS_CLASS_PROCESS, 2U, BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ,
                  win_sys_nt_delay_execution),
    WIN_SYS_ENTRY(WIN_SYS_NT_WAIT_FOR_ALERT_BY_THREAD_ID, "NtWaitForAlertByThreadId",
                  BH_SYS_CLASS_IPC, 3U, BH_SYSCALL_F_BLOCKING | BH_SYSCALL_F_USER_READ,
                  win_sys_nt_wait_for_alert_by_thread_id),
    WIN_SYS_ENTRY(WIN_SYS_NT_ALERT_THREAD_BY_THREAD_ID, "NtAlertThreadByThreadId",
                  BH_SYS_CLASS_IPC, 2U, 0U, win_sys_nt_alert_thread_by_thread_id),
    WIN_SYS_ENTRY(WIN_SYS_NT_GET_CURRENT_TEB, "NtGetCurrentTeb",
                  BH_SYS_CLASS_PROCESS, 1U, BH_SYSCALL_F_FAST | BH_SYSCALL_F_USER_WRITE,
                  win_sys_nt_get_current_teb),
};

const bh_personality_syscall_table_t windows_personality_table = {
    .name = "windows",
    .abi_version = 1U,
    .entry_count = WIN_SYS_TABLE_COUNT,
    .table = windows_syscall_table,
    .runs_on_any_cpu = windows_runs_on_any_cpu,
    .entry_of = NULL,
};

const bh_personality_syscall_table_t *personality_windows_get_table(void) {
    return &windows_personality_table;
}
