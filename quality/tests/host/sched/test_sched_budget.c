#include "sched_host_cpus.h"

/* Time budgets on CPU 0, whose tick is 1 ms */
#define MS BH_KTIME_NS_PER_MS

static bh_process_t g_first; /* stands for the first program, which nobody started */

static void begin(void) {
  reset();
  sched_tick_init(rq_of(0U));
  memset(&g_first, 0, sizeof(g_first));
}

static bh_thread_t *add_thread(bh_process_t *program, uint32_t priority) {
  bh_thread_t *t = thread_of(program);
  t->kernel_work = false;
  assert(sched_set_priority(t->thread_id, priority) == 0);
  assert(sched_set_affinity(t->thread_id, 1U) == 0); /* no other CPU helps */
  return t;
}

static kstatus_t give(const bh_process_t *launcher, bh_process_t *program, uint32_t budget_us,
                      uint32_t period_us) {
  uint8_t which = 0U;
  kstatus_t status = sched_budget_reserve(launcher, program->process_id, budget_us, period_us, &which);
  if (status != K_OK) return status;
  status = sched_budget_attach(program, g_cpu, which);
  if (status != K_OK) sched_budget_give_back(g_cpu, which);
  return status;
}

static uint32_t time_us(const bh_process_t *program) {
  sched_usage_t usage;
  process_usage(program, &usage);
  return (uint32_t)sched_usage_time_us(&usage);
}

/* The programs compute without a pause, and only the tick interrupts them */
static void compute_for(uint32_t ms) {
  for (uint32_t i = 0; i < ms; ++i) {
    g_now += MS;
    sched_on_timer_tick();
  }
}

static void test_runaway_program_rests(void) {
  begin();
  bh_process_t *runaway = process_create("runaway");
  bh_process_t *other = process_create("other");
  bh_thread_t *a = add_thread(runaway, 20U);
  bh_thread_t *b = add_thread(other, 10U);
  sched_reschedule();
  assert(sched_current_thread() == a);
  compute_for(50U);
  assert(sched_current_thread() == a && time_us(other) == 0U); /* as without this feature */

  assert(give(&g_first, runaway, 2000U, 10000U) == K_OK);
  const uint32_t before = time_us(runaway);
  compute_for(2U);
  assert(sched_current_thread() == b && a->state == THREAD_STATE_READY);
  compute_for(98U);
  assert(time_us(runaway) - before == 20000U && time_us(other) == 80000U);
}

/* Limits of time mean nothing on a clock whose rate nobody knows. Other programs run on. */
static void test_a_guessed_clock_gives_no_budgets(void) {
  begin();
  bh_process_t *program = process_create("budget");
  bh_process_t *other = process_create("other");
  (void)add_thread(program, 20U);
  bh_thread_t *b = add_thread(other, 22U);
  g_timer_caps.rate = HAL_TIMER_RATE_GUESSED;
  assert(give(&g_first, program, 2000U, 10000U) == K_ERR_UNSUPPORTED);
  sched_reschedule();
  compute_for(10U);
  assert(sched_current_thread() == b && time_us(other) == 10000U);
  g_timer_caps.rate = HAL_TIMER_RATE_MEASURED;
  assert(give(&g_first, program, 2000U, 10000U) == K_OK);
  g_timer_caps.rate = HAL_TIMER_RATE_STATED;
}

/* Several threads get no more time than one, and share what there is */
static void test_threads_share_the_budget(void) {
  begin();
  bh_process_t *program = process_create("threads");
  bh_process_t *other = process_create("other");
  bh_thread_t *t[3];
  for (uint32_t i = 0; i < 3U; ++i) t[i] = add_thread(program, 20U + i % 2U);
  bh_thread_t *b = add_thread(other, 10U);
  assert(give(&g_first, program, 3000U, 10000U) == K_OK);
  sched_reschedule();
  compute_for(100U);
  assert(time_us(program) == 30000U && time_us(other) == 70000U);

  /* Nobody of them runs in the rest, also not one that wakes up or gets another priority */
  while (sched_current_thread() != b) compute_for(1U);
  assert(rq_of(0U)->runnable_count == 0U);
  assert(sched_set_priority(t[0]->thread_id, 30U) == 0);
  sched_handle_ipi(HAL_IPI_RESCHEDULE);
  sched_reschedule();
  assert(sched_current_thread() == b && rq_of(0U)->runnable_count == 0U);
  /* And one may end */
  assert(sched_terminate_tid(t[1]->thread_id) == 0);
  compute_for(20U);
  assert(sched_find_thread_by_id(t[1]->thread_id) == NULL ||
         t[1]->state == THREAD_STATE_TERMINATED);
  sched_validate_rq(rq_of(0U));
}

