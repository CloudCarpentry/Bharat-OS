#ifndef BHARAT_LOCK_TIME_CHECK_H
#define BHARAT_LOCK_TIME_CHECK_H

#include <thread_check.h>
#include <time_budget_check.h>

/*
 * For products that keep time for locks on a CPU (BHARAT_SCHED_LOCK_BUDGET_US). A program has three
 * threads, with these priorities:
 *   - The one that computes has the highest. It uses up the budget of the program on its CPU.
 *   - The one that waits for a lock. It is on another CPU if there is one.
 *   - The holder of the lock, on the CPU of the first one. It has 20 periods of work to finish.
 * So the holder never gets time from the budget of its program, and nobody would free the lock.
 * Another program computes on that CPU all the time. It is less urgent than the one that waits, and
 * has to get its whole budget meanwhile.
 */

#define BH_LOCK_TIME_BUDGET_US 1000U /* of the program with the lock, on each of its CPUs */
#define BH_LOCK_TIME_ROOM_US 2000U   /* what is used a tick too long, see system_time_check.h */
#define BH_LOCK_TIME_PERIODS 20U
#define BH_LOCK_TIME_MSG_GO 64U      /* plus the CPU for the lock */
#define BH_LOCK_TIME_COMPUTES BH_PROCESS_PRIORITY_TASK
#define BH_LOCK_TIME_WAITS (BH_PROCESS_PRIORITY_TASK - 1U)
#define BH_LOCK_TIME_HOLDS (BH_PROCESS_PRIORITY_TASK - 2U) /* also the other program */
#define BH_LOCK_TIME_THREADS 3U
#define BH_LOCK_TIME_LENGTH 0x8000U  /* one page and two stacks. Some MPUs need a power of two. */
_Static_assert(0x1000U + 2U * BH_THREAD_STACK <= BH_LOCK_TIME_LENGTH, "room for the stacks");

/* ---- The program with the lock ---- */

typedef struct {
    uint32_t process_cap;
    uint32_t lock;
    uint32_t computes;
    uint32_t done;
    uint32_t failed;
} bh_lock_time_state_t;

static __attribute__((unused)) void bh_lock_time_holder(void *argument) {
    bh_lock_time_state_t *state = argument;
    const uint32_t number = bh_thread_number(state->process_cap);
    __atomic_store_n(&state->lock, number, __ATOMIC_RELEASE);
    while (__atomic_load_n(&state->lock, __ATOMIC_ACQUIRE) == number) bh_share_sleep();
    __atomic_store_n(&state->computes, 1U, __ATOMIC_RELEASE);
    const uint64_t start = bh_budget_now_ns();
    while (bh_budget_now_ns() - start < BH_LOCK_TIME_PERIODS * BH_BUDGET_PERIOD_US * 1000ULL) {}
    __atomic_store_n(&state->done, 1U, __ATOMIC_RELEASE);
    if (number == 0U || bh_thread_pass_lock(state->process_cap, &state->lock) != 0) state->failed = 1U;
}

static __attribute__((unused)) void bh_lock_time_computes(void *argument) {
    bh_lock_time_state_t *state = argument;
    while (__atomic_load_n(&state->computes, __ATOMIC_ACQUIRE) == 0U) bh_share_sleep();
    while (__atomic_load_n(&state->done, __ATOMIC_ACQUIRE) == 0U) {}
}

