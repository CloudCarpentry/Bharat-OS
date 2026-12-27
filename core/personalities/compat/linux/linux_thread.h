#ifndef BHARAT_LINUX_THREAD_H
#define BHARAT_LINUX_THREAD_H

#include "sched/sched.h"
#include "trap/syscall_context.h"

/* What the layer keeps for each thread, in bh_thread_t.personality_data */
enum {
    LINUX_THREAD_CLEAR_TID = 0, /* address of a word to clear, and to wake, when it ends */
    LINUX_THREAD_SIGNAL_MASK,
    LINUX_THREAD_LEAVES, /* 1 once the program may take it for ended */
};

long linux_thread_number(const bh_thread_t *thread);

bh_operation_result_t linux_sys_gettid(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_clone(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_set_tid_address(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_exit(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_exit_group(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_sched_yield(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_sched_getaffinity(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_nanosleep(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_clock_nanosleep(bh_syscall_ctx_t *ctx);

/* The length of a time that a program gives, or -LINUX_EFAULT or -LINUX_EINVAL */
long linux_read_time(const bh_syscall_ctx_t *ctx, uintptr_t address, uint64_t *ns);

/* Returns at this time of bh_ktime_now(), or later */
void linux_sleep_until(uint64_t end);

#endif
