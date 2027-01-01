#include "sched_lock_calls.h"

/* Time that a CPU keeps for threads that have a lock for which a more urgent one waits: 1 ms in
 * every 10 ms on CPU 0, 2 ms on CPU 1, and none on CPU 2. The tick is 1 ms. */
#define PERIOD_US 10000U

static bh_process_t g_first; /* stands for the first program, which nobody started */
static bh_process_t *g_other;
static bh_thread_t *g_rival; /* a real-time thread of the other program, which computes all the time */

static kstatus_t give_every(bh_process_t *program, uint32_t cpu, uint32_t budget_us, uint32_t period_us) {
  uint8_t which = 0U;
  g_cpu = cpu;
  kstatus_t status = sched_budget_reserve(&g_first, program->process_id, budget_us, period_us, &which);
  if (status == K_OK) status = sched_budget_attach(program, cpu, which);
  g_cpu = 0U;
  return status;
}

static kstatus_t give(bh_process_t *program, uint32_t cpu, uint32_t budget_us) {
  return give_every(program, cpu, budget_us, PERIOD_US);
}

static uint32_t time_us(const bh_thread_t *thread) {
  return (uint32_t)sched_usage_time_us(&thread->usage);
}

static void move_to(bh_thread_t *thread, uint32_t cpu) {
  g_cpu = thread->owner_cpu;
  assert(sched_set_affinity(thread->thread_id, 1U << cpu) == 0);
  for (uint32_t i = 0; i < 20U && thread->owner_cpu != cpu; ++i) run_all(1U);
  assert(thread->owner_cpu == cpu);
  g_cpu = 0U;
}

/* The program with the lock has 3 ms on CPU 0, where its urgent thread is, and own_us on the CPU
 * of the holder. The other program has other_us there. */
static bh_thread_t *g_holder, *g_urgent;
static void set_up(uint32_t cpu, uint32_t base, uint32_t own_us, uint32_t other_us) {
  begin();
  for (g_cpu = 0U; g_cpu < CPUS; ++g_cpu) sched_tick_init(rq_of(g_cpu));
  g_cpu = 0U;
  memset(&g_first, 0, sizeof(g_first));
  assert(give(g_program, 0U, 3000U) == K_OK);
  if (own_us != 0U) assert(give(g_program, cpu, own_us) == K_OK);
  g_other = process_create("other");
  if (cpu != 0U) assert(give(g_other, 0U, 1000U) == K_OK); /* its home */
  assert(give(g_other, cpu, other_us) == K_OK);

  g_holder = add_thread(4U);
  g_urgent = add_thread(20U);
  g_rival = thread_of(g_other);
  g_rival->kernel_work = false;
  assert(sched_set_affinity(g_rival->thread_id, 1U) == 0);
  if (cpu != 0U) {
    move_to(g_holder, cpu);
    move_to(g_rival, cpu);
  }
  g_cpu = cpu;
  assert(sched_set_priority(g_holder->thread_id, base) == 0);
  assert(sched_set_priority(g_rival->thread_id, 10U) == 0);
  g_cpu = 0U;
  g_locks[0] = number_of(g_holder);
}

typedef struct { uint32_t holder_us, rival_us, longest_pause_ms; } times_t;
static times_t watch(uint32_t ms) {
  const uint32_t holder = time_us(g_holder), rival = time_us(g_rival);
  uint32_t last = holder, pause = 0U;
  times_t times = {0};
  for (uint32_t i = 0; i < ms; ++i) {
    compute_for(1U);
    pause = time_us(g_holder) == last ? pause + 1U : 0U;
    if (pause > times.longest_pause_ms) times.longest_pause_ms = pause;
    last = time_us(g_holder);
  }
  times.holder_us = time_us(g_holder) - holder;
  times.rival_us = time_us(g_rival) - rival;
  return times;
}

/* As soon as the budget of the thread lets it */
static void comes_to_wait(bh_thread_t *thread, uint32_t *lock) {
  for (uint32_t i = 0; i < 20U; ++i) {
    g_cpu = thread->owner_cpu;
    if (!sched_budget_rests(thread)) break;
    compute_for(1U);
  }
  wait_for(thread, lock);
  g_cpu = 0U;
}

static bool about(uint32_t us, uint32_t expected_ms) {
  return us + 2000U >= expected_ms * 1000U && us <= expected_ms * 1000U + 2000U;
}