/* It cannot hide by leaving the CPU before each tick */
static void test_time_between_ticks_counts(void) {
  begin();
  bh_process_t *program = process_create("hides");
  bh_process_t *other = process_create("other");
  bh_thread_t *a = add_thread(program, 20U);
  bh_thread_t *b = add_thread(other, 10U);
  assert(give(&g_first, program, 2000U, 10000U) == K_OK);
  sched_reschedule();
  for (uint32_t i = 0; i < 100U; ++i) {
    if (sched_current_thread() == a) {
      g_now += 900000U;
      sched_sleep(1U);
      assert(sched_current_thread() == b);
      g_now += 100000U;
    } else {
      g_now += MS;
    }
    sched_on_timer_tick();
  }
  const uint32_t used = time_us(program);
  assert(used <= 20900U && used >= 18000U); /* one turn may begin before the end of the budget */
}

/* What it ran for too long, in a system call, is missing in the next periods */
static void test_overrun_is_paid(void) {
  begin();
  bh_process_t *program = process_create("long call");
  bh_process_t *other = process_create("other");
  bh_thread_t *a = add_thread(program, 20U);
  (void)add_thread(other, 10U);
  assert(give(&g_first, program, 2000U, 10000U) == K_OK);
  sched_reschedule();
  assert(sched_current_thread() == a);
  a->home_core_id = 0U;
  assert(sched_begin_kernel_work() == K_OK);
  for (uint32_t i = 0; i < 5U; ++i) {
    g_now += MS;
    sched_note_irq_origin(true);
    sched_on_timer_tick();
    assert(sched_current_thread() == a); /* the kernel is not interrupted */
  }
  sched_end_kernel_work();
  sched_note_irq_origin(false);
  assert(sched_current_thread() != a);
  compute_for(95U);
  assert(time_us(program) == 20000U);
}

static void test_shares_never_exceed_the_cpu(void) {
  begin();
  bh_process_t *p[SCHED_BUDGETS + 1U];
  for (uint32_t i = 0; i <= SCHED_BUDGETS; ++i) {
    p[i] = process_create("p");
    p[i]->starter = p[i]->account; /* somebody started it */
    mem_account_get(p[i]->starter);
    (void)add_thread(p[i], i < 4U ? 10U : 5U);
  }
  const uint32_t third = 1000U;
  assert(give(&g_first, p[0], 0U, 3000U) == K_ERR_INVALID_ARG);
  assert(give(&g_first, p[0], 3001U, 3000U) == K_ERR_INVALID_ARG);
  assert(give(&g_first, p[0], 10U, 999U) == K_ERR_INVALID_ARG); /* shorter than a tick */
  assert(give(&g_first, p[0], 1U, SCHED_BUDGET_PERIOD_MAX_US + 1U) == K_ERR_INVALID_ARG);
  assert(give(p[1], p[0], 1U, 3000U) == K_ERR_DENIED); /* it has nothing to give */
  assert(give(&g_first, p[0], third, 3000U) == K_OK);
  assert(give(&g_first, p[0], third, 3000U) == K_ERR_BAD_STATE); /* and nothing is lost by that */
  assert(give(&g_first, p[1], 6000U, 10000U) == K_OK);
  assert(give(&g_first, p[2], third, 10000U) == K_ERR_NO_RESOURCES);
  assert(give(&g_first, p[2], 600U, 10000U) == K_OK); /* 99.3 % */

  /* A program gives from its own time only, and keeps some */
  assert(give(p[1], p[3], 7000U, 10000U) == K_ERR_NO_RESOURCES);
  assert(give(p[1], p[3], 6000U, 10000U) == K_ERR_NO_RESOURCES);
  assert(give(p[1], p[3], 4000U, 10000U) == K_OK);
  const uint32_t before[2] = {time_us(p[1]), time_us(p[3])};
  sched_reschedule();
  compute_for(300U);
  assert(time_us(p[1]) - before[0] == 60000U && time_us(p[3]) - before[1] == 120000U);

  /* Its end gives the time back to where it came from, also after the end of the giver */
  sched_budget_end_program(p[1]);
  sched_budget_end_program(p[3]);
  assert(give(&g_first, p[1], 6000U, 10000U) == K_OK);
  assert(give(&g_first, p[3], third, 10000U) == K_ERR_NO_RESOURCES);

  /* As many programs as there are budgets */
  sched_budget_end_program(p[0]);
  assert(give(&g_first, p[0], 1U, 10000U) == K_OK);
  for (uint32_t i = 3U; i < SCHED_BUDGETS; ++i) assert(give(&g_first, p[i], 1U, 10000U) == K_OK);
  assert(give(&g_first, p[SCHED_BUDGETS], 1U, 10000U) == K_ERR_NO_RESOURCES);
}

