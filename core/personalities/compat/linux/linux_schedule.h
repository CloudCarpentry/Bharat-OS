#ifndef BHARAT_LINUX_SCHEDULE_H
#define BHARAT_LINUX_SCHEDULE_H

#include <bharat/uapi/bootstrap/service_launch.h>

#include "sched/sched.h"
#include "trap/syscall_context.h"

/* Policies and priorities of threads. The kernel has fewer levels than Linux. Programs see as many
 * as there are, 1 to LINUX_RT_LEVELS, so that no two priorities are secretly the same.
 *
 * SCHED_OTHER: LINUX_NORMAL_PRIORITY, with which each program starts, or less if its launcher
 * gave it less.
 * SCHED_FIFO, SCHED_RR: the levels above, below those of system services. The launcher allows them
 * with the priority that it gives the program, which is then a limit. */
#define LINUX_NORMAL_PRIORITY BH_PROCESS_PRIORITY_TASK
#define LINUX_RT_LEVELS (BH_PROCESS_PRIORITY_SYSTEM - 1U - LINUX_NORMAL_PRIORITY)

#define LINUX_SCHED_OTHER 0
#define LINUX_SCHED_FIFO 1
#define LINUX_SCHED_RR 2

bh_operation_result_t linux_sys_sched_setparam(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_sched_getparam(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_sched_setscheduler(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_sched_getscheduler(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_sched_get_priority_max(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_sched_get_priority_min(bh_syscall_ctx_t *ctx);

/* The highest priority that the program may give a thread, or 0: RLIMIT_RTPRIO */
uint32_t linux_schedule_limit(const bh_process_t *process);
/* A new thread, or the one of a copy or of a new program, has what the calling one has */
void linux_schedule_new_thread(bh_thread_t *thread);

#endif
