#ifndef BHARAT_LINUX_THREAD_H
#define BHARAT_LINUX_THREAD_H

#include "sched/sched.h"
#include "trap/syscall_context.h"

/* Flags of clone() */
#define LINUX_CLONE_VM 0x00000100U
#define LINUX_CLONE_VFORK 0x00004000U
#define LINUX_CLONE_FS 0x00000200U
#define LINUX_CLONE_FILES 0x00000400U
#define LINUX_CLONE_SIGHAND 0x00000800U
#define LINUX_CLONE_THREAD 0x00010000U
#define LINUX_CLONE_SYSVSEM 0x00040000U
#define LINUX_CLONE_SETTLS 0x00080000U
#define LINUX_CLONE_PARENT_SETTID 0x00100000U
#define LINUX_CLONE_CHILD_CLEARTID 0x00200000U
#define LINUX_CLONE_DETACHED 0x00400000U /* Linux ignores it, and musl sets it */
#define LINUX_CLONE_CHILD_SETTID 0x01000000U

/* What the layer keeps for each thread, in bh_thread_t.personality_data */
enum {
    LINUX_THREAD_CLEAR_TID = 0, /* address of a word to clear, and to wake, when it ends */
    LINUX_THREAD_SIGNAL_MASK,
    LINUX_THREAD_STATE, /* one of the values below */
    /* All of these belong to linux_signal.c. The lock of the program's signals is for the mask
     * and for the next two, because other threads read them. */
    LINUX_THREAD_PENDING,     /* signals for this thread */
    LINUX_THREAD_AWAITED,     /* signals that it waits for in rt_sigtimedwait() */
    LINUX_THREAD_STACK,       /* for handlers */
    LINUX_THREAD_STACK_SIZE,  /* 0 if there is none */
    LINUX_THREAD_KEPT_MASK,   /* the mask that comes back after the call */
    LINUX_THREAD_KEEPS_MASK,  /* 1 while there is one */
    LINUX_THREAD_REPEAT,      /* a linux_repeat_t */
    LINUX_THREAD_REPEAT_REGISTER,
    LINUX_THREAD_REPEAT_END,
    LINUX_THREAD_SCHEDULE,    /* see linux_schedule.c */
    LINUX_THREAD_WORDS
};

/* LINUX_THREAD_STATE */
enum {
    LINUX_THREAD_RUNS = 0,
    LINUX_THREAD_LEAVES,  /* the program may take it for ended */
    LINUX_THREAD_STOPPED, /* see linux_stop.h */
};

long linux_thread_number(const bh_thread_t *thread);
/* The same for a thread that may have ended, and back: the thread with this number, or 0 */
long linux_number_of(const bh_process_t *process, uint64_t thread_id);
uint64_t linux_find_thread(const bh_process_t *process, long number);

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

#endif
