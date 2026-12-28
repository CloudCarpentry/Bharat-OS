/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_LINUX_GROUP_H
#define BHARAT_LINUX_GROUP_H

#include <stdbool.h>

#include "sched/sched.h"
#include "trap/syscall_context.h"

/*
 * Groups of programs, which a shell makes for the programs of one pipeline, and sessions, which
 * hold groups. Both exist only among programs that descend from the same first one, which leads
 * the first group and session. There is no terminal that belongs to a session.
 *
 * As linux_family.h: all on one home CPU, without a lock.
 */
/* 0 if the program has done nothing yet for which the Linux layer keeps data */
long linux_group_number(const bh_process_t *process);
/* Nobody outside of the program's group, but in its session, is the parent of one inside. So no
 * shell watches it, and SIGTSTP does not stop it. */
bool linux_group_is_orphaned(const bh_process_t *member);
/* True if this program is the reason that the group of its child is not orphaned */
bool linux_group_is_watched_by(const bh_process_t *parent, const bh_process_t *child);
/* After such a parent has gone: if the group is orphaned now and has stopped programs, they get
 * SIGHUP and go on. */
void linux_group_release(bh_process_t *member);

bh_operation_result_t linux_sys_setpgid(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_getpgid(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_getpgrp(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_setsid(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_getsid(bh_syscall_ctx_t *ctx);

#endif /* BHARAT_LINUX_GROUP_H */
