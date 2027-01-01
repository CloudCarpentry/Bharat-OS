#include "sched_host_cpus.h"

/* Budgets that end between two ticks, on CPU 0, whose tick is 1 ms. A step of the clock is 1 ns. */
#define US 1000U
#define MS BH_KTIME_NS_PER_MS

static bh_process_t g_first; /* stands for the first program, which nobody started */

static void begin(void) {
  reset();
  sched_tick_init(rq_of(0U));
  memset(&g_first, 0, sizeof(g_first));
  memset(g_tick_at, 0, sizeof(g_tick_at));
  memset(g_event_at, 0, sizeof(g_event_at));
  g_events = 0U;
}

static bh_thread_t *add_program(const char *name, uint32_t priority) {
  bh_thread_t *t = thread_of(process_create(name));
  t->kernel_work = false;
  assert(sched_set_priority(t->thread_id, priority) == 0);
  assert(sched_set_affinity(t->thread_id, 1U) == 0); /* no other CPU helps */
  return t;
}

static void give(bh_thread_t *t, uint32_t budget_us, uint32_t period_us) {
  uint8_t which = 0U;
  assert(sched_budget_reserve(&g_first, t->process->process_id, budget_us, period_us, &which) == K_OK);
  assert(sched_budget_attach(t->process, g_cpu, which) == K_OK);
}

static uint64_t time_of(const bh_thread_t *t) {
  hal_irq_state_t irq_state = hal_irq_save_disable();
  sched_charge_time(rq_of(g_cpu));
  hal_irq_restore(irq_state);
  return t->usage.time_ms * (uint64_t)MS + t->usage.time_rest;
}

static void test_ends_to_the_step(void) {
  begin();
  bh_thread_t *a = add_program("a", 20U);
  bh_thread_t *b = add_program("b", 10U);
  const uint64_t start = g_now;
  give(a, 1300U, 7700U);
  sched_reschedule();
  for (uint32_t period = 0U; period < 100U; ++period) {
    const uint64_t from = start + period * 7700U * (uint64_t)US;
    run_with_timer(from + 1300U * US - 1U, false);
    assert(sched_current_thread() == a);
    run_with_timer(from + 1300U * US, false);
    assert(sched_current_thread() == b);
    run_with_timer(from + 7700U * US - 1U, false);
    assert(sched_current_thread() == b);
    run_with_timer(from + 7700U * US, false);
    assert(sched_current_thread() == a);
  }
  assert(time_of(a) == 130U * MS);
  assert(g_events <= 200U); /* an end and a start in each period */
}

/* Programs that compute and sleep at random. None has more than its budget in any of its periods. */
static void test_no_period_is_too_long(void) {
  static const uint32_t budget_us[] = {333U, 1250U, 1777U, 90U}, period_us[] = {2500U, 5000U, 9100U, 1000U};
  for (uint32_t seed = 1U; seed <= 20U; ++seed) {
    begin();
    srand(seed);
    bh_thread_t *t[4], *rest = add_program("rest", 5U);
    uint64_t next[4], before[4] = {0}, longest = 0U;
    for (uint32_t i = 0U; i < 4U; ++i) {
      t[i] = add_program("p", 10U + i);
      next[i] = g_now + period_us[i] * (uint64_t)US;
      give(t[i], budget_us[i], period_us[i]);
    }
    sched_reschedule();
    const uint64_t end = g_now + 300U * MS;
    while (g_now < end) {
      uint64_t until = g_now + 1U + (uint64_t)rand() % (700U * US);
      for (uint32_t i = 0U; i < 4U; ++i) if (next[i] < until) until = next[i];
      run_with_timer(until, false);
      for (uint32_t i = 0U; i < 4U; ++i) {
        if (g_now != next[i]) continue;
        const uint64_t used = time_of(t[i]) - before[i];
        assert(used <= budget_us[i] * (uint64_t)US);
        if (used > longest) longest = used;
        before[i] += used;
        next[i] += period_us[i] * (uint64_t)US;
      }
      if (rand() % 4 == 0 && sched_current_thread() != rest) sched_sleep(1U + (uint64_t)rand() % 3U);
    }
    assert(longest == 1777U * US); /* and somebody had all of it */
    assert(g_events < 300U * 8U);
  }
}

