#include "sched_host_cpus.h"

/* Long kernel work lets more urgent threads run, and nobody else */

static bh_process_t *g_program;
static bh_thread_t *g_worker; /* is in the kernel for a long time */

static bh_thread_t *add_thread(uint32_t priority) {
  bh_thread_t *t = thread_of(g_program);
  assert(sched_set_priority(t->thread_id, priority) == 0);
  assert(sched_set_affinity(t->thread_id, 1U) == 0); /* no other CPU helps */
  return t;
}

static void begin(void) {
  reset();
  sched_tick_init(rq_of(0U));
  g_program = process_create("launcher");
  g_worker = add_thread(10U);
  sched_reschedule();
  assert(sched_current_thread() == g_worker && sched_begin_kernel_work() == K_OK);
}

static void tick_in_kernel(void) {
  g_now += BH_KTIME_NS_PER_MS;
  sched_note_irq_origin(true);
  sched_on_timer_tick();
}

static void test_only_urgent_threads(void) {
  begin();
  bh_thread_t *equal = add_thread(10U);
  const uint32_t begun = sched_begin_long_work();
  for (uint32_t i = 0; i < 30U; ++i) { /* longer than a time slice */
    tick_in_kernel();
    sched_pause_long_work();
    assert(sched_current_thread() == g_worker && rq_of(0U)->deferred_ticks == 0U);
  }
  bh_thread_t *urgent = add_thread(20U);
  sched_pause_long_work();
  assert(sched_current_thread() == urgent && g_worker->state == THREAD_STATE_READY);
  assert(g_worker->owner_cpu == 0U && g_worker->long_work);
  sched_sleep(5U);
  assert(sched_current_thread() == g_worker || sched_current_thread() == equal);
  if (sched_current_thread() == equal) sched_reschedule();
  assert(sched_current_thread() == g_worker);
  sched_end_long_work(begun);
  assert(!g_worker->long_work);
}

/* On some CPUs its timer interrupt comes only at the pause */
static void test_who_sleeps_wakes_up(void) {
  begin();
  bh_thread_t *urgent = add_thread(20U);
  sched_reschedule();
  assert(sched_current_thread() == urgent);
  sched_sleep(2U);
  assert(sched_current_thread() == g_worker);
  const uint32_t begun = sched_begin_long_work();
  tick_in_kernel();
  sched_pause_long_work();
  assert(sched_current_thread() == g_worker);
  tick_in_kernel();
  assert(sched_current_thread() == g_worker);
  sched_pause_long_work();
  assert(sched_current_thread() == urgent);
  (void)begun;
}

static void test_outside_nothing_happens(void) {
  begin();
  (void)add_thread(20U);
  sched_pause_long_work();
  assert(sched_current_thread() == g_worker);
  /* The same after such work, and in the scheduler, which cleans up for others */
  sched_end_long_work(sched_begin_long_work());
  sched_pause_long_work();
  assert(sched_current_thread() == g_worker && !g_worker->visiting);
}

static bool g_was_long_work;
static void look_at_worker(void) { g_was_long_work = g_worker->long_work; }

static void test_scheduler_is_no_part_of_it(void) {
  begin();
  (void)add_thread(20U);
  (void)sched_begin_long_work();
  g_was_long_work = true;
  g_after_switch = look_at_worker;
  sched_pause_long_work();
  assert(!g_was_long_work);
}

static void test_thread_ends_after_the_work(void) {
  begin();
  const uint32_t begun = sched_begin_long_work();
  const uint32_t part = sched_begin_long_work();
  assert(sched_terminate_tid(g_worker->thread_id) == K_OK);
  assert(g_worker->state == THREAD_STATE_RUNNING && g_worker->terminate_pending);
  sched_end_long_work(part);
  assert(g_worker->long_work);
  sched_end_long_work(begun);
  assert(!g_worker->long_work && g_worker->visiting); /* it holds something until its work ends */
  g_expect_halt = true;
  if (setjmp(g_halted) == 0) sched_end_kernel_work();
  assert(g_worker->state == THREAD_STATE_TERMINATED);
}

