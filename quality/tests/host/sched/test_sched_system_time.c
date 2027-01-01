#include "sched_host_cpus.h"

/* Time that a CPU keeps for the system: 2 ms in every 10 ms on CPU 0, none on CPU 1, and 1 ms on
 * the others. The tick is 1 ms. */
#define MS BH_KTIME_NS_PER_MS
#define PERIOD_US 10000U

static bh_process_t g_first; /* stands for the first program, which nobody started */

static void begin(void) {
  reset();
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
    g_cpu = cpu;
    sched_tick_init(rq_of(cpu));
  }
  g_cpu = 0U;
  memset(&g_first, 0, sizeof(g_first));
}

static bh_thread_t *add_thread(bh_process_t *program, uint32_t priority) {
  bh_thread_t *t = thread_of(program);
  t->kernel_work = false;
  assert(sched_set_priority(t->thread_id, priority) == 0);
  assert(sched_set_affinity(t->thread_id, 1U) == 0);
  return t;
}

static kstatus_t give(const bh_process_t *launcher, bh_process_t *program, uint32_t budget_us) {
  uint8_t which = 0U;
  kstatus_t status = sched_budget_reserve(launcher, program->process_id, budget_us, PERIOD_US, &which);
  if (status == K_OK) status = sched_budget_attach(program, g_cpu, which);
  return status;
}

static uint32_t time_us(const bh_process_t *program) {
  sched_usage_t usage;
  process_usage(program, &usage);
  return (uint32_t)sched_usage_time_us(&usage);
}

static void compute_for(uint32_t ms) {
  for (uint32_t i = 0; i < ms; ++i) {
    g_now += MS;
    sched_on_timer_tick();
  }
}

/* Nobody gets it, also not in parts, on the way through others, or after the end of a program */
static void test_no_program_gets_it(void) {
  begin();
  bh_process_t *p[3];
  for (uint32_t i = 0; i < 3U; ++i) {
    p[i] = process_create("p");
    (void)add_thread(p[i], 10U);
  }
  assert(give(&g_first, p[0], PERIOD_US) == K_ERR_NO_RESOURCES);
  assert(give(&g_first, p[0], 8001U) == K_ERR_NO_RESOURCES);
  for (uint32_t round = 0; round < 3U * SCHED_BUDGETS; ++round) {
    assert(give(&g_first, p[0], 6000U) == K_OK);
    assert(give(&g_first, p[1], 2001U) == K_ERR_NO_RESOURCES);
    assert(give(p[0], p[1], 6000U) == K_ERR_NO_RESOURCES);
    assert(give(p[0], p[1], 3000U) == K_OK);
    assert(give(&g_first, p[2], 2000U) == K_OK); /* now all is given */
    sched_budget_end_program(p[round % 3U]); /* also the giver before the one it gave to */
    sched_budget_end_program(p[(round + 1U) % 3U]);
    sched_budget_end_program(p[(round + 2U) % 3U]);
    assert(give(&g_first, p[2], 8001U) == K_ERR_NO_RESOURCES);
  }
  assert(give(&g_first, p[0], 8000U) == K_OK);
}

/* Each CPU keeps what the product says */
static void test_each_cpu_has_its_own(void) {
  static const uint32_t most[CPUS] = {8000U, 10000U, 9000U};
  begin();
  for (g_cpu = 0U; g_cpu < CPUS; ++g_cpu) {
    uint8_t which = 0U;
    assert(sched_budget_reserve(&g_first, 1U, most[g_cpu] + 1U, PERIOD_US, &which) ==
           (most[g_cpu] == PERIOD_US ? K_ERR_INVALID_ARG : K_ERR_NO_RESOURCES));
    assert(sched_budget_reserve(&g_first, 1U, most[g_cpu], PERIOD_US, &which) == K_OK);
    sched_budget_give_back(g_cpu, which); /* the second step failed */
    assert(sched_budget_reserve(&g_first, 1U, most[g_cpu], PERIOD_US, &which) == K_OK);
  }
  g_cpu = 0U;
}

