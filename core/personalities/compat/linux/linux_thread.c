#include "linux_thread.h"

#include "linux_errno.h"
#include "linux_family.h"
#include "linux_schedule.h"
#include "linux_time.h"
#include "process/user_thread.h"
#include "syscall/usercopy.h"
#include "time/ktime.h"

/* The threads of a Linux program are those of a native one, see program-threads.md. All
 * these calls run on the home CPU of the program. */

/* A thread shares all of these with the others */
#define THREAD_SHARES (LINUX_CLONE_VM | LINUX_CLONE_FS | LINUX_CLONE_FILES | \
                       LINUX_CLONE_SIGHAND | LINUX_CLONE_THREAD)
#define THREAD_OPTIONS (LINUX_CLONE_SYSVSEM | LINUX_CLONE_SETTLS | LINUX_CLONE_PARENT_SETTID | \
                        LINUX_CLONE_CHILD_CLEARTID | LINUX_CLONE_DETACHED | \
                        LINUX_CLONE_CHILD_SETTID)
/* A copy of the program shares nothing. The lowest byte is the signal at its end. */
#define SIGNAL_CHILD 17U
#define COPY_OPTIONS (LINUX_CLONE_SETTLS | LINUX_CLONE_PARENT_SETTID | \
                      LINUX_CLONE_CHILD_CLEARTID | LINUX_CLONE_CHILD_SETTID)

/* What posix_spawn() and system() ask for: a child that uses the memory of its parent, which
 * waits until the child replaces itself or ends. The child gets a copy instead, as POSIX allows
 * for vfork(), so the parent need not wait. */
#define SPAWN_SHARES (LINUX_CLONE_VM | LINUX_CLONE_VFORK)

#define TIMER_ABSTIME 1U
#define CLOCK_REALTIME 0U
#define CLOCK_MONOTONIC 1U
#define NS_PER_SECOND 1000000000

/* C libraries keep these in 30 bits of a lock. A thread's own bit keeps it apart from the
 * number of the program, which its first thread has. */
long linux_thread_number(const bh_thread_t *thread) {
    return linux_number_of(thread->process, thread->thread_id);
}

long linux_number_of(const bh_process_t *process, uint64_t thread_id) {
    if (process && process->first_thread_id == thread_id) return linux_program_number(process);
    return (long)sched_thread_number(thread_id);
}

uint64_t linux_find_thread(const bh_process_t *process, long number) {
    const uint64_t thread_id = number == linux_program_number(process)
                                   ? process->first_thread_id
                                   : sched_find_thread_number(process, (uint32_t)number);
    const bh_thread_t *thread = sched_find_thread_by_id(thread_id);
    /* A joined thread is there for another moment */
    return thread && __atomic_load_n(&thread->personality_data[LINUX_THREAD_STATE],
                                     __ATOMIC_ACQUIRE) != LINUX_THREAD_LEAVES ? thread_id : 0U;
}

bh_operation_result_t linux_sys_gettid(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->thread) return bh_op_result_value(1);
    return bh_op_result_value(linux_thread_number(ctx->thread));
}

bh_operation_result_t linux_sys_set_tid_address(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->thread) return bh_op_result_value(-LINUX_EINVAL);
    ctx->thread->personality_data[LINUX_THREAD_CLEAR_TID] = ctx->regs.arg[0];
    return linux_sys_gettid(ctx);
}

static const bh_thread_t *leaving_thread(const bh_process_t *process) {
    uint32_t cursor = 0U;
    const bh_thread_t *thread;
    do {
        thread = process_next_thread(process->process_id, &cursor);
    } while (thread && thread->personality_data[LINUX_THREAD_STATE] != LINUX_THREAD_LEAVES);
    return thread;
}

/* A thread gives its place back a moment after the program was told that it ended. Wait for
 * that, and for nothing else: a program that has all the threads it may have is told at once. */
static bh_thread_t *create_thread(bh_process_t *process, const arch_user_entry_t *entry) {
    bh_thread_t *thread;
    const bh_thread_t *leaving;
    while ((thread = user_thread_create(process, entry)) == NULL &&
           (leaving = leaving_thread(process)) != NULL) {
        if (user_thread_wait_for_end(process, leaving->thread_id) != K_OK) return NULL;
    }
    return thread;
}

static bool write_number(uintptr_t address, long number) {
    const int32_t value = (int32_t)number;
    return bh_copy_to_user((void *)address, &value, sizeof(value)) == BH_OK;
}

