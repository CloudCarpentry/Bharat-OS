#ifndef BHARAT_TIME_BUDGET_CHECK_H
#define BHARAT_TIME_BUDGET_CHECK_H

#include <bharat/rt_response.h>
#include <shared_memory_check.h>

/*
 * For kernels with time budgets (BH_PROCESS_OP_SET_BUDGET, BH_PROCESS_OP_END_PERIOD). Two programs
 * run on the same CPU. The one with the higher priority computes and never stops. The other one has
 * work in every period, which it can do only because the kernel lets the first one rest. At its
 * end it computes for too long, and has to be told so.
 */

#define BH_BUDGET_PERIOD_US 10000U
#define BH_BUDGET_RUNAWAY_US 6000U
/* Together 90 %. So a second run fails if the first one did not give its time back. */
#define BH_BUDGET_PERIODIC_US 3000U
#define BH_BUDGET_HOME_US 1000U /* for system calls, if these run on another CPU */
#define BH_BUDGET_ROUNDS 20U
#define BH_BUDGET_MSG_GO 42U
#define BH_BUDGET_KERNEL_US 1000U /* for the calculation. A guess, not measured */

static inline uint64_t bh_budget_now_ns(void) {
    uint64_t now = 0;
    (void)bh_syscall(SYSCALL_TIME_GET, 1, (long)(uintptr_t)&now, 0, 0, 0, 0);
    return now;
}

/* Returns the step that failed, and never returns if all is well: the parent ends it. */
static inline int32_t bh_budget_run_child(const bh_share_child_t *self, bool runaway) {
    uint32_t cap = 0;
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, 0)) return 101;
    if (!bh_share_receive(self, BH_BUDGET_MSG_GO, &cap)) return 102;
    if (runaway) {
        for (volatile uint32_t count = 0;; ++count) {}
    }
    /* Tells how often it was there before the end of its period */
    int32_t in_time = 0;
    for (uint32_t i = 0; i < BH_BUDGET_ROUNDS; ++i) {
        const long status = bh_shared_invoke(self->process_cap, BH_PROCESS_OP_END_PERIOD, 0, 0);
        if (status == 0) ++in_time;
        else if (status != BH_ERR_TIMEOUT) return 104;
    }
    const uint64_t start = bh_budget_now_ns();
    while (bh_budget_now_ns() - start < 2U * BH_BUDGET_PERIOD_US * 1000ULL) {}
    if (bh_shared_invoke(self->process_cap, BH_PROCESS_OP_END_PERIOD, 0, 0) != BH_ERR_TIMEOUT)
        return 105;
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, 1 + in_time)) return 103;
    for (;;) bh_share_sleep();
}

/* The same start as for the runaway. Then system calls without a pause, short ones and ones that look
 * through the objects of the program. */
static inline int32_t bh_budget_run_calls(const bh_share_child_t *self) {
    uint32_t cap = 0;
    bh_process_objects_t objects = {0};
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, 0)) return 101;
    if (!bh_share_receive(self, BH_BUDGET_MSG_GO, &cap)) return 102;
    for (;;) {
        (void)bh_budget_now_ns();
        (void)bh_shared_invoke(self->process_cap, BH_PROCESS_OP_QUERY_OBJECTS, 0, &objects);
    }
}

static inline long bh_budget_give(uint32_t process_cap, uint32_t cpu, uint32_t budget_us) {
    const bh_process_budget_t request = {.version = BH_PROCESS_BUDGET_ABI_VERSION,
        .struct_size = sizeof(request), .cpu = cpu, .budget_us = budget_us,
        .period_us = BH_BUDGET_PERIOD_US};
    return bh_shared_invoke(process_cap, BH_PROCESS_OP_SET_BUDGET, &request, 0);
}

static inline long bh_budget_watch(const bh_share_parent_t *p, uint32_t cpu, uint32_t notify_cap,
                                   bh_process_periods_t *periods) {
    *periods = (bh_process_periods_t){.version = BH_PROCESS_PERIODS_ABI_VERSION,
        .struct_size = sizeof(*periods), .cpu = cpu, .notify_cap = notify_cap};
    return bh_shared_invoke(p->process_cap, BH_PROCESS_OP_END_PERIOD, periods, 0);
}

static inline bool bh_budget_start(const bh_share_parent_t *p, uint32_t priority) {
    return bh_shared_invoke(p->process_cap, BH_PROCESS_OP_PLACE,
                            (const void *)(uintptr_t)(1UL << p->child_home),
                            (void *)(uintptr_t)priority) == 0 &&
           bh_share_tell(p, BH_BUDGET_MSG_GO, 0U);
}