/* A service that never stops takes its part from the real-time program, and no more */
static void test_overload_of_the_system(void) {
  begin();
  bh_process_t *service = process_create("service");
  bh_process_t *program = process_create("program");
  bh_thread_t *s = add_thread(service, 24U);
  bh_thread_t *a = add_thread(program, 10U);
  assert(give(&g_first, program, 8000U) == K_OK);
  sched_reschedule();
  assert(sched_current_thread() == s);
  compute_for(2U);
  assert(sched_current_thread() == a && s->state == THREAD_STATE_READY);
  compute_for(98U);
  assert(time_us(service) == 20000U && time_us(program) == 80000U);
  sched_system_time_t sum;
  sched_system_time(0U, &sum);
  assert(sum.used_up == 10U && sum.steps == 20U * MS);

  /* What the program leaves, the service may use */
  compute_for(2U);
  assert(sched_current_thread() == a);
  sched_sleep(48U);
  assert(sched_current_thread() == s);
  compute_for(47U);
  assert(time_us(service) == 69000U);
  /* And that is no debt: the service comes first again in each period */
  compute_for(1U);
  const uint32_t before = time_us(service);
  compute_for(100U);
  assert(time_us(service) - before >= 18000U && time_us(service) - before <= 20000U);
  const uint32_t used_up = sum.used_up;
  sched_system_time(0U, &sum);
  assert(sum.used_up - used_up == 15U); /* once in each */
  sched_validate_rq(rq_of(0U));
}

/* The other way round: programs that never stop cannot keep the system from its part, whatever
 * they were given */
static void test_overload_of_the_programs(void) {
  begin();
  bh_process_t *service = process_create("service");
  bh_process_t *p[2] = {process_create("a"), process_create("b")};
  bh_thread_t *s = add_thread(service, 24U);
  (void)add_thread(p[0], 23U);
  (void)add_thread(p[1], 8U);
  assert(give(&g_first, p[0], 5000U) == K_OK && give(&g_first, p[1], 3000U) == K_OK);
  /* It is behind all the time, because it already used more than its part */
  sched_reschedule();
  assert(sched_current_thread() == s);
  compute_for(200U);
  assert(time_us(service) == 40000U && time_us(p[0]) == 100000U && time_us(p[1]) == 60000U);
}

/* Work that arrives within the period runs before the programs, until the time is used up */
static void test_short_work_comes_first(void) {
  begin();
  bh_process_t *service = process_create("service");
  bh_process_t *program = process_create("program");
  bh_thread_t *s = add_thread(service, 24U);
  bh_thread_t *a = add_thread(program, 10U);
  assert(give(&g_first, program, 8000U) == K_OK);
  sched_reschedule();
  for (uint32_t i = 0; i < 20U; ++i) {
    assert(sched_current_thread() == s);
    compute_for(1U);
    assert(sched_current_thread() == s); /* 1 of 2 ms */
    sched_sleep(9U);
    assert(sched_current_thread() == a);
    compute_for(9U);
  }
  sched_system_time_t sum;
  sched_system_time(0U, &sum);
  assert(sum.used_up == 0U && time_us(program) == 160000U); /* its whole budget */
}

/* A program without a budget gets no such right, and the kernel's own threads wait for nobody */
static void test_only_budgets_come_before_the_system(void) {
  begin();
  bh_process_t *service = process_create("service");
  bh_process_t *without = process_create("without");
  bh_process_t *program = process_create("program");
  bh_thread_t *s = add_thread(service, 24U);
  bh_thread_t *w = add_thread(without, 10U);
  bh_thread_t *a = add_thread(program, 9U);
  assert(sched_set_affinity(a->thread_id, 1U) == 0);
  sched_reschedule();
  compute_for(50U);
  assert(sched_current_thread() == s && time_us(without) == 0U); /* no budget, no such time */
  assert(give(&g_first, program, 1000U) == K_OK);
  assert(sched_terminate_tid(w->thread_id) == 0);
  compute_for(100U);
  assert(time_us(program) == 10000U);

  s->first_user_entry_valid = 0U; /* now it is one of the kernel */
  compute_for(1U);
  const uint32_t before = time_us(program);
  compute_for(100U);
  assert(time_us(program) == before);
}

