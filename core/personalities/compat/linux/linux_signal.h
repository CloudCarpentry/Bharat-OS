/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_LINUX_SIGNAL_H
#define BHARAT_LINUX_SIGNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "linux_stop.h"
#include "sched/sched.h"
#include "spinlock.h"
#include "trap/syscall_context.h"

/*
 * Signals, which only Linux programs know. The kernel offers thread_notify(): it ends the wait
 * of a thread and has it come here before it goes back to its program. All that signals mean is
 * decided here.
 *
 * Who sends a signal runs on the home CPU of the program that gets it. A thread takes its signals
 * itself, on whatever CPU it is. The lock is for these two.
 *
 * Only programs that descend from the same first program may send signals to each other. That
 * right comes from fork(), and gives none over programs of the kernel's own interfaces.
 */
#define LINUX_SIGNALS 64U
#define LINUX_SIGNAL_QUEUE 32U

#define LINUX_SIGHUP 1
#define LINUX_SIGILL 4
#define LINUX_SIGTRAP 5
#define LINUX_SIGBUS 7
#define LINUX_SIGFPE 8
#define LINUX_SIGKILL 9
#define LINUX_SIGSEGV 11
#define LINUX_SIGPIPE 13
#define LINUX_SIGCHLD 17
#define LINUX_SIGCONT 18
#define LINUX_SIGSTOP 19
#define LINUX_SIGTSTP 20
#define LINUX_SIGTTIN 21
#define LINUX_SIGTTOU 22
#define LINUX_SIGURG 23
#define LINUX_SIGWINCH 28
#define LINUX_SIGSYS 31
#define LINUX_SIGNAL_REALTIME 32 /* from here on, each one that is sent arrives */

/* Handlers that are none */
#define LINUX_SIG_DFL 0U
#define LINUX_SIG_IGN 1U

/* Flags of rt_sigaction() */
#define LINUX_SA_NOCLDSTOP 0x00000001U
#define LINUX_SA_NOCLDWAIT 0x00000002U
#define LINUX_SA_SIGINFO 0x00000004U
#define LINUX_SA_RESTORER 0x04000000U
#define LINUX_SA_ONSTACK 0x08000000U
#define LINUX_SA_RESTART 0x10000000U
#define LINUX_SA_NODEFER 0x40000000U
#define LINUX_SA_RESETHAND 0x80000000U

/* si_code */
#define LINUX_SI_USER 0
#define LINUX_SI_QUEUE (-1)
#define LINUX_SI_TKILL (-6)
#define LINUX_SI_KERNEL 0x80
#define LINUX_CLD_EXITED 1
#define LINUX_CLD_KILLED 2
#define LINUX_CLD_STOPPED 5
#define LINUX_CLD_CONTINUED 6

typedef struct linux_action {
    uintptr_t handler;
    uintptr_t flags;
    uintptr_t restorer;
    uint64_t mask;
} linux_action_t;

/* What the handler is told. value is the one of the sender, or the address of a fault. */
typedef struct linux_signal_info {
    uint64_t thread_id; /* that it is for, or 0 for the program */
    uint64_t value;
    uint32_t order;
    int32_t number; /* of the signal, or 0 for an unused place */
    int32_t code;
    int32_t sender;
    int32_t status; /* of a child */
} linux_signal_info_t;

typedef struct linux_signals {
    spinlock_t lock;
    uint32_t order;
    uint64_t pending; /* for the program; those for a thread are with the thread */
    linux_action_t actions[LINUX_SIGNALS];
    linux_signal_info_t queue[LINUX_SIGNAL_QUEUE];
    uintptr_t trampoline; /* code in the program that calls rt_sigreturn(), or 0 */
    int32_t fault; /* the signal that a fault without a handler was, or 0 */
    linux_stop_t stop;
} linux_signals_t;

static inline uint64_t linux_signal_bit(int number) { return 1ULL << (number - 1); }

/* Sends a signal to a program, or to one thread of it. Returns 0 or the error. Call it on the
 * home CPU of that program. Does not return if it ends the calling one. */
