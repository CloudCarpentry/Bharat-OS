/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_NT_SYSCALL_NUMBERS_H
#define BHARAT_NT_SYSCALL_NUMBERS_H

/*
 * Bharat-OS Windows NT Personality Syscall Table Indices (ABI v1).
 *
 * These numbers are strictly local to the Windows personality translation table
 * (never registered in interface/contracts/abi/native_syscalls.json).
 */
#define WIN_SYS_NT_UNSUPPORTED                  0U
#define WIN_SYS_NT_CLOSE                        1U
#define WIN_SYS_NT_DUPLICATE_OBJECT             2U
#define WIN_SYS_NT_QUERY_OBJECT                 3U
#define WIN_SYS_NT_WAIT_FOR_SINGLE_OBJECT       4U
#define WIN_SYS_NT_CREATE_EVENT                 5U
#define WIN_SYS_NT_SET_EVENT                    6U
#define WIN_SYS_NT_RESET_EVENT                  7U
#define WIN_SYS_NT_CLEAR_EVENT                  8U
#define WIN_SYS_NT_QUERY_INFORMATION_PROCESS    9U
#define WIN_SYS_NT_QUERY_INFORMATION_THREAD     10U
#define WIN_SYS_NT_TERMINATE_PROCESS            11U
#define WIN_SYS_NT_TERMINATE_THREAD             12U
#define WIN_SYS_NT_CREATE_THREAD_EX             13U
#define WIN_SYS_NT_YIELD_EXECUTION              14U
#define WIN_SYS_NT_DELAY_EXECUTION              15U
#define WIN_SYS_NT_WAIT_FOR_ALERT_BY_THREAD_ID  16U
#define WIN_SYS_NT_ALERT_THREAD_BY_THREAD_ID    17U
#define WIN_SYS_NT_GET_CURRENT_TEB              18U

#define WIN_SYS_TABLE_COUNT                     19U

#endif /* BHARAT_NT_SYSCALL_NUMBERS_H */
