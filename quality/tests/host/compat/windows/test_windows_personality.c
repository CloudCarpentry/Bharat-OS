/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bh_personality.h"
#include "bh_personality_registry.h"
#include "bharat/personality/personality_interface.h"
#include "nt_status.h"
#include "nt_syscall_numbers.h"
#include "nt_types.h"
#include "win_compat.h"
#include "windows_internal.h"

/* Stub control variables from windows_kernel_stub.c */
extern int g_win_stub_fail_release;
extern int g_win_stub_fail_usercopy;
extern uint64_t g_win_stub_now_ns;
extern uint32_t g_win_stub_yield_count;
extern uint32_t g_win_stub_wake_count;
extern uint32_t g_win_stub_thread_exit_count;
extern uint32_t g_win_stub_process_end_count;
extern kstatus_t g_win_stub_word_wait_result;
extern bh_process_t *g_win_stub_current_process;

static bh_operation_result_t call_win_sys(bh_process_t *proc, bh_thread_t *thr, uint32_t nr,
                                          uintptr_t a0, uintptr_t a1, uintptr_t a2,
                                          uintptr_t a3, uintptr_t a4, uintptr_t a5) {
    const bh_personality_syscall_table_t *tbl = personality_windows_get_table();
    assert(tbl != NULL);
    assert(nr < tbl->entry_count);
    assert(tbl->table[nr].handler != NULL);

    bh_syscall_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.personality = (bh_personality_id_t)BH_PERSONALITY_WINDOWS_NT;
    ctx.process = proc;
    ctx.thread = thr;
    ctx.desc = &tbl->table[nr];
    ctx.regs.nr = nr;
    ctx.regs.arg[0] = a0;
    ctx.regs.arg[1] = a1;
    ctx.regs.arg[2] = a2;
    ctx.regs.arg[3] = a3;
    ctx.regs.arg[4] = a4;
    ctx.regs.arg[5] = a5;
    return tbl->table[nr].handler(&ctx);
}

static void test_abi_and_ops(void) {
    assert(nt_status_from_bh_status(K_OK) == NT_STATUS_SUCCESS);
    assert(nt_status_from_bh_status(K_ERR_UNSUPPORTED) == NT_STATUS_NOT_IMPLEMENTED);
    assert(nt_status_from_bh_status(K_ERR_CAP_DENIED) == NT_STATUS_ACCESS_DENIED);
    assert(nt_status_from_bh_status(K_ERR_CAP_REVOKED) == NT_STATUS_INVALID_HANDLE);
    assert(nt_status_from_bh_status(K_ERR_CAP_WRONG_TYPE) == NT_STATUS_OBJECT_TYPE_MISMATCH);
    assert(nt_status_from_bh_status(K_ERR_FAULT) == NT_STATUS_ACCESS_VIOLATION);
    assert(nt_status_from_bh_status(K_ERR_TIMEOUT) == NT_STATUS_TIMEOUT);

    windows_personality_init();
    const personality_ops_t *ops = personality_windows_get_ops();
    assert(ops != NULL);
    assert(bh_personality_registry_get_ops(BH_PERSONALITY_WINDOWS_NT) == ops);
    assert(ops->normalize_syscall_return(bh_op_result_kstatus(K_ERR_INVALID_SYSCALL)) ==
           (long)NT_STATUS_NOT_IMPLEMENTED);

    /* prepare_start must fail closed until PE loader is implemented */
    personality_start_t start;
    memset(&start, 0, sizeof(start));
    uintptr_t sp = 0U;
    assert(ops->prepare_start(&start, &sp) == K_ERR_UNSUPPORTED);

    /* Path B CPU-local syscall classification */
    const bh_personality_syscall_table_t *tbl = personality_windows_get_table();
    assert(tbl->runs_on_any_cpu != NULL);
    assert(tbl->runs_on_any_cpu(WIN_SYS_NT_YIELD_EXECUTION) == true);
    assert(tbl->runs_on_any_cpu(WIN_SYS_NT_GET_CURRENT_TEB) == true);
    assert(tbl->runs_on_any_cpu(WIN_SYS_NT_CREATE_THREAD_EX) == false);
}

