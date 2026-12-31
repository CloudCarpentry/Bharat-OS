#include <bharat/rt_response.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static void test_known_sets(void) {
    /* A common example from textbooks: 3, 6 and 20 */
    const bh_rt_program_t set[] = {{30U, 3U, 7U, 7U, 0U, 0U}, {20U, 3U, 12U, 12U, 0U, 0U},
                                   {10U, 5U, 20U, 20U, 0U, 0U}};
    assert(bh_rt_response_us(set, 3U, 0U, 0U) == 3U);
    assert(bh_rt_response_us(set, 3U, 1U, 0U) == 6U);
    assert(bh_rt_response_us(set, 3U, 2U, 0U) == 20U);
    assert(bh_rt_all_in_time(set, 3U, 0U));
    assert(!bh_rt_all_in_time(set, 3U, 1U)); /* no time left for the kernel */
    /* The order of the table does not matter */
    const bh_rt_program_t turned[] = {set[2], set[0], set[1]};
    assert(bh_rt_response_us(turned, 3U, 0U, 0U) == 20U);
}

static void test_limits(void) {
    bh_rt_program_t set[] = {{11U, 6000U, 10000U, 10000U, 0U, 0U}, {10U, 3000U, 10000U, 10000U, 0U, 0U}};
    assert(bh_rt_response_us(set, 2U, 1U, 1000U) == 10000U);
    assert(bh_rt_response_us(set, 2U, 1U, 1001U) == BH_RT_NEVER);
    set[1].lock_us = 700U; /* a wait for a lock takes from the same time */
    assert(bh_rt_response_us(set, 2U, 1U, 300U) == 10000U);
    assert(bh_rt_response_us(set, 2U, 1U, 301U) == BH_RT_NEVER);
    assert(bh_rt_response_us(set, 2U, 0U, 300U) == 6300U); /* and concerns nobody else */
    set[1].lock_us = 0U;
    set[0].late_us = 4000U; /* the end of one budget and the next one can come together */
    assert(bh_rt_response_us(set, 2U, 1U, 0U) == BH_RT_NEVER);
    set[0].late_us = 0U;
    set[0].priority = 10U; /* the same priority: each can wait for the other */
    assert(bh_rt_response_us(set, 2U, 0U, 0U) == 9000U && bh_rt_response_us(set, 2U, 1U, 0U) == 9000U);
    set[1].deadline_us = 8999U;
    assert(!bh_rt_all_in_time(set, 2U, 0U));
    set[1].deadline_us = 10001U; /* after the next period has begun */
    assert(bh_rt_response_us(set, 2U, 1U, 0U) == BH_RT_NEVER);
    set[1].deadline_us = 10000U;
    set[1].budget_us = 0U;
    assert(bh_rt_response_us(set, 2U, 1U, 0U) == BH_RT_NEVER);
    set[1].budget_us = 1U;
    set[0].period_us = 0U;
    assert(bh_rt_response_us(set, 2U, 1U, 0U) == BH_RT_NEVER);
    const bh_rt_program_t huge[] = {{2U, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX},
                                    {1U, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX}};
    assert(bh_rt_response_us(huge, 2U, 1U, UINT32_MAX) == BH_RT_NEVER);
}

/* Runs the programs by priority, all beginning together, and no result may be shorter than what
 * happens then. Without late starts it is exactly that. */
static void test_against_a_simulation(void) {
    uint32_t in_time = 0U;
    srand(7);
    for (uint32_t round = 0; round < 3000U; ++round) {
        bh_rt_program_t set[4];
        const uint32_t count = 1U + (uint32_t)rand() % 4U;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t period = 5U + (uint32_t)rand() % 60U;
            set[i] = (bh_rt_program_t){.priority = 30U - i, .period_us = period,
                .budget_us = 1U + (uint32_t)rand() % (period / 2U), .deadline_us = period};
        }
        const uint32_t last = count - 1U;
        uint32_t left[4];
        for (uint32_t i = 0; i < count; ++i) left[i] = 0U;
        uint32_t done = BH_RT_NEVER;
        for (uint32_t now = 0; now < set[last].period_us && done == BH_RT_NEVER; ++now) {
            for (uint32_t i = 0; i < count; ++i)
                if (now % set[i].period_us == 0U) left[i] += set[i].budget_us;
            for (uint32_t i = 0; i < count; ++i) {
                if (left[i] == 0U) continue;
                if (--left[i] == 0U && i == last) done = now + 1U;
                break;
            }
        }
        assert(bh_rt_response_us(set, count, last, 0U) == done);
        in_time += done != BH_RT_NEVER;
    }
    assert(in_time > 500U && in_time < 2900U); /* both results occurred often */
}

int main(void) {
    test_known_sets();
    test_limits();
    test_against_a_simulation();
    printf("rt response: ok\n");
    return 0;
}
