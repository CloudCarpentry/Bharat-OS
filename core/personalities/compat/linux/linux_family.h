/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_LINUX_FAMILY_H
#define BHARAT_LINUX_FAMILY_H

#include "linux_compat.h"
#include "sched/sched.h"
#include "trap/syscall_context.h"

/*
 * The programs that descend from one Linux program by fork(). Its launcher knows only that
 * first one. All have the same home CPU, where these functions run, so they need no lock.
 *
 * A parent that ends before its child leaves it to the kernel, which cleans up when the child
 * ends. When the launcher gives up the first program, all others end.
 */
long linux_program_number(const bh_process_t *process);

/* fork(): returns the number of the child to the parent. flags: CLONE_*_SETTID and so on. */
long linux_fork(bh_syscall_ctx_t *ctx, uintptr_t flags, uintptr_t stack, uintptr_t parent_tid,
                uintptr_t child_tid, const uintptr_t *thread_pointer);
bh_operation_result_t linux_sys_wait4(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_getppid(bh_syscall_ctx_t *ctx);

/* What the program and the children that it waited for cost */
void linux_family_usage(const bh_process_t *process, sched_usage_t *out);

/* The program has no thread any more, so nobody waits for its children */
void linux_family_leave_children(const bh_process_t *process);
/* The program is being destroyed. If it is the first one, all others end. */
void linux_family_end(const bh_process_t *process);

#endif /* BHARAT_LINUX_FAMILY_H */
