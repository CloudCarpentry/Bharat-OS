#include "linux_thread.h"

#include "linux_errno.h"
#include "linux_time.h"
#include "process/user_thread.h"
#include "syscall/usercopy.h"
#include "time/ktime.h"

/* The threads of a Linux program are those of a native one, see program-threads.md. All
 * these calls run on the home CPU of the program. */

#define CLONE_VM 0x00000100U
#define CLONE_FS 0x00000200U
#define CLONE_FILES 0x00000400U
#define CLONE_SIGHAND 0x00000800U
#define CLONE_THREAD 0x00010000U
#define CLONE_SYSVSEM 0x00040000U
#define CLONE_SETTLS 0x00080000U
#define CLONE_PARENT_SETTID 0x00100000U
#define CLONE_CHILD_CLEARTID 0x00200000U
#define CLONE_DETACHED 0x00400000U /* Linux ignores it, and musl sets it */
#define CLONE_CHILD_SETTID 0x01000000U

/* A thread shares all of these with the others */
#define THREAD_SHARES (CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD)
#define THREAD_OPTIONS (CLONE_SYSVSEM | CLONE_SETTLS | CLONE_PARENT_SETTID | \
                        CLONE_CHILD_CLEARTID | CLONE_DETACHED | CLONE_CHILD_SETTID)

/* An ended thread gives its place back a moment after the program was told that it ended */
#define THREAD_PLACE_WAIT_TICKS 3U

#define TIMER_ABSTIME 1U
#define CLOCK_REALTIME 0U
#define CLOCK_MONOTONIC 1U
#define NS_PER_SECOND 1000000000

/* C libraries keep these in 30 bits of a lock. A thread's own bit keeps it apart from the
 * number of the program, which its first thread has. */
#define THREAD_NUMBER_BIT 0x10000000U
#define THREAD_PLACE_BITS 21U /* CPU and slot */
#define THREAD_AGE_MASK 0x7FU

long linux_thread_number(const bh_thread_t *thread) {
    if (thread->process && thread->process->main_thread == thread)
        return (long)(thread->process->process_id & 0x7FFFFFFFU);
    const uint32_t place = (uint32_t)thread->thread_id & ((1U << THREAD_PLACE_BITS) - 1U);
    const uint32_t age = (uint32_t)(thread->thread_id >> 32) & THREAD_AGE_MASK;
    return (long)(THREAD_NUMBER_BIT | (age << THREAD_PLACE_BITS) | place);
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

static bh_thread_t *create_thread(bh_process_t *process, const arch_user_entry_t *entry) {
    bh_thread_t *thread = user_thread_create(process, entry);
    for (uint32_t tick = 0; !thread && tick < THREAD_PLACE_WAIT_TICKS; ++tick) {
        sched_sleep(1U);
        thread = user_thread_create(process, entry);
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
    /* A copy of the program is not possible yet, and anything else would be another call than
     * the program made. The lowest byte is a signal, which a thread does not send. */
    if ((flags & THREAD_SHARES) != THREAD_SHARES ||
        (flags & ~(uintptr_t)(THREAD_SHARES | THREAD_OPTIONS)) != 0U)
        return bh_op_result_value(-LINUX_ENOSYS);
    if (stack == 0U) return bh_op_result_value(-LINUX_EINVAL);

    arch_user_entry_t entry = {0};
    const kstatus_t status =
        arch_user_entry_copy(&entry, ctx->process->addr_space, ctx->frame, stack);
    if (status == K_ERR_UNSUPPORTED) return bh_op_result_value(-LINUX_ENOSYS);
    if (status != K_OK) return bh_op_result_value(-LINUX_EINVAL);

    const bool new_pointer = (flags & CLONE_SETTLS) != 0U;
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
    thread->personality_data[LINUX_THREAD_SIGNAL_MASK] =
        ctx->thread->personality_data[LINUX_THREAD_SIGNAL_MASK];
    if ((flags & CLONE_CHILD_CLEARTID) != 0U)
        thread->personality_data[LINUX_THREAD_CLEAR_TID] = child_tid;

    /* Both threads find the number, whichever runs first */
    const long number = linux_thread_number(thread);
    if (((flags & CLONE_PARENT_SETTID) != 0U && !write_number(parent_tid, number)) ||
        ((flags & CLONE_CHILD_SETTID) != 0U && !write_number(child_tid, number))) {
        (void)thread_destroy(thread);
        return bh_op_result_value(-LINUX_EFAULT);
    }
    return bh_op_result_value(user_thread_release(thread, 0U, 0U) == K_OK ? number
                                                                         : -LINUX_EAGAIN);
}

/* pthread_join() waits for this word, and may then free the stack. The thread does not go back
 * to it. */
static void tell_that_it_ends(const bh_syscall_ctx_t *ctx) {
    const uintptr_t address = (uintptr_t)ctx->thread->personality_data[LINUX_THREAD_CLEAR_TID];
    ctx->thread->personality_data[LINUX_THREAD_CLEAR_TID] = 0U;
    if (address != 0U && write_number(address, 0))
        (void)thread_wake(ctx->process, THREAD_WAIT_WORD, address, UINT32_MAX, 1U);
}

static const bh_thread_t *another_thread(const bh_syscall_ctx_t *ctx) {
    uint32_t cursor = 0U;
    const bh_thread_t *thread;
    do {
        thread = process_next_thread(ctx->process->process_id, &cursor);
    } while (thread && thread == ctx->thread);
    return thread;
}

extern bh_operation_result_t bh_sys_thread_exit(bh_syscall_ctx_t *ctx);

bh_operation_result_t linux_sys_exit(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process || !ctx->thread) return bh_op_result_value(-LINUX_EINVAL);
    tell_that_it_ends(ctx);
    if (ctx->process->main_thread == ctx->thread) {
        /* The kernel ends a program with its first thread, and Linux with its last one */
        const bh_thread_t *other;
        while ((other = another_thread(ctx)) != NULL)
            (void)user_thread_wait_for_end(ctx->process, other->thread_id);
    }
    return bh_sys_thread_exit(ctx);
}

bh_operation_result_t linux_sys_exit_group(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) return bh_op_result_value(-LINUX_EINVAL);
    /* If a CPU does not answer now, the kernel tries again until all threads are gone */
    (void)process_end_threads(ctx->process);
    return bh_sys_thread_exit(ctx);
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
        number != linux_thread_number(ctx->process->main_thread))
        return bh_op_result_value(-LINUX_ESRCH);
    const uint64_t cpus = sched_allowed_cpus(ctx->thread);
    if (ctx->regs.arg[1] < sizeof(cpus)) return bh_op_result_value(-LINUX_EINVAL);
    if (bh_copy_to_user((void *)ctx->regs.arg[2], &cpus, sizeof(cpus)) != BH_OK)
        return bh_op_result_value(-LINUX_EFAULT);
    return bh_op_result_value((long)sizeof(cpus));
}