static void test_handles_and_rights(void) {
    bh_process_t proc;
    bh_thread_t main_thr;
    memset(&proc, 0, sizeof(proc));
    memset(&main_thr, 0, sizeof(main_thr));
    proc.process_id = 42ULL;
    proc.main_thread = &main_thr;
    main_thr.process = &proc;
    main_thr.thread_id = 1001ULL;
    g_win_stub_current_process = &proc;

    /* Create an event with restricted read/sync access (no MODIFY_STATE) */
    nt_handle_t ev_ro = NT_HANDLE_NULL;
    bh_operation_result_t r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_CREATE_EVENT,
                                           (uintptr_t)&ev_ro, NT_SYNCHRONIZE | NT_EVENT_QUERY_STATE,
                                           NT_NOTIFICATION_EVENT, 0U, 0U, 0U);
    assert(r.value == NT_STATUS_SUCCESS);
    assert(ev_ro != NT_HANDLE_NULL && (ev_ro % WIN_HANDLE_STEP) == 0U);

    /* Attempt NtSetEvent without NT_EVENT_MODIFY_STATE -> ACCESS_DENIED */
    r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_SET_EVENT, ev_ro, 0U, 0U, 0U, 0U, 0U);
    assert(r.value == NT_STATUS_ACCESS_DENIED);

    /* Attempt NtDuplicateObject privilege escalation -> ACCESS_DENIED */
    nt_handle_t dup_h = NT_HANDLE_NULL;
    r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_DUPLICATE_OBJECT,
                     NT_CURRENT_PROCESS_HANDLE, ev_ro, NT_CURRENT_PROCESS_HANDLE,
                     (uintptr_t)&dup_h, NT_EVENT_ALL_ACCESS, 0U);
    assert(r.value == NT_STATUS_ACCESS_DENIED);

    /* Valid narrowing duplication + close source */
    r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_DUPLICATE_OBJECT,
                     NT_CURRENT_PROCESS_HANDLE, ev_ro, NT_CURRENT_PROCESS_HANDLE,
                     (uintptr_t)&dup_h, NT_SYNCHRONIZE, NT_DUPLICATE_CLOSE_SOURCE);
    assert(r.value == NT_STATUS_SUCCESS);
    assert(dup_h != NT_HANDLE_NULL && dup_h != ev_ro);

    /* Closed source handle is now invalid */
    nt_object_basic_info_t obj_info;
    r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_QUERY_OBJECT,
                     ev_ro, NT_OBJECT_BASIC_INFORMATION, (uintptr_t)&obj_info,
                     sizeof(obj_info), 0U, 0U);
    assert(r.value == NT_STATUS_INVALID_HANDLE);

    /* Duplicated handle is valid and reports handle_count == 1 */
    r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_QUERY_OBJECT,
                     dup_h, NT_OBJECT_BASIC_INFORMATION, (uintptr_t)&obj_info,
                     sizeof(obj_info), 0U, 0U);
    assert(r.value == NT_STATUS_SUCCESS);
    assert(obj_info.granted_access == NT_SYNCHRONIZE);
    assert(obj_info.handle_count == 1U);
    assert(obj_info.object_type == (uint32_t)WIN_OBJ_EVENT);

    /* Type mismatch check: query process info on event handle */
    nt_process_basic_info_t pinfo;
    r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_QUERY_INFORMATION_PROCESS,
                     dup_h, NT_PROCESS_BASIC_INFORMATION, (uintptr_t)&pinfo,
                     sizeof(pinfo), 0U, 0U);
    assert(r.value == NT_STATUS_OBJECT_TYPE_MISMATCH);

    /* Close duplicated handle */
    r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_CLOSE, dup_h, 0U, 0U, 0U, 0U, 0U);
    assert(r.value == NT_STATUS_SUCCESS);

    /* Capability mapping helper */
    subsys_instance_t win_env = { .type = SUBSYS_TYPE_WINDOWS, .is_running = 1 };
    assert(winnt_subsys_init(&win_env) == 0);
    nt_handle_t cap_h = NT_HANDLE_NULL;
    assert(winnt_map_handle_to_capability(&win_env, &cap_h, 0x1234U) == 0);
    assert(cap_h != NT_HANDLE_NULL);

    windows_destroy_process_state(&proc);
    assert(proc.personality_data == NULL);
}