bh_operation_result_t linux_sys_clone(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) return bh_op_result_value(-LINUX_EINVAL);
    const uintptr_t flags = ctx->regs.arg[0];
    const uintptr_t stack = ctx->regs.arg[1];
    const uintptr_t parent_tid = ctx->regs.arg[2];
#if defined(__x86_64__)
    const uintptr_t child_tid = ctx->regs.arg[3];
    const uintptr_t thread_pointer = ctx->regs.arg[4];
#else
    const uintptr_t thread_pointer = ctx->regs.arg[3];
    const uintptr_t child_tid = ctx->regs.arg[4];
#endif
    if ((flags & ~(uintptr_t)(COPY_OPTIONS | SPAWN_SHARES)) == SIGNAL_CHILD &&
        ((flags & SPAWN_SHARES) == 0U || (flags & SPAWN_SHARES) == SPAWN_SHARES))
        return bh_op_result_value(linux_fork(
            ctx, flags & ~(uintptr_t)SPAWN_SHARES, stack, parent_tid, child_tid,
            (flags & LINUX_CLONE_SETTLS) != 0U ? &thread_pointer : NULL));
    /* Anything else would be another call than the program made. The lowest byte is a signal,
     * which a thread does not send. */
    if ((flags & THREAD_SHARES) != THREAD_SHARES ||
        (flags & ~(uintptr_t)(THREAD_SHARES | THREAD_OPTIONS)) != 0U)
        return bh_op_result_value(-LINUX_ENOSYS);
    if (stack == 0U) return bh_op_result_value(-LINUX_EINVAL);

    arch_user_entry_t entry = {0};
    const kstatus_t status =
        arch_user_entry_copy(&entry, ctx->process->addr_space, ctx->frame, stack);
    if (status == K_ERR_UNSUPPORTED) return bh_op_result_value(-LINUX_ENOSYS);
    if (status != K_OK) return bh_op_result_value(-LINUX_EINVAL);

    const bool new_pointer = (flags & LINUX_CLONE_SETTLS) != 0U;
    const bool in_registers =
        arch_user_entry_set_thread_pointer(&entry, new_pointer ? &thread_pointer : NULL);

    bh_thread_t *thread = create_thread(ctx->process, &entry);
    if (!thread) return bh_op_result_value(-LINUX_EAGAIN);
    /* Refuses an address that the CPU would fault on */
    if (!in_registers &&
        sched_give_thread_pointer(thread, new_pointer ? thread_pointer
                                                      : sched_thread_pointer()) != K_OK) {
        (void)thread_destroy(thread);
        return bh_op_result_value(-LINUX_EPERM);
    }
    linux_signals_new_thread(thread);
    linux_schedule_new_thread(thread);
    if ((flags & LINUX_CLONE_CHILD_CLEARTID) != 0U)
        thread->personality_data[LINUX_THREAD_CLEAR_TID] = child_tid;

    /* Both threads find the number, whichever runs first */
    const long number = linux_thread_number(thread);
    if (((flags & LINUX_CLONE_PARENT_SETTID) != 0U && !write_number(parent_tid, number)) ||
        ((flags & LINUX_CLONE_CHILD_SETTID) != 0U && !write_number(child_tid, number))) {
        linux_signals_thread_ends(ctx->process, thread->thread_id);
        (void)thread_destroy(thread);
        return bh_op_result_value(-LINUX_EFAULT);
    }
    const uint64_t thread_id = thread->thread_id;
    if (user_thread_release(thread, 0U, 0U) != K_OK) {
        linux_signals_thread_ends(ctx->process, thread_id); /* it could be sent signals already */
        return bh_op_result_value(-LINUX_EAGAIN);
    }
    return bh_op_result_value(number);
}

/* pthread_join() waits for this word, and may then free the stack. The thread does not go back
 * to it. */
static void tell_that_it_ends(const bh_syscall_ctx_t *ctx) {
    const uintptr_t address = (uintptr_t)ctx->thread->personality_data[LINUX_THREAD_CLEAR_TID];
    ctx->thread->personality_data[LINUX_THREAD_CLEAR_TID] = 0U;
    ctx->thread->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_LEAVES;
    linux_signals_thread_ends(ctx->process, ctx->thread->thread_id);
    if (address != 0U && write_number(address, 0))
        (void)thread_wake(ctx->process, THREAD_WAIT_WORD, address, UINT32_MAX, 1U);
}

extern bh_operation_result_t bh_sys_thread_exit(bh_syscall_ctx_t *ctx);

/* Linux keeps only these bits of what a program gives */
#define EXIT_STATUS_MASK 0xFFU

