#ifndef BHARAT_TIME_BUDGET_CHECK_H
#define BHARAT_TIME_BUDGET_CHECK_H

#include <shared_memory_check.h>

/*
 * For kernels with time budgets (BH_PROCESS_OP_SET_BUDGET). Two programs run on the same CPU. The
 * one with the higher priority computes and never stops. The other one has work in every period,
 * which it can do only because the kernel lets the first one rest.
 */

#define BH_BUDGET_PERIOD_US 10000U
#define BH_BUDGET_RUNAWAY_US 6000U
/* Together 90 %. So a second run fails if the first one did not give its time back. */
#define BH_BUDGET_PERIODIC_US 3000U
#define BH_BUDGET_ROUNDS 20U
#define BH_BUDGET_MSG_GO 42U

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
    uint64_t start = bh_budget_now_ns();
    for (uint32_t i = 0; i < BH_BUDGET_ROUNDS; ++i) {
        start += BH_BUDGET_PERIOD_US * 1000ULL;
        uint64_t now;
        while ((now = bh_budget_now_ns()) < start) bh_share_sleep();
        if (now < start + BH_BUDGET_PERIOD_US * 1000ULL) ++in_time;
        else start = now; /* the emulator stopped for a while, or the kernel failed */
    }
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, 1 + in_time)) return 103;
    for (;;) bh_share_sleep();
}

static inline long bh_budget_give(uint32_t process_cap, uint32_t cpu, uint32_t budget_us) {
    const bh_process_budget_t request = {.version = BH_PROCESS_BUDGET_ABI_VERSION,
        .struct_size = sizeof(request), .cpu = cpu, .budget_us = budget_us,
        .period_us = BH_BUDGET_PERIOD_US};
    return bh_shared_invoke(process_cap, BH_PROCESS_OP_SET_BUDGET, &request, 0);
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
    if (!bh_share_child_says(runaway, 0U) || !bh_share_child_says(periodic, 0U)) return 1;
    if (bh_budget_give(runaway->process_cap, cpu, 0U) != BH_ERR_INVALID_ARGUMENT) return 2;
    if (bh_budget_give(runaway->process_cap, cpu, BH_BUDGET_PERIOD_US + 1U) !=
        BH_ERR_INVALID_ARGUMENT) return 3;
    if (bh_budget_give(runaway->self_process_cap, cpu, 1U) == 0) return 4;
    if (bh_budget_give(runaway->process_cap, cpu, BH_BUDGET_RUNAWAY_US) != 0) return 5;
    if (bh_budget_give(runaway->process_cap, cpu, 1U) != BH_ERR_BAD_STATE) return 6;
    /* More than is left changes nothing */
    if (bh_budget_give(periodic->process_cap, cpu, BH_BUDGET_PERIOD_US - BH_BUDGET_RUNAWAY_US + 1U) !=
        BH_ERR_RESOURCE_EXHAUSTED) return 7;
    if (bh_budget_give(periodic->process_cap, cpu, BH_BUDGET_PERIODIC_US) != 0) return 8;

    if (!bh_budget_start(runaway, BH_PROCESS_PRIORITY_TASK + 1U) ||
        !bh_budget_start(periodic, BH_PROCESS_PRIORITY_TASK)) return 9;
    bh_bootstrap_service_event_t event = {0};
    uint32_t length = 0;
    if (ipc_endpoint_receive(periodic->event_cap, &event, sizeof(event), &length, 2U * BH_SHARE_TICKS,
                             0) != 0 || length != sizeof(event) ||
        event.type != BH_BOOTSTRAP_EVENT_READY) return 10;
    /* An emulator can be late itself, so not every period counts */
    return event.status > (int32_t)(BH_BUDGET_ROUNDS / 2U) ? 0 : 11;
}

#endif
