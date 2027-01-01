#include <stdio.h>
#include <assert.h>
#include "time/ktime.h"
#include "hal/hal_timer.h"
#include <bharat/cpu_local.h>

// Mock HAL state
static uint64_t mock_timer_counter = 0;
static uint64_t mock_timer_freq = 1000000000; // 1 GHz
static uint64_t mock_programmed_oneshot = 0;

uint64_t hal_timer_read_counter(void) {
    return mock_timer_counter;
}

uint64_t hal_timer_read_freq(void) {
    return mock_timer_freq;
}

bool hal_timer_is_per_cpu(void) {
    return true;
}

static uint64_t mock_deadline;
static uint32_t mock_deadlines_set, mock_ticks;
void hal_timer_set_deadline(uint64_t when) {
    mock_deadline = when;
    mock_deadlines_set++;
}

static int mock_start_status;
int hal_timer_event_start(void) {
    return mock_start_status;
}

void arch_cpu_local_set(cpu_local_t *cl) { (void)cl; }

// Ignore panic in tests
void kernel_panic(const char *msg) {
    (void)msg;
}

static void test_monotonicity(void) {
    mock_timer_counter = 1000;
    bh_ktime_t t1 = bh_ktime_now();
    mock_timer_counter = 2000;
    bh_ktime_t t2 = bh_ktime_now();
    assert(t2 > t1);
    printf("test_monotonicity passed\n");
}

static void test_zero_duration(void) {
    mock_timer_counter = 5000;
    bh_ktime_t now = bh_ktime_now();
    bh_kdeadline_t deadline = bh_deadline_after_ns(0);
    assert(deadline == now);
    assert(bh_deadline_expired(deadline));
    printf("test_zero_duration passed\n");
}

static void test_normal_deadline(void) {
    mock_timer_counter = 10000; // 10 us at 1 GHz
    bh_kdeadline_t deadline = bh_deadline_after_ns(5000); // + 5 us
    assert(!bh_deadline_expired(deadline));

    mock_timer_counter = 14999;
    assert(!bh_deadline_expired(deadline));

    mock_timer_counter = 15000;
    assert(bh_deadline_expired(deadline));
    printf("test_normal_deadline passed\n");
}

static void test_overflow_saturation(void) {
    mock_timer_counter = 1000; // Time is small
    bh_kdeadline_t deadline = bh_deadline_after_ns(UINT64_MAX); // Should saturate to infinity
    assert(deadline == BH_KDEADLINE_INFINITE);
    assert(!bh_deadline_expired(deadline));

    // Simulate current time near MAX
    mock_timer_freq = 1000000000;
    mock_timer_counter = UINT64_MAX - 1000;
    bh_kdeadline_t deadline2 = bh_deadline_after_ns(2000);
    assert(deadline2 == BH_KDEADLINE_INFINITE);
    assert(!bh_deadline_expired(deadline2));

    // Reset mock
    mock_timer_freq = 1000000000;
    printf("test_overflow_saturation passed\n");
}

static void test_remaining_time(void) {
    mock_timer_counter = 10000;
    bh_kdeadline_t deadline = bh_deadline_after_ns(5000); // Absolute deadline = 15000

    mock_timer_counter = 12000;
    uint64_t remaining = bh_deadline_remaining_ns(deadline);
    assert(remaining == 3000);

    mock_timer_counter = 16000; // Expired
    remaining = bh_deadline_remaining_ns(deadline);
    assert(remaining == 0);
    printf("test_remaining_time passed\n");
}

static void test_counter_conversion(void) {
    mock_timer_freq = 24000000; // 24 MHz
    mock_timer_counter = 48000000; // 2 seconds
    bh_ktime_t t1 = bh_ktime_now();
    assert(t1 == 2000000000ULL);

    mock_timer_counter = 48000012; // 2 seconds + 12 ticks
    bh_ktime_t t2 = bh_ktime_now();
    assert(t2 == 2000000500ULL); // 12 ticks at 24MHz is 500ns
    printf("test_counter_conversion passed\n");
}

static uint32_t mock_cpu_id;
uint32_t hal_cpu_get_id(void) { return mock_cpu_id; }

/* Global time follows the clock. No CPU has to take timer interrupts for it. */
static void test_global_ticks_follow_the_clock(void) {
    mock_timer_freq = 24000000;
    mock_timer_counter = 48000000; /* 2 seconds */
    assert(hal_timer_monotonic_ticks() == 2000U);
    for (mock_cpu_id = 0U; mock_cpu_id < 2U; ++mock_cpu_id) {
        hal_timer_tick();
        assert(hal_timer_monotonic_ticks() == 2000U);
    }
    mock_timer_counter += 24000;
    assert(hal_timer_monotonic_ticks() == 2001U);
    mock_timer_freq = 1000000000;
    mock_timer_counter = 0;
    mock_cpu_id = 0U;
}