/* Returns the step that failed, and never returns if all is well: the parent ends it. */
static inline int32_t bh_lock_time_run_child(const bh_share_child_t *self, uint32_t home) {
    const uint32_t me = self->process_cap;
    bh_private_memory_t memory = {0};
    uint32_t message = 0, length = 0, none = 0;
    uint64_t ids[2];
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, 0)) return 101;
    if (ipc_endpoint_receive(self->receive_cap, &message, sizeof(message), &length, BH_SHARE_TICKS,
                             &none) != 0 || length != sizeof(message) || message < BH_LOCK_TIME_MSG_GO) return 102;
    const uint32_t on_cpu = 1U << (message - BH_LOCK_TIME_MSG_GO);
    if (bh_private_reserve(me, BH_THREAD_ADDRESS, BH_LOCK_TIME_LENGTH, BH_SHARE_RW, &memory) != 0)
        return 103;
    bh_lock_time_state_t *state = memory.address;
    uint8_t *stack = (uint8_t *)memory.address + 0x1000U;
    state->process_cap = me;
    if (bh_thread_run(me, bh_lock_time_holder, state, stack, BH_THREAD_STACK, on_cpu,
                      BH_LOCK_TIME_HOLDS, &ids[0]) != 0) return 104;
    if (bh_thread_run(me, bh_lock_time_computes, state, stack + BH_THREAD_STACK, BH_THREAD_STACK, on_cpu,
                      BH_LOCK_TIME_COMPUTES, &ids[1]) != 0) return 105;
    while (__atomic_load_n(&state->lock, __ATOMIC_ACQUIRE) == 0U) bh_share_sleep();
    if (bh_shared_invoke(me, BH_PROCESS_OP_PLACE, (const void *)(uintptr_t)(1UL << home),
                         (void *)(uintptr_t)BH_LOCK_TIME_WAITS) != 0) return 106;

    const uint32_t word = __atomic_or_fetch(&state->lock, BH_LOCK_WAITERS, __ATOMIC_RELAXED);
    if (bh_thread_wait_lock(me, &state->lock, word, BH_SHARE_TICKS) != 0) return 107;
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, 1)) return 108;
    for (uint32_t i = 0; i < 2U; ++i) {
        if (bh_thread_join(me, ids[i]) != 0) return 109;
    }
    if (state->failed != 0U || bh_thread_pass_lock(me, &state->lock) != 0) return 110;
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, 2)) return 111;
    for (;;) bh_share_sleep();
}

/* ---- The program that starts both ---- */

/* p has the lock, and runs computes all the time (bh_budget_run_child). Both have just been started.
 * The CPU of runs is the one for the lock. Of each period there, kept_us are not for programs.
 * Returns 0, or the step that failed. */
static inline int32_t bh_lock_time_run_parent(const bh_share_parent_t *p, const bh_share_parent_t *runs,
                                              uint32_t kept_us) {
    const uint32_t cpu = runs->child_home, home = p->child_home;
    const uint32_t most = BH_BUDGET_PERIOD_US - kept_us;
    bh_process_objects_t objects = {0};
    bh_process_periods_t before;
    bh_process_periods_t after;
    if (!bh_share_child_says(p, 0U) || !bh_share_child_says(runs, 0U)) return 1;
    if (!bh_limit_query_objects(p->process_cap, &objects) ||
        !bh_limit_set_objects(p->process_cap, objects.endpoint_limit, objects.process_limit,
                              BH_LOCK_TIME_THREADS)) return 2;
    if (bh_budget_give(runs->process_cap, cpu, most + 1U) != BH_ERR_RESOURCE_EXHAUSTED) return 3;
    if (bh_budget_give(p->process_cap, home, BH_LOCK_TIME_BUDGET_US) != 0 ||
        (cpu != home && bh_budget_give(p->process_cap, cpu, BH_LOCK_TIME_BUDGET_US) != 0) ||
        bh_shared_invoke(p->process_cap, BH_PROCESS_OP_PLACE,
                         (const void *)(uintptr_t)((1UL << home) | (1UL << cpu)),
                         (void *)(uintptr_t)BH_LOCK_TIME_COMPUTES) != 0) return 4;
    if (bh_budget_give(runs->process_cap, cpu, most - BH_LOCK_TIME_ROOM_US - BH_LOCK_TIME_BUDGET_US) != 0 ||
        !bh_budget_start(runs, BH_LOCK_TIME_HOLDS)) return 5;
    if (bh_budget_watch(runs, cpu, 0U, &before) != 0) return 6;
    if (!bh_share_tell(p, BH_LOCK_TIME_MSG_GO + cpu, 0U)) return 7;
    if (!bh_share_child_says(p, 1U)) return 8;
    if (bh_budget_watch(runs, cpu, 0U, &after) != 0) return 9;
    /* The other program had its whole budget in most periods */
    if (after.budgets_used_up - before.budgets_used_up < BH_LOCK_TIME_PERIODS / 2U) return 10;
    return bh_share_child_says(p, 2U) ? 0 : 11;
}

#endif
