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

int main(void) {
  test_only_urgent_threads();
  test_who_sleeps_wakes_up();
  test_outside_nothing_happens();
  test_scheduler_is_no_part_of_it();
  test_thread_ends_after_the_work();
  test_one_thread_removes_a_program();
  printf("test_sched_long_work passed\n");
  return 0;
}