/* Programs cannot get this time */
static void test_no_program_gets_it(void) {
  static const uint32_t most[CPUS] = {9000U, 8000U, 10000U};
  begin();
  memset(&g_first, 0, sizeof(g_first));
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
    if (most[cpu] < PERIOD_US) assert(give(g_program, cpu, most[cpu] + 1U) == K_ERR_NO_RESOURCES);
    assert(give(g_program, cpu, most[cpu]) == K_OK);
  }
}

/* The holder has no budget on its CPU. It goes on in every period, and takes nothing from others. */
static void test_holder_without_budget(void) {
  set_up(1U, 4U, 0U, 8000U);
  bh_thread_t *busy = add_thread(7U); /* background work, more important than the holder */
  move_to(busy, 1U);
  compute_for(20U);
  times_t times = watch(100U);
  assert(times.holder_us == 0U && about(times.rival_us, 80U));

  comes_to_wait(g_urgent, &g_locks[0]);
  compute_for(20U);
  times = watch(100U);
  assert(about(times.holder_us, 20U) && about(times.rival_us, 80U));
  assert(times.longest_pause_ms <= 9U);

  /* And when it frees the lock, all is as before */
  assert(unlock(g_holder, &g_locks[0]) == K_OK && g_holder->priority == 4U);
  g_cpu = 0U;
  compute_for(12U);
  assert(g_urgent->wait_kind == THREAD_WAIT_NONE && g_urgent->wait_status == K_OK);
  times = watch(100U);
  assert(times.holder_us == 0U && about(times.rival_us, 80U));
}

/* The same where only one CPU is in use for all: the waiting thread is on the holder's CPU, so
 * their budget comes first and then the time for locks. */
static void test_same_cpu(void) {
  set_up(0U, 4U, 0U, 6000U);
  comes_to_wait(g_urgent, &g_locks[0]);
  g_cpu = 0U;
  compute_for(20U);
  const times_t times = watch(100U);
  assert(about(times.holder_us, 40U) && about(times.rival_us, 60U));
}

/* A CPU that keeps nothing lends no priority to those without a budget, and others keep theirs */
static void test_cpu_without_lock_time(void) {
  set_up(2U, 4U, 0U, 10000U);
  compute_for(20U);
  comes_to_wait(g_urgent, &g_locks[0]);
  compute_for(20U);
  assert(g_holder->priority == 4U && g_holder->lock_raise == 20U);
  times_t times = watch(100U);
  assert(times.holder_us == 0U && about(times.rival_us, 100U));

  /* Also when it computes at that moment, and there is no time that could be used up */
  set_up(2U, 4U, 0U, 2000U);
  end_thread(g_rival);
  assert(rq_of(2U)->current_thread == g_holder);
  comes_to_wait(g_urgent, &g_locks[0]);
  compute_for(1U);
  assert(rq_of(2U)->current_thread == g_holder);
  assert(g_holder->lock_raise == 20U && g_holder->priority == 4U);

  /* With a budget it has the priority, within the budget */
  set_up(2U, 4U, 2000U, 8000U);
  compute_for(20U);
  comes_to_wait(g_urgent, &g_locks[0]);
  compute_for(20U);
  assert(g_holder->priority == 20U);
  times = watch(100U);
  assert(about(times.holder_us, 20U) && about(times.rival_us, 80U));
}

/* The holder has used up its budget and would rest with the lock */
static void test_holder_that_rests(void) {
  set_up(1U, 12U, 1000U, 7000U);
  compute_for(20U);
  times_t times = watch(100U);
  assert(about(times.holder_us, 10U) && about(times.rival_us, 70U));
  uint32_t before = time_us(g_holder);
  for (uint32_t i = 0; time_us(g_holder) == before && i < 20U; ++i) compute_for(1U);
  compute_for(1U);
  assert(sched_budget_rests(g_holder) || g_holder->state == THREAD_STATE_READY);
  before = time_us(g_holder);
  compute_for(1U);
  assert(time_us(g_holder) == before); /* its 1 ms is over */

  comes_to_wait(g_urgent, &g_locks[0]);
  compute_for(3U);
  assert(time_us(g_holder) > before); /* not only in its next period */
  compute_for(20U);
  times = watch(100U);
  assert(about(times.holder_us, 30U) && about(times.rival_us, 70U));

  g_cpu = 0U; /* the one that waits ends */
  end_thread(g_urgent);
  compute_for(20U);
  assert(g_holder->priority == 12U);
  times = watch(100U);
  assert(about(times.holder_us, 10U) && about(times.rival_us, 70U));
}

