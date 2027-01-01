#include "sched_host_cpus.h"

/* Sleeps and waits that end between two ticks. The tick is 1 ms, and a step of the clock 1 ns. */
#define US 1000U
#define MS BH_KTIME_NS_PER_MS

static void begin(void) {
  reset();
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
    g_cpu = cpu;
    sched_tick_init(rq_of(cpu));
  }
  g_cpu = 0U;
  memset(g_tick_at, 0, sizeof(g_tick_at));
  memset(g_event_at, 0, sizeof(g_event_at));
  g_events = 0U;
}

static bh_thread_t *add_thread(uint32_t priority) {
  bh_thread_t *t = program_thread();
  t->kernel_work = false;
  assert(sched_set_priority(t->thread_id, priority) == 0);
  assert(sched_set_affinity(t->thread_id, 1U) == 0); /* no other CPU helps */
  return t;
}

/* A sleep of some ticks ends at a tick as always, and one until a time at that time */
static void test_ends_at_its_time(void) {
  begin();
  bh_thread_t *a = add_thread(20U);
  bh_thread_t *b = add_thread(10U);
  sched_reschedule();
  const uint64_t start = g_now;
  for (uint32_t i = 1U; i < 200U; ++i) {
    const uint64_t until = start + i * 2370U * (uint64_t)US + i;
    assert(sched_current_thread() == a);
    if (i % 2U == 0U) {
      sched_sleep_until(until);
    } else {
      assert(sched_time_at_ns(until) == until);
      thread_wait_begin(THREAD_WAIT_WORD, 64U, UINT32_MAX);
      (void)sched_time_now(rq_of(0U));
      a->wait_asleep = true; /* as in thread_wait_finish_until(), which the host cannot leave */
      sched_sleep_until(until);
    }
    assert(sched_current_thread() == b);
    run_with_timer(until - 1U, false);
    assert(sched_current_thread() == b && a->state == THREAD_STATE_SLEEPING);
    run_with_timer(until, false);
    assert(sched_current_thread() == a);
    if (i % 2U != 0U) assert(thread_wait_finish_until(until) == K_ERR_TIMEOUT);
  }
  assert(g_events <= 200U);

  run_with_timer(start + 500U * MS + 300U * US, false);
  sched_sleep(1U); /* up to the next tick, which is the public meaning */
  run_with_timer(start + 501U * MS - 1U, false);
  assert(sched_current_thread() == b);
  run_with_timer(start + 501U * MS, false);
  assert(sched_current_thread() == a);
  sched_sleep_until(g_now); /* a time that is over */
  run_with_timer(g_now, false);
  assert(sched_current_thread() == a);
  sched_sleep_until(THREAD_WAIT_FOREVER);
  run_with_timer(g_now + 100U * MS, false);
  assert(sched_current_thread() == b);
  assert(sched_wake_tid(a->thread_id) == 0);
}

/* Who wakes up does not end the turn of an equal or better thread */
static void test_only_a_better_one_interrupts(void) {
  begin();
  bh_thread_t *a = add_thread(20U);
  bh_thread_t *b = add_thread(20U);
  sched_reschedule();
  const uint64_t start = g_now;
  sched_sleep_until(start + 2500U * US);
  assert(sched_current_thread() == b);
  run_with_timer(start + 2900U * US, false);
  assert(sched_current_thread() == b && a->state == THREAD_STATE_READY);
  run_with_timer(start + 30U * MS, false); /* until its turn is over */
  assert(a->usage.time_ms > 0U);
}

/* In the kernel it is served when the thread leaves it */
static void test_waits_for_the_kernel(void) {
  begin();
  bh_thread_t *a = add_thread(20U);
  bh_thread_t *b = add_thread(10U);
  sched_reschedule();
  const uint64_t start = g_now;
  sched_sleep_until(start + 1500U * US);
  assert(sched_current_thread() == b);
  b->home_core_id = 0U;
  assert(sched_begin_kernel_work() == K_OK);
  run_with_timer(start + 1700U * US, true); /* also a tick, which takes the place of the event */
  assert(sched_current_thread() == b && rq_of(0U)->timer_event);
  sched_end_kernel_work();
  assert(sched_current_thread() == a && !rq_of(0U)->timer_event);
}

/* Not all at once, but without a tick in between. The best comes first in each part. */
static void test_many_at_the_same_time(void) {
  begin();
  bh_thread_t *t[40];
  bh_thread_t *rest = add_thread(5U);
  const uint64_t until = g_now + 2300U * US;
  for (uint32_t i = 0; i < 40U; ++i) {
    t[i] = add_thread(10U);
    sched_reschedule();
    assert(sched_current_thread() == t[i]);
    sched_sleep_until(until);
  }
  assert(sched_current_thread() == rest);
  run_with_timer(until - 1U, false);
  const uint32_t before = g_events;
  assert(rq_of(0U)->runnable_count == 0U);
  run_with_timer(until, false);
  assert(g_events - before == 3U); /* 16, 16 and 8 */
  for (uint32_t i = 0; i < 40U; ++i) assert(t[i]->state != THREAD_STATE_SLEEPING);
}