static void test_threads_teb_and_rollback(void) {
    bh_process_t proc;
    bh_thread_t main_thr;
    memset(&proc, 0, sizeof(proc));
    memset(&main_thr, 0, sizeof(main_thr));
    proc.process_id = 77ULL;
    proc.main_thread = &main_thr;
    main_thr.process = &proc;
    main_thr.thread_id = 2001ULL;

    /* Reject misaligned user stack */
    nt_create_thread_ex_args_t bad_args;
    memset(&bad_args, 0, sizeof(bad_args));
    bad_args.start_routine = 0x401000ULL;
    bad_args.stack_top = 0x7FFF0008ULL; /* not 16-byte aligned */
    bh_operation_result_t r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_CREATE_THREAD_EX,
                                           (uintptr_t)&bad_args, 0U, 0U, 0U, 0U, 0U);
    assert(r.value == NT_STATUS_DATATYPE_MISALIGNMENT);

    /* Explicit rollback when user_thread_release() fails */
    nt_teb_min_t user_teb;
    memset(&user_teb, 0xAA, sizeof(user_teb));
    nt_handle_t child_h = 0xDEADBEEFULL;
    nt_create_thread_ex_args_t args;
    memset(&args, 0, sizeof(args));
    args.start_routine = 0x401000ULL;
    args.stack_top = 0x7FFF1000ULL;
    args.stack_size = 0x10000ULL;
    args.teb_va = (uint64_t)(uintptr_t)&user_teb;
    args.out_handle_va = (uint64_t)(uintptr_t)&child_h;
    args.desired_access = NT_THREAD_ALL_ACCESS;

    g_win_stub_fail_release = 1;
    r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_CREATE_THREAD_EX,
                     (uintptr_t)&args, 0U, 0U, 0U, 0U, 0U);
    g_win_stub_fail_release = 0;
    assert(r.value == NT_STATUS_INSUFFICIENT_RESOURCES);
    assert(child_h == NT_HANDLE_NULL);

    /* Successful thread creation populates TEB and returns valid handle */
    r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_CREATE_THREAD_EX,
                     (uintptr_t)&args, 0U, 0U, 0U, 0U, 0U);
    assert(r.value == NT_STATUS_SUCCESS);
    assert(child_h != NT_HANDLE_NULL);
    assert(user_teb.self_va == (uint64_t)(uintptr_t)&user_teb);
    assert(user_teb.stack_base_va == 0x7FFF1000ULL);
    assert(user_teb.stack_limit_va == 0x7FFE1000ULL);
    assert(user_teb.client_id.unique_process == 77ULL);

    /* Query thread basic info while running (STATUS_PENDING) */
    nt_thread_basic_info_t tinfo;
    r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_QUERY_INFORMATION_THREAD,
                     child_h, NT_THREAD_BASIC_INFORMATION, (uintptr_t)&tinfo,
                     sizeof(tinfo), 0U, 0U);
    assert(r.value == NT_STATUS_SUCCESS);
    assert(tinfo.exit_status == NT_STATUS_PENDING);
    assert(tinfo.teb_base_address == (uint64_t)(uintptr_t)&user_teb);

    /* Path B: NtYieldExecution & NtGetCurrentTeb */
    main_thr.personality_data[WIN_THREAD_DATA_TEB_VA] = 0x12345000ULL;
    uint64_t out_teb = 0ULL;
    r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_GET_CURRENT_TEB,
                     (uintptr_t)&out_teb, 0U, 0U, 0U, 0U, 0U);
    assert(r.value == NT_STATUS_SUCCESS);
    assert(out_teb == 0x12345000ULL);

    uint32_t yields_before = g_win_stub_yield_count;
    r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_YIELD_EXECUTION, 0U, 0U, 0U, 0U, 0U, 0U);
    assert(r.value == NT_STATUS_SUCCESS);
    assert(g_win_stub_yield_count == yields_before + 1U);

    /* Retained post-exit status on thread termination */
    nt_handle_t self_dup = NT_HANDLE_NULL;
    r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_DUPLICATE_OBJECT,
                     NT_CURRENT_PROCESS_HANDLE, NT_CURRENT_THREAD_HANDLE,
                     NT_CURRENT_PROCESS_HANDLE, (uintptr_t)&self_dup,
                     NT_THREAD_ALL_ACCESS, 0U);
    assert(r.value == NT_STATUS_SUCCESS);

    uint32_t exits_before = g_win_stub_thread_exit_count;
    r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_TERMINATE_THREAD,
                     NT_CURRENT_THREAD_HANDLE, (uintptr_t)0x12345678, 0U, 0U, 0U, 0U);
    assert(r.value == NT_STATUS_SUCCESS);
    assert(g_win_stub_thread_exit_count == exits_before + 1U);

    /* Open handle to terminated thread still queries exit_status and satisfies wait */
    memset(&tinfo, 0, sizeof(tinfo));
    r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_QUERY_INFORMATION_THREAD,
                     self_dup, NT_THREAD_BASIC_INFORMATION, (uintptr_t)&tinfo,
                     sizeof(tinfo), 0U, 0U);
    assert(r.value == NT_STATUS_SUCCESS);
    assert(tinfo.exit_status == (nt_status_t)0x12345678);

    r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_WAIT_FOR_SINGLE_OBJECT,
                     self_dup, 0U, 0U, 0U, 0U, 0U);
    assert(r.value == NT_STATUS_WAIT_0);

    /* Monotonic NtDelayExecution */
    uint64_t before_ns = g_win_stub_now_ns;
    nt_large_integer_t delay_2ms = -20000LL; /* -2 ms in 100ns units */
    r = call_win_sys(&proc, &main_thr, WIN_SYS_NT_DELAY_EXECUTION,
                     0U, (uintptr_t)&delay_2ms, 0U, 0U, 0U, 0U);
    assert(r.value == NT_STATUS_SUCCESS);
    assert(g_win_stub_now_ns >= before_ns + 2000000ULL);

    windows_destroy_process_state(&proc);
}

