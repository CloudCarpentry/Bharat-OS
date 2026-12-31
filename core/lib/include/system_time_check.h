#ifndef BHARAT_SYSTEM_TIME_CHECK_H
#define BHARAT_SYSTEM_TIME_CHECK_H

#include <time_budget_check.h>

/*
 * For products that keep time for the system on each CPU (BHARAT_SCHED_SYSTEM_BUDGET_US). A program
 * that never stops asks for a whole CPU, gets no more than the product allows, and uses it all. If the
 * caller, which has a system priority, runs on the same CPU, it computes there too, for many
 * periods: neither of the two may keep the other one from its part.
 */

#define BH_SYSTEM_TIME_PERIODS 20U
/* The caller can use a tick too much in a period, and pays for it in the next one. With all the rest
 * as its budget, the program could then not use it up. So on the same CPU it gets less. */
#define BH_SYSTEM_TIME_ROOM_US 2000U

/* kept_us of BH_BUDGET_PERIOD_US are for the system. Returns 0, or the step that failed. */
static inline int32_t bh_system_time_run_parent(const bh_share_parent_t *p, uint32_t kept_us,
                                                bool same_cpu) {
    const uint32_t cpu = p->child_home;
    const uint32_t most = BH_BUDGET_PERIOD_US - kept_us;
    bh_process_periods_t before;
    bh_process_periods_t after;
    if (!bh_share_child_says(p, 0U)) return 1;
    if (kept_us != 0U && (bh_budget_give(p->process_cap, cpu, BH_BUDGET_PERIOD_US) != BH_ERR_RESOURCE_EXHAUSTED ||
                          bh_budget_give(p->process_cap, cpu, most + 1U) != BH_ERR_RESOURCE_EXHAUSTED)) return 2;
    if (bh_budget_give(p->process_cap, cpu, most - (same_cpu ? BH_SYSTEM_TIME_ROOM_US : 0U)) != 0) return 3;
    if (!bh_budget_start(p, BH_PROCESS_PRIORITY_TASK)) return 4;
    if (!same_cpu || kept_us == 0U) return 0;

    for (uint32_t way = 0; way < 2U; ++way) { /* in its own code, and in system calls */
        if (bh_budget_watch(p, cpu, 0U, &before) != 0) return 5;
        const uint64_t start = bh_budget_now_ns();
        while (bh_budget_now_ns() - start < BH_SYSTEM_TIME_PERIODS * BH_BUDGET_PERIOD_US * 1000ULL) {
            for (volatile uint32_t i = 0; way == 0U && i < 20000U; ++i) {}
        }
        if (bh_budget_watch(p, cpu, 0U, &after) != 0) return 6;
        /* The program had its whole budget in most periods */
        if (after.budgets_used_up - before.budgets_used_up < BH_SYSTEM_TIME_PERIODS / 2U) return 7;
    }
    return 0;
}

#endif