static void test_end_of_a_program_returns_its_time(void) {
  begin();
  for (uint32_t i = 0; i < 3U * SCHED_BUDGETS; ++i) {
    bh_process_t *program = process_create("short");
    bh_thread_t *t = add_thread(program, 20U);
    assert(give(&g_first, program, 1000U, 1000U) == K_OK); /* the whole CPU */
    sched_reschedule();
    assert(sched_current_thread() == t);
    assert(sched_terminate_tid(t->thread_id) == 0);
    sched_reschedule();
    sched_reschedule();
    assert(process_destroy(program) == K_OK);
  }
}

static void timer_interrupt(void) {
  sched_note_irq_origin(rq_of(g_cpu)->current_thread == rq_of(g_cpu)->idle_thread);
  sched_on_timer_tick();
}

/* A CPU on which all programs rest may sleep, but not longer than they do */
static void test_idle_cpu_wakes_for_the_next_period(void) {
  begin();
  bh_process_t *program = process_create("alone");
  bh_thread_t *a = add_thread(program, 20U);
  assert(give(&g_first, program, 2000U, 50000U) == K_OK);
  const uint64_t start = g_now;
  sched_reschedule();
  g_now += MS;
  timer_interrupt();
  g_now += MS;
  timer_interrupt();
  sched_rq_t *rq = rq_of(0U);
  assert(sched_current_thread() == rq->idle_thread);
  g_now += MS;
  timer_interrupt();
  sched_tick_prepare_idle();
  assert(rq->tick_stopped && g_timer_ns[0] == 47U * MS);
  g_now = start + 50U * MS;
  timer_interrupt();
  assert(sched_current_thread() == a && !rq->tick_stopped);

  /* Unused time is not saved */
  sched_sleep(500U);
  for (uint32_t i = 0; i < 500U; ++i) {
    g_now += MS;
    timer_interrupt();
  }
  const uint32_t before = time_us(program);
  for (uint32_t i = 0; i < 50U; ++i) {
    g_now += MS;
    timer_interrupt();
  }
  assert(time_us(program) - before <= 4000U); /* two periods, begun in the middle */
}

/* The budget is for one CPU, and a move of a resting thread works */
static void test_resting_thread_moves(void) {
  if (CPUS < 2U) return;
  begin();
  bh_process_t *program = process_create("moves");
  bh_process_t *other = process_create("other");
  bh_thread_t *a = add_thread(program, 20U);
  (void)add_thread(other, 10U);
  assert(give(&g_first, program, 1000U, 1000000U) == K_OK);
  sched_reschedule();
  compute_for(3U);
  assert(sched_current_thread() != a && rq_of(0U)->runnable_count == 0U);
  assert(sched_set_affinity(a->thread_id, 1U << 1U) == 0);
  run_all(10U);
  assert_settled_on(a, 1U);
  assert(rq_of(1U)->current_thread == a);
}

static void read_counts(const bh_process_t *program, uint32_t missed, uint32_t used_up) {
  uint32_t is_missed = 0U;
  uint32_t is_used_up = 0U;
  assert(sched_budget_watch(program->process_id, 0U, &is_missed, &is_used_up) == K_OK);
  assert(is_missed == missed && is_used_up == used_up);
}

/* A program does its work, sleeps until the next period, and is late when it computes too long */
/* A CPU that never sleeps does not notice that ticks were lost. It must not sleep longer then. */
static void test_end_of_a_period_after_lost_ticks(void) {
  begin();
  bh_process_t *program = process_create("periodic");
  bh_process_t *other = process_create("other");
  bh_thread_t *a = add_thread(program, 20U);
  bh_thread_t *b = add_thread(other, 10U);
  sched_reschedule();
  assert(give(&g_first, program, 10000U, 10000U) == K_OK); /* so that it never has to rest */
  const uint64_t start = g_now;
  for (uint32_t period = 1U; period < 5U; ++period) {
    assert(sched_current_thread() == a);
    g_now += 50U * MS; /* without a tick */
    compute_for(1U);
    if (sched_end_period() == K_ERR_TIMEOUT) (void)sched_end_period();
    assert(sched_current_thread() == b);
    const uint64_t slept = g_now;
    while (sched_current_thread() == b) compute_for(1U);
    assert(g_now - slept == 9U * MS && (g_now - start) % (10U * MS) == 0U);
  }
}