/* The monitor of the CPU finds the program that a thread removes, which only pauses */
static void look_after_ended_processes(void) {
  const uint32_t before = g_cleanups;
  g_in_cleanup = NULL;
  sched_finish_ended_processes();
  assert(g_cleanups == before);
}

static void test_one_thread_removes_a_program(void) {
  begin();
  bh_process_t *ended = process_create("ended");
  const uint64_t id = ended->process_id;
  g_cleanups = 0U;
  g_in_cleanup = look_after_ended_processes;
  assert(process_destroy(ended) == K_OK);
  assert(g_in_cleanup == NULL && g_cleanups == 2U && !process_is_here(ended, id));

  /* What fails is still repeated */
  ended = process_create("ended");
  g_cleanups = 0U;
  g_fail_in = 1U;
  assert(process_destroy(ended) == K_OK && process_is_here(ended, ended->process_id));
  sched_finish_ended_processes();
  assert(g_cleanups == 2U && !process_is_here(ended, ended->process_id));
}

#if SCHED_HAS_BUDGETS
/* A supervisor, which is above all real-time programs, starts or ends another program */
static bh_process_t g_first;     /* stands for the first program, which nobody started */
static bh_process_t *g_real_time; /* has a budget of 5 ms in 10 ms */
static bh_thread_t *g_periodic;

static void give_budget(bh_process_t *program) {
  uint8_t which = 0U;
  assert(sched_budget_reserve(&g_first, program->process_id, 5000U, 10000U, &which) == K_OK);
  assert(sched_budget_attach(program, 0U, which) == K_OK);
}

static bh_thread_t *add_program(uint32_t priority) {
  bh_thread_t *t = thread_of(process_create("other"));
  t->kernel_work = false;
  assert(sched_set_priority(t->thread_id, priority) == 0);
  assert(sched_set_affinity(t->thread_id, 1U) == 0);
  return t;
}

static void begin_supervisor(void) {
  begin();
  memset(&g_first, 0, sizeof(g_first));
  assert(sched_set_priority(g_worker->thread_id, 24U) == 0);
  g_periodic = add_program(20U);
  g_real_time = g_periodic->process;
}

static void tick_in_program(void) {
  g_now += BH_KTIME_NS_PER_MS;
  sched_note_irq_origin(false);
  sched_on_timer_tick();
}

/* The host cannot switch stacks, so all that happens in the pause happens in the switch */
static uint32_t g_ran;
static void pause_and(void (*meanwhile)(void)) {
  g_ran = 0U;
  g_after_switch = meanwhile;
  sched_pause_long_work();
}

static void runs_until_its_budget_is_used(void) {
  assert(sched_current_thread() == g_periodic && g_worker->paused);
  while (sched_current_thread() == g_periodic && g_ran < 50U) {
    tick_in_program();
    ++g_ran;
  }
  assert(sched_current_thread() == g_worker);
}

static void test_work_waits_for_a_budget(void) {
  begin_supervisor();
  const uint32_t begun = sched_begin_long_work();
  pause_and(NULL);
  assert(sched_current_thread() == g_worker); /* without a budget it might never stop */

  give_budget(g_real_time);
  pause_and(runs_until_its_budget_is_used);
  assert(g_ran == 5U && sched_current_thread() == g_worker);
  assert(!g_worker->paused && rq_of(0U)->paused_work == 0U);
  pause_and(NULL);
  assert(sched_current_thread() == g_worker); /* nobody has time left in this period */
  sched_end_long_work(begun);
}