bh_operation_result_t linux_sys_exit(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process || !ctx->thread) return bh_op_result_value(-LINUX_EINVAL);
    tell_that_it_ends(ctx);
    ctx->regs.arg[0] &= EXIT_STATUS_MASK;
    return bh_sys_thread_exit(ctx);
}

bh_operation_result_t linux_sys_exit_group(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) return bh_op_result_value(-LINUX_EINVAL);
    user_process_exit(ctx->process, (int32_t)(ctx->regs.arg[0] & EXIT_STATUS_MASK));
}

bh_operation_result_t linux_sys_sched_yield(bh_syscall_ctx_t *ctx) {
    (void)ctx;
    bh_thread_yield();
    return bh_op_result_value(0);
}

/* The CPUs that the program may use. Only a thread's own are known here. */
bh_operation_result_t linux_sys_sched_getaffinity(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->thread) return bh_op_result_value(-LINUX_EINVAL);
    const long number = (long)ctx->regs.arg[0];
    if (number != 0 && number != linux_thread_number(ctx->thread) &&
        number != linux_program_number(ctx->process))
        return bh_op_result_value(-LINUX_ESRCH);
    const uint64_t cpus = sched_allowed_cpus(ctx->thread);
    if (ctx->regs.arg[1] < sizeof(cpus)) return bh_op_result_value(-LINUX_EINVAL);
    if (bh_copy_to_user((void *)ctx->regs.arg[2], &cpus, sizeof(cpus)) != BH_OK)
        return bh_op_result_value(-LINUX_EFAULT);
    return bh_op_result_value((long)sizeof(cpus));
}

long linux_read_time(const bh_syscall_ctx_t *ctx, uintptr_t address, uint64_t *ns) {
    linux_timespec_t time = {0};
    const bool found = linux_times_from_user(ctx, &time, address, 1U) == BH_OK;
    if (!found || time.tv_sec < 0 || time.tv_nsec < 0 || time.tv_nsec >= NS_PER_SECOND) {
        /* Another thread may have changed it since a signal interrupted the call. The next call
         * must not take over the end of this one. */
        linux_not_interrupted(ctx);
        return found ? -LINUX_EINVAL : -LINUX_EFAULT;
    }
    /* What does not fit is longer than any program runs */
    const uint64_t seconds = (uint64_t)time.tv_sec;
    *ns = seconds >= UINT64_MAX / NS_PER_SECOND
        ? UINT64_MAX : seconds * NS_PER_SECOND + (uint64_t)time.tv_nsec;
    return 0;
}

/* rest: where the program wants to know how much is left after a signal, or 0 */
static long sleep_for(bh_syscall_ctx_t *ctx, uintptr_t address, bool absolute, uintptr_t rest) {
    uint64_t time = 0U;
    const long failed = linux_read_time(ctx, address, &time);
    if (failed != 0) return failed;
    uint64_t now = bh_ktime_now();
    const uint64_t end = linux_call_end(
        ctx, absolute ? time : (time > UINT64_MAX - now ? UINT64_MAX : now + time));
    if (!linux_sleep_or_signal(end)) return 0;
    now = bh_ktime_now();
    if (!absolute && rest != 0U) {
        const uint64_t left = end > now ? end - now : 0U;
        const linux_timespec_t time_left = {.tv_sec = (int64_t)(left / NS_PER_SECOND),
                                            .tv_nsec = (int64_t)(left % NS_PER_SECOND)};
        if (linux_times_to_user(ctx, rest, &time_left, 1U) != BH_OK) return -LINUX_EFAULT;
    }
    return linux_interrupted_until(ctx, end);
}

bh_operation_result_t linux_sys_nanosleep(bh_syscall_ctx_t *ctx) {
    return bh_op_result_value(sleep_for(ctx, ctx->regs.arg[0], false, ctx->regs.arg[1]));
}

bh_operation_result_t linux_sys_clock_nanosleep(bh_syscall_ctx_t *ctx) {
    const uint32_t clock = (uint32_t)ctx->regs.arg[0];
    const bool absolute = ((uint32_t)ctx->regs.arg[1] & TIMER_ABSTIME) != 0U;
    /* A length is the same on both clocks. The time of day is not known. */
    if (clock != CLOCK_MONOTONIC && (clock != CLOCK_REALTIME || absolute))
        return bh_op_result_value(-LINUX_EINVAL);
    return bh_op_result_value(sleep_for(ctx, ctx->regs.arg[2], absolute, ctx->regs.arg[3]));
}