/* Both programs have just been started on the same CPU. Returns 0, or the step that failed. */
static inline int32_t bh_budget_run_parent(const bh_share_parent_t *runaway,
                                           const bh_share_parent_t *periodic) {
    const uint32_t cpu = runaway->child_home;
    bh_process_periods_t periods;
    bh_rt_program_t plan[2] = {
        {BH_PROCESS_PRIORITY_TASK + 1U, BH_BUDGET_RUNAWAY_US, BH_BUDGET_PERIOD_US, BH_BUDGET_PERIOD_US, 0U, 0U, 0U},
        {BH_PROCESS_PRIORITY_TASK, BH_BUDGET_PERIOD_US - BH_BUDGET_RUNAWAY_US, BH_BUDGET_PERIOD_US,
         BH_BUDGET_PERIOD_US, 0U, 0U, 0U}};
    if (bh_rt_all_in_time(plan, 2U, BH_BUDGET_KERNEL_US)) return 12;
    plan[1].budget_us = BH_BUDGET_PERIODIC_US;
    if (!bh_rt_all_in_time(plan, 2U, BH_BUDGET_KERNEL_US)) return 13;
    if (!bh_share_child_says(runaway, 0U) || !bh_share_child_says(periodic, 0U)) return 1;
    if (bh_budget_give(runaway->process_cap, cpu, 0U) != BH_ERR_INVALID_ARGUMENT) return 2;
    if (bh_budget_give(runaway->process_cap, cpu, BH_BUDGET_PERIOD_US + 1U) !=
        BH_ERR_INVALID_ARGUMENT) return 3;
    if (bh_budget_give(runaway->self_process_cap, cpu, 1U) == 0) return 4;
    if (bh_budget_watch(runaway, cpu, 0U, &periods) != BH_ERR_NOT_FOUND) return 14;
    if (bh_shared_invoke(runaway->self_process_cap, BH_PROCESS_OP_END_PERIOD, 0, 0) !=
        BH_ERR_BAD_STATE) return 15;
#if BH_BUDGET_REQUIRED
    if (bh_shared_invoke(runaway->process_cap, BH_PROCESS_OP_PLACE, (const void *)(uintptr_t)(1UL << cpu),
                         (void *)(uintptr_t)BH_PROCESS_PRIORITY_TASK) != BH_ERR_ACCESS_DENIED) return 20;
#endif
    if (bh_budget_give(runaway->process_cap, cpu, BH_BUDGET_RUNAWAY_US) != 0) return 5;
    if (bh_budget_watch(runaway, cpu, runaway->event_cap, &periods) != 0 ||
        periods.missed_deadlines != 0U || periods.budgets_used_up != 0U) return 16;
    if (bh_budget_give(runaway->process_cap, cpu, 1U) != BH_ERR_BAD_STATE) return 6;
    /* More than is left changes nothing */
    if (bh_budget_give(periodic->process_cap, cpu, BH_BUDGET_PERIOD_US - BH_BUDGET_RUNAWAY_US + 1U) !=
        BH_ERR_RESOURCE_EXHAUSTED) return 7;
    if (bh_budget_give(periodic->process_cap, cpu, BH_BUDGET_PERIODIC_US) != 0) return 8;

#if BH_BUDGET_REQUIRED
    /* Their system calls run on another CPU, with the same priority */
    if (runaway->other_home != 0U) {
        const uint32_t home = (uint32_t)__builtin_ctz(runaway->other_home);
        if (bh_shared_invoke(runaway->process_cap, BH_PROCESS_OP_PLACE, (const void *)(uintptr_t)(1UL << cpu),
                             (void *)(uintptr_t)BH_PROCESS_PRIORITY_TASK) != BH_ERR_ACCESS_DENIED) return 21;
        if (bh_budget_give(runaway->process_cap, home, BH_BUDGET_HOME_US) != 0 ||
            bh_budget_give(periodic->process_cap, home, BH_BUDGET_HOME_US) != 0) return 22;
    }
#endif

    if (!bh_budget_start(runaway, BH_PROCESS_PRIORITY_TASK + 1U) ||
        !bh_budget_start(periodic, BH_PROCESS_PRIORITY_TASK)) return 9;
    bh_bootstrap_service_event_t event = {0};
    uint32_t length = 0;
    if (ipc_endpoint_receive(periodic->event_cap, &event, sizeof(event), &length, 2U * BH_SHARE_TICKS,
                             0) != 0 || length != sizeof(event) ||
        event.type != BH_BOOTSTRAP_EVENT_READY) return 10;
    /* Without the limit it would never run. How often it was in time says little here, because an
     * emulator on a busy computer is late itself. */
    if (event.status < 2) return 11;
    if (bh_budget_watch(periodic, cpu, 0U, &periods) != 0 || periods.missed_deadlines == 0U) return 17;
    if (bh_budget_watch(runaway, cpu, 0U, &periods) != 0 || periods.missed_deadlines != 0U ||
        periods.budgets_used_up == 0U) return 18;
    return ipc_endpoint_receive(runaway->event_cap, &event, sizeof(event), &length, BH_SHARE_TICKS,
                                0) == BH_ERR_INTERRUPTED ? 0 : 19;
}

#endif