/* The budget of its program comes once in 40 ms, the time for locks in every 10 ms */
static void test_budget_with_a_long_period(void) {
  set_up(1U, 4U, 0U, 1000U);
  assert(give_every(g_program, 1U, 4000U, 40000U) == K_OK);
  g_cpu = 1U;
  assert(sched_set_priority(g_holder->thread_id, 12U) == 0);
  comes_to_wait(g_urgent, &g_locks[0]);
  compute_for(20U);
  const times_t times = watch(400U);
  assert(about(times.holder_us, 40U + 80U) && times.longest_pause_ms <= 9U);

  /* If the CPU has nothing to do meanwhile, it wakes up for it */
  end_thread(g_rival);
  uint32_t idle = 0U;
  for (uint32_t i = 0; i < 80U; ++i) {
    compute_for(1U);
    g_cpu = 1U;
    if (rq_of(1U)->current_thread != g_holder) {
      assert(sched_budget_next_tick(rq_of(1U)) <= sched_tick_now(rq_of(1U)) + 10U);
      idle++;
    }
    g_cpu = 0U;
  }
  assert(idle > 40U);
}

/* A CPU on which no program has a budget */
static void test_no_budgets_at_all(void) {
  set_up(1U, 4U, 0U, 1000U);
  end_thread(g_rival);
  g_cpu = 1U;
  sched_budget_end_program(g_other);
  g_cpu = 0U;
  bh_thread_t *busy = add_thread(7U);
  move_to(busy, 1U);
  comes_to_wait(g_urgent, &g_locks[0]);
  compute_for(20U);
  const uint32_t before = time_us(g_holder);
  compute_for(100U);
  assert(about(time_us(g_holder) - before, 20U));
}

/* Others of the same program use up its budget. The holder gets time without them, and only what
 * is kept, also if a second one of the program has a lock. */
static void test_others_of_the_program(void) {
  set_up(1U, 9U, 1000U, 7000U);
  bh_thread_t *spins = add_thread(4U), *second = add_thread(4U);
  bh_thread_t *second_urgent = add_thread(14U), *third_urgent = add_thread(14U);
  move_to(spins, 1U);
  move_to(second, 1U);
  g_cpu = 1U;
  assert(sched_set_priority(spins->thread_id, 15U) == 0);
  assert(sched_set_priority(second->thread_id, 9U) == 0);
  g_cpu = 0U;
  end_thread(g_urgent);
  comes_to_wait(second_urgent, &g_locks[0]);
  compute_for(20U);
  times_t times = watch(100U);
  assert(about(times.holder_us, 20U) && about(times.rival_us, 70U));
  g_locks[1] = number_of(second);
  comes_to_wait(third_urgent, &g_locks[1]);
  compute_for(20U);
  const uint32_t before = time_us(second), spun = time_us(spins);
  times = watch(100U);
  assert(about(times.holder_us + time_us(second) - before, 20U) && about(times.rival_us, 70U));
  assert(about(time_us(spins) - spun, 10U));
}

/* Who has a budget left does not use the time of all */
static void test_own_budget_first(void) {
  set_up(1U, 9U, 3000U, 5000U);
  compute_for(9U);
  for (uint32_t i = 0; i < 20U; ++i) { /* until a period starts */
    g_cpu = 1U;
    const bool rested = sched_budget_rests(g_holder);
    compute_for(1U);
    g_cpu = 1U;
    if (rested && !sched_budget_rests(g_holder)) break;
  }
  g_cpu = 0U;
  comes_to_wait(g_urgent, &g_locks[0]);
  const uint32_t before = time_us(g_holder);
  for (uint32_t i = 0; time_us(g_holder) - before < 2000U && i < 5U; ++i) compute_for(1U);
  assert(unlock(g_holder, &g_locks[0]) == K_OK && g_holder->priority == 9U);
  g_cpu = 0U;

  bh_process_t *next_program = process_create("next");
  assert(give(next_program, 0U, 2000U) == K_OK);
  g_program = next_program;
  bh_thread_t *next = add_thread(4U), *next_urgent = add_thread(20U);
  move_to(next, 1U);
  g_locks[1] = number_of(next);
  wait_for(next_urgent, &g_locks[1]);
  g_cpu = 0U;
  compute_for(3U);
  assert(time_us(next) >= 2000U);
}

