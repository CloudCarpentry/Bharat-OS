/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_LINUX_COPY_H
#define BHARAT_LINUX_COPY_H

#include "linux_compat.h"
#include "mm/demand_region.h"
#include "trap/syscall_context.h"

/*
 * How fork() copies the memory of a program. The launcher decides that before the program starts,
 * and which ways the program may choose itself (BH_PROCESS_OP_SET_COPY_STRATEGY). Both stay with
 * the program over execve(), and its children have the same.
 *
 * Linux has no call for this. A program reads and writes /proc/bharat/copy: "auto", "shared" or
 * "at-once". What it may do with single areas, Linux has: madvise().
 */

/* personality_ops_t.set_copy_strategy */
kstatus_t linux_set_copy_strategy(struct bh_process *process, uint32_t strategy, uint32_t choices);
demand_copy_t linux_copy_way(const linux_process_state_t *state);

/* What the file contains, and what a write to it does. Returns 0, -LINUX_EINVAL for another word,
 * and -LINUX_EPERM for a way that the launcher did not allow. */
const char *linux_copy_name(const struct bh_process *process);
long linux_copy_choose(struct bh_process *process, const char *text);

/* Knows what a copy gets of an area. For any other advice -LINUX_EINVAL, as an old Linux. The GNU C
 * library gives such advice when a thread ends, so that must not cost a way to the home CPU: this
 * runs on any CPU, and goes home only when there is something to do. */
bh_operation_result_t linux_sys_madvise(bh_syscall_ctx_t *ctx);

#endif