static void test_sync_events_and_alerts(void) {
    bh_process_t proc;
    bh_thread_t thr;
    memset(&proc, 0, sizeof(proc));
    memset(&thr, 0, sizeof(thr));
    proc.process_id = 99ULL;
    proc.main_thread = &thr;
    thr.process = &proc;
    thr.thread_id = 3001ULL;

    /* Auto-reset (SynchronizationEvent) starts signaled */
    nt_handle_t auto_ev = NT_HANDLE_NULL;
    bh_operation_result_t r = call_win_sys(&proc, &thr, WIN_SYS_NT_CREATE_EVENT,
                                           (uintptr_t)&auto_ev, NT_EVENT_ALL_ACCESS,
                                           NT_SYNCHRONIZATION_EVENT, 1U, 0U, 0U);
    assert(r.value == NT_STATUS_SUCCESS);

    /* First wait consumes signal immediately */
    r = call_win_sys(&proc, &thr, WIN_SYS_NT_WAIT_FOR_SINGLE_OBJECT,
                     auto_ev, 0U, 0U, 0U, 0U, 0U);
    assert(r.value == NT_STATUS_WAIT_0);

    /* Second wait with zero timeout immediately returns NT_STATUS_TIMEOUT */
    nt_large_integer_t zero_timeout = 0LL;
    r = call_win_sys(&proc, &thr, WIN_SYS_NT_WAIT_FOR_SINGLE_OBJECT,
                     auto_ev, 0U, (uintptr_t)&zero_timeout, 0U, 0U, 0U);
    assert(r.value == NT_STATUS_TIMEOUT);

    /* SetEvent wakes and reports previous state 0 */
    int32_t prev = -1;
    r = call_win_sys(&proc, &thr, WIN_SYS_NT_SET_EVENT,
                     auto_ev, (uintptr_t)&prev, 0U, 0U, 0U, 0U);
    assert(r.value == NT_STATUS_SUCCESS);
    assert(prev == 0);

    /* ClearEvent resets signal; timed wait expires monotonically */
    r = call_win_sys(&proc, &thr, WIN_SYS_NT_CLEAR_EVENT, auto_ev, 0U, 0U, 0U, 0U, 0U);
    assert(r.value == NT_STATUS_SUCCESS);

    nt_large_integer_t timeout_1ms = -10000LL;
    r = call_win_sys(&proc, &thr, WIN_SYS_NT_WAIT_FOR_SINGLE_OBJECT,
                     auto_ev, 0U, (uintptr_t)&timeout_1ms, 0U, 0U, 0U);
    assert(r.value == NT_STATUS_TIMEOUT);

    /* WaitOnAddress backing primitives: NtWaitForAlertByThreadId / NtAlertThreadByThreadId */
    uint32_t word = 5U;
    g_win_stub_word_wait_result = K_OK;
    r = call_win_sys(&proc, &thr, WIN_SYS_NT_WAIT_FOR_ALERT_BY_THREAD_ID,
                     (uintptr_t)&word, 5U, 0U, 0U, 0U, 0U);
    assert(r.value == NT_STATUS_SUCCESS);

    uint32_t wakes_before = g_win_stub_wake_count;
    r = call_win_sys(&proc, &thr, WIN_SYS_NT_ALERT_THREAD_BY_THREAD_ID,
                     (uintptr_t)&word, 1U, 0U, 0U, 0U, 0U);
    assert(r.value == NT_STATUS_SUCCESS);
    assert(g_win_stub_wake_count == wakes_before + 1U);

    windows_destroy_process_state(&proc);
}

int main(void) {
    printf("Running Windows/NT personality host tests...\n");
    test_abi_and_ops();
    test_handles_and_rights();
    test_threads_teb_and_rollback();
    test_sync_events_and_alerts();
    printf("All Windows/NT personality host tests PASSED.\n");
    return 0;
}