static void test_only_long_work_waits(void) {
  begin_supervisor();
  give_budget(g_real_time);
  sched_pause_long_work();
  tick_in_kernel();
  sched_handle_ipi(HAL_IPI_RESCHEDULE);
  assert(sched_current_thread() == g_worker);
  sched_reschedule(); /* gives its turn up, but is in no such work, so it soon gets it back */
  assert(sched_current_thread() == g_periodic);
  tick_in_program();
  assert(sched_current_thread() == g_worker);

  /* The same when both wake up */
  bh_thread_t *other = add_program(10U);
  sched_sleep(3U);
  assert(sched_current_thread() == g_periodic);
  sched_sleep(3U);
  assert(sched_current_thread() == other);
  while (sched_current_thread() == other) tick_in_program();
  assert(sched_current_thread() == g_worker);
}

/* The program without a budget may run forever, so the supervisor has to be able to end it */
static void test_runaway_above_does_not_stop_the_work(void) {
  begin_supervisor();
  give_budget(g_real_time);
  (void)add_program(22U);
  (void)sched_begin_long_work();
  pause_and(NULL);
  assert(sched_current_thread() == g_worker);
}

static void test_background_does_not_go_first(void) {
  begin_supervisor();
  bh_thread_t *background = add_program(4U);
  give_budget(background->process);
  assert(sched_set_priority(g_periodic->thread_id, 3U) == 0);
  (void)sched_begin_long_work();
  pause_and(NULL);
  assert(sched_current_thread() == g_worker);
}

/* A real-time program that starts another one itself */
static void test_work_with_a_budget_keeps_its_priority(void) {
  begin_supervisor();
  give_budget(g_real_time);
  assert(sched_set_priority(g_worker->thread_id, 22U) == 0);
  give_budget(g_program);
  (void)sched_begin_long_work();
  pause_and(NULL);
  assert(sched_current_thread() == g_worker);
}

static bh_thread_t *g_service, *g_other_service;
static void service_then_real_time_then_work(void) {
  assert(sched_current_thread() == g_service);
  sched_sleep(2U);
  assert(sched_current_thread() == g_other_service);
  sched_sleep(20U);
  assert(sched_current_thread() == g_periodic);
  tick_in_program();
  assert(sched_current_thread() == g_periodic);
  tick_in_program();
  assert(sched_current_thread() == g_service);
  sched_sleep(20U);
  assert(sched_current_thread() == g_periodic);
  sched_sleep(20U);
  assert(sched_current_thread() == g_worker);
}

static void test_services_stay_above(void) {
  begin_supervisor();
  give_budget(g_real_time);
  assert(sched_set_priority(g_worker->thread_id, 26U) == 0);
  g_service = add_program(24U);
  g_other_service = add_program(24U);
  (void)sched_begin_long_work();
  pause_and(service_then_real_time_then_work);
}

static bh_thread_t *g_other_worker;
static void other_work_pauses(void) {
  assert(sched_current_thread() == g_other_worker);
  (void)sched_begin_long_work();
  g_after_switch = runs_until_its_budget_is_used;
  /* Of two that wait, the first in the queue goes on */
  assert(sched_set_priority(g_periodic->thread_id, 20U) == 0);
  sched_pause_long_work();
}

static void test_two_supervisors(void) {
  begin_supervisor();
  give_budget(g_real_time);
  assert(sched_set_priority(g_periodic->thread_id, 20U) == 0);
  g_other_worker = add_program(24U);
  (void)sched_begin_long_work();
  pause_and(other_work_pauses);
  assert(g_ran == 5U && rq_of(0U)->paused_work == 0U);
}
#endif

int main(void) {
  test_only_urgent_threads();
  test_who_sleeps_wakes_up();
  test_outside_nothing_happens();
  test_scheduler_is_no_part_of_it();
  test_thread_ends_after_the_work();
  test_one_thread_removes_a_program();
#if SCHED_HAS_BUDGETS
  test_work_waits_for_a_budget();
  test_only_long_work_waits();
  test_runaway_above_does_not_stop_the_work();
  test_background_does_not_go_first();
  test_work_with_a_budget_keeps_its_priority();
  test_services_stay_above();
  test_two_supervisors();
#endif
  printf("test_sched_long_work passed\n");
  return 0;
}