/* Another CPU has other budgets and other time for locks */
static void test_holder_that_moves(void) {
  set_up(2U, 4U, 0U, 7000U);
  assert(give(g_other, 1U, 7000U) == K_OK);
  comes_to_wait(g_urgent, &g_locks[0]);
  compute_for(2U);
  assert(g_holder->priority == 4U && g_holder->lock_raise == 20U);
  move_to(g_rival, 1U);
  move_to(g_holder, 1U);
  compute_for(1U); /* it arrives */
  assert(g_holder->priority == 20U);
  move_to(g_holder, 2U);
  compute_for(1U);
  assert(g_holder->priority == 4U && g_holder->lock_raise == 20U);
  move_to(g_holder, 1U);
  compute_for(20U); /* perhaps the time was used up when it came */
  const times_t times = watch(100U);
  assert(times.holder_us >= 18000U && about(times.rival_us, 70U));
}

/* All that have locks share the time, also those of different programs */
static void test_two_programs(void) {
  set_up(1U, 4U, 0U, 7000U);
  bh_process_t *first_program = g_program, *second_program = process_create("second");
  assert(give(second_program, 0U, 1000U) == K_OK);
  bh_thread_t *first = g_holder, *first_urgent = g_urgent;
  g_program = second_program;
  bh_thread_t *second = add_thread(4U), *second_urgent = add_thread(20U);
  move_to(second, 1U);
  bh_thread_t *busy = add_thread(7U);
  move_to(busy, 1U);
  g_locks[1] = number_of(second);
  comes_to_wait(second_urgent, &g_locks[1]);
  g_program = first_program;
  comes_to_wait(first_urgent, &g_locks[0]);
  compute_for(20U);
  const uint32_t before = time_us(first) + time_us(second);
  const times_t times = watch(100U);
  assert(about(time_us(first) + time_us(second) - before, 20U));
  assert(about(times.rival_us, 70U));

  g_program = second_program; /* one ends with its lock */
  end_thread(second);
  g_program = first_program;
  compute_for(20U);
  assert(about(watch(100U).holder_us, 20U));
}

/* Locks within locks: the priority goes along the chain, and leaves with each lock */
static void test_nested(void) {
  set_up(1U, 4U, 0U, 8000U);
  bh_thread_t *middle = add_thread(5U);
  move_to(middle, 1U);
  g_locks[1] = number_of(middle);
  comes_to_wait(middle, &g_locks[0]); /* waits for the holder */
  comes_to_wait(g_urgent, &g_locks[1]);
  compute_for(20U);
  assert(g_holder->lock_raise == 20U);
  times_t times = watch(100U);
  assert(about(times.rival_us, 80U) && times.holder_us >= 18000U);
  assert(unlock(g_holder, &g_locks[0]) == K_OK && g_holder->priority == 4U);
  compute_for(20U);
  assert(middle->lock_raise == 20U && middle->wait_kind == THREAD_WAIT_NONE);
  uint32_t before = time_us(middle);
  times = watch(100U);
  assert(about(times.rival_us, 80U) && time_us(middle) - before >= 18000U);
  assert(unlock(middle, &g_locks[1]) == K_OK && middle->priority == 5U);
  compute_for(20U);
  assert(g_urgent->wait_kind == THREAD_WAIT_NONE && g_urgent->wait_status == K_OK);
}

/* The timer ends this time too: no step more than 2 ms in every 10 ms */
static void test_ends_between_ticks(void) {
  set_up(1U, 4U, 0U, 7900U);
  move_to(add_thread(7U), 1U); /* more important than the holder without the lock */
  comes_to_wait(g_urgent, &g_locks[0]);
  compute_for(20U);
  g_cpu = 1U;
  sched_reschedule();
  run_with_timer(g_now + 30U * BH_KTIME_NS_PER_MS, false);
  uint32_t holder = time_us(g_holder), rival = time_us(g_rival);
  run_with_timer(g_now + 1000U * (uint64_t)BH_KTIME_NS_PER_MS, false);
  sched_charge_time(rq_of(1U));
  holder = time_us(g_holder) - holder;
  rival = time_us(g_rival) - rival;
  assert(holder == 200000U && rival == 790000U);
  assert(g_events <= 103U * 5U);
  g_cpu = 0U;
}

int main(void) {
  test_no_program_gets_it();
  test_holder_without_budget();
  test_same_cpu();
  test_ends_between_ticks();
  test_cpu_without_lock_time();
  test_holder_that_rests();
  test_budget_with_a_long_period();
  test_no_budgets_at_all();
  test_others_of_the_program();
  test_own_budget_first();
  test_holder_that_moves();
  test_two_programs();
  test_nested();
  puts("scheduler lock time: OK");
  return 0;
}