/* A wake-up by somebody else takes the time away, and the same thread can wait again */
static void test_woken_before(void) {
  begin();
  bh_thread_t *a = add_thread(20U);
  (void)add_thread(10U);
  sched_reschedule();
  const uint64_t start = g_now;
  sched_sleep_until(start + 2500U * US);
  run_with_timer(start + 1200U * US, false);
  assert(sched_wake_tid(a->thread_id) == 0);
  sched_reschedule();
  assert(sched_current_thread() == a);
  sched_sleep_until(start + 7700U * US);
  run_with_timer(start + 7700U * US - 1U, false);
  assert(a->state == THREAD_STATE_SLEEPING);
  run_with_timer(start + 7700U * US, false);
  assert(sched_current_thread() == a);
}

/* An idle CPU without a tick sleeps until the time, and its ticks stay on schedule */
static void test_idle_cpu(void) {
  begin();
  bh_thread_t *a = add_thread(20U);
  sched_reschedule();
  const uint64_t start = g_now;
  const uint64_t until = start + 40U * MS + 123U * US;
  sched_sleep_until(until);
  run_with_timer(until - 1U, false);
  assert(rq_of(0U)->tick_stopped && g_timer_due[0] == until);
  run_with_timer(until, false);
  assert(sched_current_thread() == a && !rq_of(0U)->tick_stopped);
  assert(sched_get_ticks() == rq_of(0U)->total_ticks && g_tick_at[0] == start + 41U * MS);
}

/* If the interrupt is lost, the next tick does its work */
static void test_lost_interrupt(void) {
  begin();
  bh_thread_t *a = add_thread(20U);
  (void)add_thread(10U);
  sched_reschedule();
  const uint64_t start = g_now;
  sched_sleep_until(start + 300U * US);
  assert(g_event_at[0] == start + 300U * US);
  g_event_at[0] = 0U;
  run_with_timer(start + MS, false);
  assert(sched_current_thread() == a);
}

/* Long work in the kernel with interrupts off: the tick that it kept waiting is counted when the work
 * ends. The interrupt still comes, and must not count it again. */
static void test_late_tick_counts_once(void) {
  begin();
  bh_thread_t *a = add_thread(20U);
  bh_thread_t *b = add_thread(10U);
  sched_reschedule();
  const sched_rq_t *rq = rq_of(0U);
  const uint64_t start = g_now, ticks = rq->total_ticks;
  for (uint32_t i = 0; i < 20U; ++i) {
    const uint64_t from = start + i * 4U * MS;
    run_with_timer(from + 1100U * US, true); /* the tick at 1 ms waits for the kernel */
    assert(rq->deferred_ticks == 1U);
    g_now = from + 2050U * US; /* the one at 2 ms for the CPU */
    sched_reschedule();
    assert(rq->total_ticks == ticks + i * 4U + 2U);
    sched_on_timer_tick();
    g_tick_at[0] = from + 3U * MS;
    assert(rq->total_ticks == ticks + i * 4U + 2U && rq->tick_time == from + 2U * MS);

    assert(sched_current_thread() == a);
    sched_sleep_until(from + 2900U * US);
    run_with_timer(from + 2900U * US - 1U, false);
    assert(sched_current_thread() == b); /* not too early */
    run_with_timer(from + 2900U * US, false);
    assert(sched_current_thread() == a);
    run_with_timer(from + 4U * MS, false);
  }
}

/* Random times, against what each thread asked for */
static void test_random_times(void) {
  for (uint32_t seed = 1U; seed <= 10U; ++seed) {
    begin();
    srand(seed);
    bh_thread_t *t[20];
    uint64_t until[20] = {0};
    bh_thread_t *rest = add_thread(5U);
    for (uint32_t i = 0; i < 20U; ++i) t[i] = add_thread(10U + i % 5U);
    sched_reschedule();
    for (uint32_t step = 0; step < 3000U; ++step) {
      bh_thread_t *now = sched_current_thread();
      uint64_t first = UINT64_MAX;
      for (uint32_t i = 0; i < 20U; ++i) {
        if (t[i] != now) continue;
        until[i] = g_now + 1U + (uint64_t)rand() % (5U * MS);
        sched_sleep_until(until[i]);
      }
      if (sched_current_thread() != rest) continue;
      for (uint32_t i = 0; i < 20U; ++i) if (until[i] < first) first = until[i];
      run_with_timer(first - 1U, false);
      assert(sched_current_thread() == rest); /* nobody came too early */
      run_with_timer(first, false);
      for (uint32_t i = 0; i < 20U; ++i)
        assert((t[i]->state == THREAD_STATE_SLEEPING) == (until[i] > g_now));
    }
  }
}

int main(void) {
  test_ends_at_its_time();
  test_only_a_better_one_interrupts();
  test_waits_for_the_kernel();
  test_many_at_the_same_time();
  test_woken_before();
  test_idle_cpu();
  test_lost_interrupt();
  test_late_tick_counts_once();
  test_random_times();
  printf("sched exact waits: ok\n");
  return 0;
}
