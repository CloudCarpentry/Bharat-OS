#ifndef BHARAT_RT_RESPONSE_H
#define BHARAT_RT_RESPONSE_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Whether programs with time budgets on one CPU all meet their deadlines, for a supervisor before
 * it starts them. The longest time R from the start of a period until a program has done its work:
 *
 *   R = own budget + lock_us + kernel_us + for each other program of the same or a higher priority:
 *       its budget * roundup((R + its late_us) / its period)
 *
 * This is as good as its numbers. kernel_us must be at least what the kernel and its interrupts can
 * take in that time, one tick by which a period begins late, and what the other programs run beyond
 * their budgets, which is up to a tick and a system call for each. Measure it on the board.
 * lock_us is for a lock with priority inheritance, bh_rt_mutex_t, that another thread of the program
 * may have on another CPU. Without inheritance such a wait has no limit.
 * Programs without a budget on the CPU, or that get their input from others, are not in it.
 */
#define BH_RT_NEVER UINT32_MAX

typedef struct {
    uint32_t priority;
    uint32_t budget_us;
    uint32_t period_us;
    uint32_t deadline_us; /* from the start of the period, at most the period */
    /* How long after the start of its period the program can still begin to use its time. 0 if it
     * always begins at once. Otherwise period - budget is safe. */
    uint32_t late_us;
    /* How long its work can wait for locks that threads on other CPUs have, all waits of a period
     * together, or 0. Threads that share its budget are in the budget. */
    uint32_t lock_us;
} bh_rt_program_t;

/* programs[which] needs so long, or BH_RT_NEVER if that is more than its deadline */
static inline uint32_t bh_rt_response_us(const bh_rt_program_t *programs, uint32_t count,
                                         uint32_t which, uint32_t kernel_us) {
    const bh_rt_program_t *own = &programs[which];
    if (own->budget_us == 0U || own->deadline_us > own->period_us) return BH_RT_NEVER;
    const uint64_t alone = (uint64_t)own->budget_us + own->lock_us + kernel_us;
    uint64_t response = alone;
    /* It grows with each round, by a microsecond or more, or is the result */
    while (response <= own->deadline_us) {
        uint64_t next = alone;
        for (uint32_t i = 0; i < count; ++i) {
            const bh_rt_program_t *other = &programs[i];
            if (i == which || other->priority < own->priority) continue;
            if (other->period_us == 0U) return BH_RT_NEVER;
            /* Subtracting is quicker than a division on small CPUs, and there are few steps */
            uint64_t time = response + other->late_us;
            for (;;) {
                next += other->budget_us;
                if (next > own->deadline_us) return BH_RT_NEVER;
                if (time <= other->period_us || other->budget_us == 0U) break;
                time -= other->period_us;
            }
        }
        if (next == response) return (uint32_t)response;
        response = next;
    }
    return BH_RT_NEVER;
}

static inline bool bh_rt_all_in_time(const bh_rt_program_t *programs, uint32_t count,
                                     uint32_t kernel_us) {
    for (uint32_t i = 0; i < count; ++i)
        if (bh_rt_response_us(programs, count, i, kernel_us) == BH_RT_NEVER) return false;
    return true;
}

#endif