/* The kernel is not interrupted. What came meanwhile is served as soon as the thread leaves it. */
static void test_events_in_the_kernel_wait(void) {
  begin();
  bh_thread_t *a = add_program("a", 20U);
  bh_thread_t *b = add_program("b", 10U);
  give(a, 1300U, 7700U);
  const uint64_t start = g_now;
  sched_reschedule();
  a->home_core_id = b->home_core_id = 0U;
  assert(sched_begin_kernel_work() == K_OK);
  run_with_timer(start + 1500U * US, true);
  assert(sched_current_thread() == a && rq_of(0U)->timer_event && g_events == 1U);
  sched_end_kernel_work();
  assert(sched_current_thread() == b && !rq_of(0U)->timer_event);

  /* A period starts while a program without a budget is in the kernel */
  run_with_timer(start + 7600U * US, false);
  assert(sched_begin_kernel_work() == K_OK);
  run_with_timer(start + 7710U * US, true);
  assert(sched_current_thread() == b && g_events == 2U);
  sched_end_kernel_work();
  assert(sched_current_thread() == a);
  run_with_timer(start + 7710U * US + 1100U * US, false); /* the 200 us too much are paid now */
  assert(sched_current_thread() == b);

  /* The thread gives up the CPU in the kernel instead */
  run_with_timer(start + 15300U * US, false);
  assert(sched_begin_kernel_work() == K_OK);
  run_with_timer(start + 15450U * US, true);
  assert(rq_of(0U)->timer_event);
  sched_sleep(1U);
  assert(sched_current_thread() == a && !rq_of(0U)->timer_event);
}

/* A tick in the kernel sets the next tick. The end of the budget must survive that. */
static void test_tick_in_the_kernel_keeps_the_end(void) {
  begin();
  bh_thread_t *a = add_program("a", 20U);
  bh_thread_t *b = add_program("b", 10U);
  give(a, 1300U, 7700U);
  const uint64_t start = g_now;
  sched_reschedule();
  a->home_core_id = 0U;
  assert(sched_begin_kernel_work() == K_OK);
  run_with_timer(start + 1100U * US, true);
  assert(rq_of(0U)->deferred_ticks == 1U && g_event_at[0] == start + 1300U * US);
  sched_end_kernel_work();
  assert(sched_current_thread() == a);
  run_with_timer(start + 1300U * US, false);
  assert(sched_current_thread() == b);
}

/* A countdown may interrupt too early, and an interrupt may be lost */
static void test_bad_timers(void) {
  begin();
  bh_thread_t *a = add_program("a", 20U);
  bh_thread_t *b = add_program("b", 10U);
  give(a, 1300U, 7700U);
  const uint64_t start = g_now;
  sched_reschedule();
  for (uint32_t i = 1U; i <= 20U; ++i) {
    run_with_timer(start + i * 50U * US, false);
    sched_on_timer_event();
    assert(sched_current_thread() == a);
  }
  run_with_timer(start + 1250U * US, false);
  assert(g_event_at[0] == start + 1300U * US);
  g_event_at[0] = 0U;
  run_with_timer(start + 2000U * US - 1U, false);
  assert(sched_current_thread() == a);
  run_with_timer(start + 2000U * US, false); /* then the tick finds it */
  assert(sched_current_thread() == b);
}

/* A CPU without other work stops its tick, and wakes at the start of the period */
static void test_idle_cpu_wakes_in_time(void) {
  begin();
  bh_thread_t *a = add_program("a", 20U);
  give(a, 1300U, 50300U);
  const uint64_t start = g_now;
  sched_reschedule();
  for (uint32_t period = 0U; period < 5U; ++period) {
    const uint64_t from = start + period * 50300U * (uint64_t)US;
    run_with_timer(from + 10U * MS, false);
    assert(rq_of(0U)->tick_stopped && g_timer_due[0] == from + 50300U * US);
    run_with_timer(from + 50300U * US, false);
    assert(sched_current_thread() == a && !rq_of(0U)->tick_stopped);
  }
  assert(time_of(a) == 5U * 1300U * US);

  /* Nothing wakes it for a program that does not want to run */
  sched_sleep(500U);
  const uint32_t before = g_events;
  run_with_timer(g_now + 450U * MS, false);
  assert(g_events - before <= 1U);
}

/* Equal priorities take turns at ticks. An interrupt for another budget ends no turn. */
static void test_events_end_no_turn(void) {
  begin();
  bh_thread_t *a = add_program("a", 20U);
  (void)add_program("b", 20U);
  bh_thread_t *c = add_program("c", 5U);
  give(c, 100U, 1700U);
  const uint64_t start = g_now;
  sched_reschedule();
  assert(sched_current_thread() == a);
  run_with_timer(start + 1900U * US, false);
  assert(g_events == 1U && sched_current_thread() == a);
}

int main(void) {
  test_ends_to_the_step();
  test_no_period_is_too_long();
  test_events_in_the_kernel_wait();
  test_tick_in_the_kernel_keeps_the_end();
  test_bad_timers();
  test_idle_cpu_wakes_in_time();
  test_events_end_no_turn();
  printf("sched budget timer: ok\n");
  return 0;
}