/* Without time to keep, the CPU works as before */
static void test_a_cpu_that_keeps_nothing(void) {
  begin();
  bh_process_t *service = process_create("service");
  bh_process_t *program = process_create("program");
  bh_thread_t *s = thread_of(service);
  bh_thread_t *a = thread_of(program);
  s->kernel_work = a->kernel_work = false;
  assert(sched_set_priority(s->thread_id, 24U) == 0 && sched_set_priority(a->thread_id, 10U) == 0);
  assert(sched_set_affinity(s->thread_id, 2U) == 0 && sched_set_affinity(a->thread_id, 2U) == 0);
  run_all(10U);
  g_cpu = 1U;
  assert(give(&g_first, program, PERIOD_US) == K_OK);
  sched_reschedule();
  const uint32_t before = time_us(program);
  compute_for(50U);
  assert(sched_current_thread() == s && time_us(program) == before);
}

/* A service that is in the kernel at every tick is no exception */
static void test_a_flood_of_system_calls(void) {
  begin();
  bh_process_t *service = process_create("service");
  bh_process_t *program = process_create("program");
  bh_thread_t *s = add_thread(service, 24U);
  bh_thread_t *a = add_thread(program, 10U);
  s->home_core_id = 0U;
  assert(give(&g_first, program, 8000U) == K_OK);
  sched_reschedule();
  for (uint32_t i = 0; i < 100U; ++i) {
    if (sched_current_thread() == s) {
      assert(sched_begin_kernel_work() == K_OK);
      g_now += MS;
      sched_note_irq_origin(true);
      sched_on_timer_tick();
      assert(sched_current_thread() == s); /* the kernel is not interrupted */
      sched_end_kernel_work();
      sched_note_irq_origin(false);
    } else {
      compute_for(1U);
    }
  }
  assert(time_us(program) >= 78000U && time_us(service) >= 20000U && a != s);
}

/* The time of the system ends, and begins again, also between two ticks */
static void test_ends_between_ticks(void) {
  begin();
  bh_thread_t *s = add_thread(process_create("service"), 24U);
  bh_process_t *program = process_create("program");
  bh_thread_t *a = add_thread(program, 10U);
  sched_reschedule();
  run_with_timer(g_now + MS / 2U, false); /* so that no period starts at a tick */
  const uint64_t start = g_now;
  assert(give(&g_first, program, 8000U) == K_OK);
  for (uint32_t i = 0; i < 20U; ++i) {
    const uint64_t from = start + i * 10U * MS;
    /* The first time it is charged from its last tick on */
    run_with_timer(from + (i == 0U ? 3U * MS / 2U : 2U * MS) - 1U, false);
    assert(sched_current_thread() == s);
    run_with_timer(from + 2U * MS, false);
    assert(sched_current_thread() == a);
    run_with_timer(from + 10U * MS - 1U, false);
    assert(i == 0U || sched_current_thread() == a);
    run_with_timer(from + 10U * MS, false);
    assert(sched_current_thread() == s);
  }
}

int main(void) {
  test_no_program_gets_it();
  test_each_cpu_has_its_own();
  test_overload_of_the_system();
  test_overload_of_the_programs();
  test_short_work_comes_first();
  test_only_budgets_come_before_the_system();
  test_a_cpu_that_keeps_nothing();
  test_a_flood_of_system_calls();
  test_ends_between_ticks();
  return 0;
}