/* However late each tick is served, the next one is due at a whole number of ticks. */
static void test_ticks_stay_on_schedule(void) {
    static const uint64_t late[] = {0U, 1U, 400U, 999U, 1000U, 1001U, 3400U, 0U, 12U, 1ULL << 40};
    mock_timer_freq = 1000000;
    mock_timer_counter = 5000;
    mock_ticks = 0;
    hal_timer_isr(); /* before anybody asked for ticks */
    assert(mock_deadline == UINT64_MAX && mock_ticks == 0U);
    assert(hal_timer_tick_start(0) != 0 && hal_timer_tick_start(1000001) != 0);
    mock_start_status = -1;
    assert(hal_timer_tick_start(1000) == -1 && mock_deadline == UINT64_MAX);
    mock_start_status = 0;
    assert(hal_timer_tick_start(1000) == 0 && mock_deadline == 6000);
    for (uint32_t i = 0U; i < sizeof(late) / sizeof(late[0]); ++i) {
        const uint64_t due = mock_deadline;
        mock_timer_counter = due + late[i];
        const uint32_t before = mock_ticks;
        hal_timer_isr();
        assert(mock_ticks == before + 1U && mock_deadline % 1000U == 0U);
        assert(mock_deadline > mock_timer_counter && mock_deadline - mock_timer_counter <= 1000U);
    }
}

/* A countdown that ends too early is no tick */
static void test_early_interrupt_sets_the_time_again(void) {
    const uint64_t due = mock_timer_counter + 100000U;
    const uint32_t before = mock_ticks;
    hal_timer_set_next_tick(due);
    mock_timer_counter = due - 1U;
    mock_deadline = 0U;
    hal_timer_isr();
    assert(mock_ticks == before && mock_deadline == due);
    mock_timer_counter = due;
    hal_timer_isr();
    assert(mock_ticks == before + 1U && mock_deadline == due + 1000U);
}

/* Each CPU has its own next tick */
static void test_cpus_do_not_share_a_deadline(void) {
    const uint64_t now = mock_timer_counter;
    mock_cpu_id = 1U;
    hal_timer_set_next_tick(now + 5000U);
    mock_cpu_id = 0U;
    hal_timer_set_next_tick(now + 100U);
    mock_timer_counter = now + 100U;
    hal_timer_isr();
    assert(mock_deadline == now + 1100U);
    mock_cpu_id = 1U;
    hal_timer_isr();
    assert(mock_deadline == now + 5000U);
    mock_cpu_id = 0U;
}

/* Against the exact quotient, at the rates of real counters and up to the largest time */
static void test_conversion_rounds_up_and_saturates(void) {
    static const uint64_t rates[] = {1, 32768, 10000000, 19200000, 24000000, 25000000, 54000000,
                                     62500000, 1000000000, 2494140625, 5000000000};
    static const uint64_t times[] = {0, 1, 15, 16, 17, 999, 1000, 999999, 1000000, 2000000, 4000000,
                                     10000000, 999999999, 1000000000, 1000000001, 86400000000000,
                                     UINT32_MAX, INT64_MAX, UINT64_MAX - 1, UINT64_MAX};
    uint64_t steps = 7;
    assert(!hal_timer_ns_to_ticks_ceil(1, 0, &steps) && steps == 7);
    for (size_t r = 0; r < sizeof(rates) / sizeof(rates[0]); ++r) {
        for (size_t t = 0; t < sizeof(times) / sizeof(times[0]); ++t) {
            unsigned __int128 exact =
                ((unsigned __int128)times[t] * rates[r] + 999999999U) / 1000000000U;
            assert(hal_timer_ns_to_ticks_ceil(times[t], rates[r], &steps));
            assert(steps == (exact > UINT64_MAX ? UINT64_MAX : (uint64_t)exact));
        }
    }
}

static void test_a_port_that_says_nothing_has_guessed(void) {
    assert(hal_timer_get_capabilities()->rate == HAL_TIMER_RATE_GUESSED);
}

/* An event comes before the next tick, and does not move it */
static uint32_t mock_events;
static uint64_t mock_next_event; /* what the scheduler sets when one comes */
void sched_on_timer_event(void) {
    mock_events++;
    if (mock_next_event != 0U) hal_timer_set_event(mock_next_event);
}

static void test_events_between_ticks(void) {
    const uint64_t now = mock_timer_counter, due = now + 800U;
    const uint32_t ticks = mock_ticks;
    hal_timer_set_next_tick(due);
    mock_events = 0U;
    mock_next_event = now + 300U;
    hal_timer_set_event(now + 200U);
    assert(mock_deadline == now + 200U);
    mock_timer_counter = now + 201U;
    hal_timer_isr();
    assert(mock_events == 1U && mock_deadline == now + 300U);
    mock_next_event = 0U;
    mock_timer_counter = now + 300U;
    hal_timer_isr();
    assert(mock_events == 2U && mock_ticks == ticks && mock_deadline == due);
    hal_timer_set_event(due); /* the tick looks at it */
    hal_timer_set_event(UINT64_MAX);
    assert(mock_deadline == due);
    mock_timer_counter = due;
    hal_timer_isr();
    assert(mock_events == 2U && mock_ticks == ticks + 1U && mock_deadline == due + 1000U);
}

int main() {
    test_conversion_rounds_up_and_saturates();
    test_a_port_that_says_nothing_has_guessed();
    test_global_ticks_follow_the_clock();
    test_monotonicity();
    test_zero_duration();
    test_normal_deadline();
    test_overflow_saturation();
    test_remaining_time();
    test_counter_conversion();
    test_ticks_stay_on_schedule();
    test_early_interrupt_sets_the_time_again();
    test_cpus_do_not_share_a_deadline();
    test_events_between_ticks();
    printf("All ktime tests passed.\n");
    return 0;
}
void sched_on_timer_tick(void) { mock_ticks++; }
void hal_timer_arch_get_caps(hal_timer_caps_t *caps) {
    caps->has_counter = true;
    caps->has_monotonic_ns = true;
    caps->has_precise_oneshot = true;
    caps->has_native_absolute_deadline = false;
    caps->is_per_cpu = true;
}