static void test_end_of_a_period(void) {
  begin();
  bh_process_t *program = process_create("periodic");
  bh_process_t *other = process_create("other");
  bh_thread_t *a = add_thread(program, 20U);
  bh_thread_t *b = add_thread(other, 10U);
  sched_reschedule();
  assert(sched_current_thread() == a && sched_end_period() == K_ERR_BAD_STATE);
  uint32_t n = 0U;
  assert(sched_budget_watch(program->process_id, 0U, &n, &n) == K_ERR_NOT_FOUND);
  assert(give(&g_first, program, 8000U, 10000U) == K_OK);
  const uint64_t start = g_now;
  assert(sched_budget_watch(program->process_id, 77U, &n, &n) == K_OK);
  g_notifications = 0U;

  /* A program that never says so has no deadlines */
  compute_for(25U);
  read_counts(program, 0U, 2U);
  assert(g_notifications == 2U && g_notified == 77U);
  g_notifications = 0U;

  assert(sched_current_thread() == a);
  for (uint32_t period = 3U; period < 8U; ++period) {
    /* The host cannot switch stacks, so the call returns at once, and the thread sleeps */
    (void)sched_end_period();
    assert(sched_current_thread() == b && a->state == THREAD_STATE_SLEEPING);
    while (sched_current_thread() == b) compute_for(1U);
    assert(sched_current_thread() == a && g_now == start + period * 10U * MS);
    compute_for(3U);
  }
  read_counts(program, 0U, 2U);
  assert(g_notifications == 0U);

  /* It works until 2 ms after the deadline, and does what the new period brought at once */
  compute_for(9U); /* rests for the last 2 of the first 10 */
  read_counts(program, 1U, 3U);
  assert(sched_current_thread() == a && g_notifications == 2U);
  assert(sched_end_period() == K_ERR_TIMEOUT && sched_current_thread() == a);
  compute_for(1U);
  (void)sched_end_period();
  assert(sched_current_thread() == b);
  compute_for(10U);
  read_counts(program, 1U, 3U);

  /* Several periods that it never ends */
  assert(sched_current_thread() == a);
  compute_for(30U);
  read_counts(program, 4U, 6U);
  assert(sched_end_period() == K_ERR_TIMEOUT); /* once, and not for each of them */
  (void)sched_end_period();
  assert(a->state == THREAD_STATE_SLEEPING);

  /* Nobody is told about the next program with this budget */
  sched_budget_end_program(program);
  g_notifications = 0U;
  assert(give(&g_first, other, 1000U, 10000U) == K_OK);
  assert(sched_budget_watch(program->process_id, 0U, &n, &n) == K_ERR_NOT_FOUND);
  compute_for(30U);
  assert(g_notifications == 0U);
}

/* A deadline counts also when the program waits for something and the CPU sleeps */
static void test_deadline_on_an_idle_cpu(void) {
  begin();
  bh_process_t *program = process_create("waits");
  bh_thread_t *a = add_thread(program, 20U);
  assert(give(&g_first, program, 2000U, 50000U) == K_OK);
  uint32_t n = 0U;
  assert(sched_budget_watch(program->process_id, 5U, &n, &n) == K_OK);
  const uint64_t start = g_now;
  sched_reschedule();
  (void)sched_end_period();
  while (sched_current_thread() != a) {
    g_now += MS;
    timer_interrupt();
  }
  assert(g_now == start + 50U * MS);
  sched_block();
  g_notifications = 0U;
  for (uint32_t i = 0; i < 3U; ++i) {
    g_now += MS;
    timer_interrupt();
  }
  sched_tick_prepare_idle();
  assert(rq_of(0U)->tick_stopped && g_timer_ns[0] == 47U * MS);
  g_now = start + 100U * MS;
  timer_interrupt();
  read_counts(program, 1U, 0U);
  assert(g_notifications == 1U && g_notified == 5U);
}

int main(void) {
  test_runaway_program_rests();
  test_a_guessed_clock_gives_no_budgets();
  test_threads_share_the_budget();
  test_time_between_ticks_counts();
  test_overrun_is_paid();
  test_shares_never_exceed_the_cpu();
  test_end_of_a_program_returns_its_time();
  test_idle_cpu_wakes_for_the_next_period();
  test_resting_thread_moves();
  test_end_of_a_period();
  test_end_of_a_period_after_lost_ticks();
  test_deadline_on_an_idle_cpu();
  printf("sched budget: ok\n");
  return 0;
}