long linux_read_time(const bh_syscall_ctx_t *ctx, uintptr_t address, uint64_t *ns) {
    linux_timespec_t time = {0};
    if (linux_times_from_user(ctx, &time, address, 1U) != BH_OK)
        return -LINUX_EFAULT;
    if (time.tv_sec < 0 || time.tv_nsec < 0 || time.tv_nsec >= NS_PER_SECOND)
        return -LINUX_EINVAL;
    /* What does not fit is longer than any program runs */
    const uint64_t seconds = (uint64_t)time.tv_sec;
    *ns = seconds >= UINT64_MAX / NS_PER_SECOND
        ? UINT64_MAX : seconds * NS_PER_SECOND + (uint64_t)time.tv_nsec;
    return 0;
}

void linux_sleep_until(uint64_t end) {
    uint64_t now;
    while ((now = bh_ktime_now()) < end) sched_sleep(sched_ticks_for_ns(end - now));
}

static long sleep_for(const bh_syscall_ctx_t *ctx, uintptr_t address, bool absolute) {
    uint64_t time = 0U;
    const long failed = linux_read_time(ctx, address, &time);
    if (failed != 0) return failed;
    const uint64_t now = bh_ktime_now();
    linux_sleep_until(absolute ? time : (time > UINT64_MAX - now ? UINT64_MAX : now + time));
    return 0;
}

/* No signal interrupts a sleep, so there is never a rest to report. */
bh_operation_result_t linux_sys_nanosleep(bh_syscall_ctx_t *ctx) {
    return bh_op_result_value(sleep_for(ctx, ctx->regs.arg[0], false));
}

bh_operation_result_t linux_sys_clock_nanosleep(bh_syscall_ctx_t *ctx) {
    const uint32_t clock = (uint32_t)ctx->regs.arg[0];
    const bool absolute = ((uint32_t)ctx->regs.arg[1] & TIMER_ABSTIME) != 0U;
    /* A length is the same on both clocks. The time of day is not known. */
    if (clock != CLOCK_MONOTONIC && (clock != CLOCK_REALTIME || absolute))
        return bh_op_result_value(-LINUX_EINVAL);
    return bh_op_result_value(sleep_for(ctx, ctx->regs.arg[2], absolute));
}
