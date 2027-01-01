#include "linux_schedule.h"

#include "linux_errno.h"
#include "linux_thread.h"
#include "syscall/usercopy.h"

/* LINUX_THREAD_SCHEDULE has the policy in the lowest byte, and the priority above it. Only the home
 * CPU of the program uses it. What the scheduler knows may follow a moment later, if the thread is
 * on another CPU. */
#define POLICY_BITS 8U
#define POLICY_MASK ((1U << POLICY_BITS) - 1U)

/* With SCHED_FIFO a thread does not take turns with others of its priority */
#define NO_SLICE UINT32_MAX

static uint32_t schedule_of(const bh_thread_t *thread) {
    return (uint32_t)thread->personality_data[LINUX_THREAD_SCHEDULE];
}

static uint32_t slice_of(uint32_t schedule) {
    return (schedule & POLICY_MASK) == LINUX_SCHED_FIFO ? NO_SLICE : SCHED_DEFAULT_SLICE_TICKS;
}

uint32_t linux_schedule_limit(const bh_process_t *process) {
    const uint32_t limit = process->priority_limit;
    if (limit <= LINUX_NORMAL_PRIORITY) return 0U;
    return limit - LINUX_NORMAL_PRIORITY < LINUX_RT_LEVELS ? limit - LINUX_NORMAL_PRIORITY
                                                          : LINUX_RT_LEVELS;
}

/* 0: the calling one. Only threads of the same program are found. */
static long find_thread(const bh_syscall_ctx_t *ctx, bh_thread_t **out) {
    const int32_t number = (int32_t)ctx->regs.arg[0];
    if (number < 0) return -LINUX_EINVAL;
    *out = number == 0 ? ctx->thread
                       : sched_find_thread_by_id(linux_find_thread(ctx->process, number));
    return *out ? 0 : -LINUX_ESRCH;
}

/* The CPU of the thread changes the priority. As with a wake-up, nobody would ask again. */
static void set_priority(const bh_thread_t *thread, uint32_t priority) {
    const uint64_t thread_id = thread->thread_id;
    while (sched_set_priority(thread_id, priority) == K_ERR_NO_RESOURCES) sched_sleep(1U);
}

static long set_schedule(const bh_syscall_ctx_t *ctx, bh_thread_t *thread, uint32_t policy,
                         int32_t level) {
    const bool normal = policy == LINUX_SCHED_OTHER;
    if (policy > LINUX_SCHED_RR || level < 0 || (uint32_t)level > LINUX_RT_LEVELS ||
        normal != (level == 0)) return -LINUX_EINVAL;
    if ((uint32_t)level > linux_schedule_limit(ctx->process)) return -LINUX_EPERM;

    const uint32_t limit = ctx->process->priority_limit;
    uint32_t priority = normal && limit < LINUX_NORMAL_PRIORITY
                            ? limit : LINUX_NORMAL_PRIORITY + (uint32_t)level;
    if (!sched_budget_permits(ctx->process, thread->affinity_mask, priority)) {
        if (!normal) return -LINUX_EPERM;
        priority = SCHED_PRIORITY_WITHOUT_BUDGET;
    }
    const uint32_t schedule = policy | (uint32_t)level << POLICY_BITS;
    thread->personality_data[LINUX_THREAD_SCHEDULE] = schedule;
    thread->time_slice_ticks = slice_of(schedule);
    set_priority(thread, priority);
    if (thread == ctx->thread) bh_thread_yield(); /* others may be more urgent now */
    return 0;
}

static long read_level(uintptr_t address, int32_t *level) {
    if (address == 0U) return -LINUX_EINVAL;
    return bh_copy_from_user(level, (const void *)address, sizeof(*level)) == BH_OK
               ? 0 : -LINUX_EFAULT;
}

bh_operation_result_t linux_sys_sched_setscheduler(bh_syscall_ctx_t *ctx) {
    bh_thread_t *thread = NULL;
    int32_t level = 0;
    long failed = read_level(ctx->regs.arg[2], &level);
    if (failed == 0) failed = find_thread(ctx, &thread);
    return bh_op_result_value(
        failed != 0 ? failed : set_schedule(ctx, thread, (uint32_t)ctx->regs.arg[1], level));
}

bh_operation_result_t linux_sys_sched_setparam(bh_syscall_ctx_t *ctx) {
    bh_thread_t *thread = NULL;
    int32_t level = 0;
    long failed = read_level(ctx->regs.arg[1], &level);
    if (failed == 0) failed = find_thread(ctx, &thread);
    return bh_op_result_value(
        failed != 0 ? failed : set_schedule(ctx, thread, schedule_of(thread) & POLICY_MASK, level));
}

bh_operation_result_t linux_sys_sched_getscheduler(bh_syscall_ctx_t *ctx) {
    bh_thread_t *thread = NULL;
    const long failed = find_thread(ctx, &thread);
    return bh_op_result_value(failed != 0 ? failed : (long)(schedule_of(thread) & POLICY_MASK));
}

bh_operation_result_t linux_sys_sched_getparam(bh_syscall_ctx_t *ctx) {
    bh_thread_t *thread = NULL;
    if (ctx->regs.arg[1] == 0U) return bh_op_result_value(-LINUX_EINVAL);
    const long failed = find_thread(ctx, &thread);
    if (failed != 0) return bh_op_result_value(failed);
    const int32_t level = (int32_t)(schedule_of(thread) >> POLICY_BITS);
    return bh_op_result_value(bh_copy_to_user((void *)ctx->regs.arg[1], &level, sizeof(level)) ==
                              BH_OK ? 0 : -LINUX_EFAULT);
}

static long bound_of(uintptr_t policy, long of_real_time) {
    switch ((uint32_t)policy) {
    case LINUX_SCHED_OTHER: return 0;
    case LINUX_SCHED_FIFO:
    case LINUX_SCHED_RR: return of_real_time;
    default: return -LINUX_EINVAL;
    }
}

bh_operation_result_t linux_sys_sched_get_priority_max(bh_syscall_ctx_t *ctx) {
    return bh_op_result_value(bound_of(ctx->regs.arg[0], (long)LINUX_RT_LEVELS));
}

bh_operation_result_t linux_sys_sched_get_priority_min(bh_syscall_ctx_t *ctx) {
    return bh_op_result_value(bound_of(ctx->regs.arg[0], 1));
}

void linux_schedule_new_thread(bh_thread_t *thread) {
    /* One that got a lower priority, because its program has no time budget, is a normal one */
    const bh_thread_t *creator = sched_current_thread();
    const uint32_t schedule = thread->base_priority == creator->base_priority
                                  ? schedule_of(creator) : LINUX_SCHED_OTHER;
    thread->personality_data[LINUX_THREAD_SCHEDULE] = schedule;
    thread->time_slice_ticks = slice_of(schedule);
}