long linux_signal_send(bh_process_t *process, bh_thread_t *thread, const linux_signal_info_t *info);
/* True if the calling thread has a signal to take before it goes on. After a wait that ended
 * with K_ERR_INTERRUPTED: false means that the signal is gone, so wait again. */
bool linux_signal_waits(void);
/* Sleeps until then, or until a signal waits, and returns true for the signal */
bool linux_sleep_or_signal(uint64_t until_ns);

/* What a system call returns that a signal interrupted, always -LINUX_EINTR. If no handler runs,
 * the call is made again and the program does not see it. */
typedef enum {
    LINUX_REPEAT_NOT = 0,
    LINUX_REPEAT_BY_ACTION,  /* also if the handler has SA_RESTART */
    LINUX_REPEAT_ALWAYS,     /* also after any handler: the program never sees -LINUX_EINTR */
    LINUX_REPEAT_UNHANDLED,  /* only if there was no handler */
    LINUX_REPEAT_CONTINUED,  /* internal: it was made again, and keeps the end of its wait */
} linux_repeat_t;
long linux_interrupted(bh_syscall_ctx_t *ctx, linux_repeat_t repeat);
/* For a call that waits until a time: keeps it for the call that is made again */
long linux_interrupted_until(bh_syscall_ctx_t *ctx, uint64_t end);
/* That time, or the one given if this call is not made again */
uint64_t linux_call_end(const bh_syscall_ctx_t *ctx, uint64_t end);
/* The call returns a part of what was asked, so it is not made again */
void linux_not_interrupted(const bh_syscall_ctx_t *ctx);

/* For calls that take a mask of signals which holds only while they wait. address 0: none.
 * Gives the result back. */
long linux_mask_for_call(bh_syscall_ctx_t *ctx, uintptr_t address, uintptr_t size);
long linux_mask_after_call(bh_syscall_ctx_t *ctx, long result);

/* fork(): the copy handles signals in the same way and has none waiting */
void linux_signals_copy(linux_signals_t *to, const linux_signals_t *from);
/* execve(): handlers are gone, but what the program ignored stays ignored */
void linux_signals_for_exec(linux_signals_t *signals);
/* The thread takes no signals any more. Those for it are gone, and others get those for the
 * program. */
void linux_signals_thread_ends(bh_process_t *process, uint64_t thread_id);
/* What a new thread, or the one of a copy, has from the calling one */
void linux_signals_new_thread(bh_thread_t *thread);
/* execve(): that thread goes on for the calling one, also with the signals that wait for it */
void linux_signals_replace_thread(bh_thread_t *thread);

/* Tells the parent that a child ended. False if it does not want to know how. */
bool linux_signal_child_ended(bh_process_t *parent, const linux_signal_info_t *info);
/* Tells the parent that a child was stopped or goes on, if it wants to hear that */
void linux_signal_child_changed(bh_process_t *parent, const linux_signal_info_t *info);

/* The status of a program that a signal ended, for process_record_end() */
static inline int32_t linux_status_of_signal(int number) { return -number; }

/* personality_ops_t */
void linux_before_user_return(bh_thread_t *thread, trap_frame_t *frame);
int linux_handle_user_fault(bh_thread_t *thread, trap_frame_t *frame, const trap_info_t *info);

bh_operation_result_t linux_sys_rt_sigaction(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_rt_sigprocmask(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_rt_sigreturn(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_rt_sigpending(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_rt_sigsuspend(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_rt_sigtimedwait(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_rt_sigqueueinfo(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_sigaltstack(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_pause(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_kill(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_tkill(bh_syscall_ctx_t *ctx);
bh_operation_result_t linux_sys_tgkill(bh_syscall_ctx_t *ctx);
#if defined(__arm__)
/* From a handler without SA_SIGINFO, whose frame is another one */
bh_operation_result_t linux_sys_sigreturn(bh_syscall_ctx_t *ctx);
#endif

#endif /* BHARAT_LINUX_SIGNAL_H */
