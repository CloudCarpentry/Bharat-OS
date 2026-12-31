/* With BHARAT_SCHED_BUDGET_REQUIRED: who may have a real-time priority, and where */
#include "sched_lock_threads.h"

#include "process/user_thread.h"

#define TASK 10U
#define BACKGROUND SCHED_PRIORITY_WITHOUT_BUDGET
#define ALL 7U /* CPUs */

static bh_process_t g_first; /* stands for the first program, which nobody started */

static void give(bh_process_t *program, uint32_t cpu) {
  const uint32_t here = g_cpu;
  uint8_t which = 0U;
  g_cpu = cpu;
  assert(sched_budget_reserve(&g_first, program->process_id, 1000U, 10000U, &which) == K_OK);
  assert(sched_budget_attach(program, cpu, which) == K_OK);
  g_cpu = here;
}

static bh_thread_t *start(void) {
  g_best_effort_cpu = g_real_time_cpu = UINT32_MAX;
  begin();
  bh_thread_t *t = thread_of(g_program);
  t->kernel_work = false;
  assert(sched_set_priority(t->thread_id, BACKGROUND) == 0);
  return t;
}

static void assert_has(const bh_thread_t *t, uint32_t cpus, uint32_t priority) {
  assert(t->base_priority == priority && t->priority == priority && t->affinity_mask == cpus);
}

static void test_rule(void) {
  (void)start();
  assert(sched_budget_permits(NULL, ALL, TASK)); /* the kernel itself */
  assert(sched_budget_permits(g_program, ALL, BACKGROUND));
  assert(sched_budget_permits(g_program, ALL, SCHED_PRIORITY_SYSTEM_MIN));
  assert(!sched_budget_permits(g_program, 1U, BACKGROUND + 1U));
  assert(!sched_budget_permits(g_program, 1U, SCHED_PRIORITY_SYSTEM_MIN - 1U));

  give(g_program, 1U);
  assert(!sched_budget_permits(g_program, 2U, TASK)); /* its system calls run at home, on CPU 0 */
  give(g_program, 0U);
  assert(sched_budget_permits(g_program, 1U, TASK) && sched_budget_permits(g_program, 3U, TASK));
  assert(!sched_budget_permits(g_program, ALL, TASK) && !sched_budget_permits(g_program, 4U, TASK));
  assert(sched_budget_permits(g_program, 3U | 1U << CPUS, TASK)); /* there is no such CPU */

  g_best_effort_cpu = 2U; /* takes no real-time threads, so nobody needs a budget there */
  assert(sched_budget_permits(g_program, ALL, TASK));
  sched_budget_end_program(g_program);
  assert(!sched_budget_permits(g_program, 1U, TASK));
}

static void test_thread_calls(void) {
  bh_thread_t *t = start();
  const uint64_t tid = t->thread_id;
  assert(sched_sys_set_affinity(tid, 1U) == 0);
  assert(sched_sys_set_priority(tid, TASK) == K_ERR_DENIED);
  assert(sched_place_thread(t, 1U, TASK) == K_ERR_DENIED);
  assert_has(t, 1U, BACKGROUND);
  give(g_program, 0U);
  assert(sched_sys_set_priority(tid, TASK) == 0);
  assert(sched_sys_set_affinity(tid, 3U) == K_ERR_DENIED); /* nor may it leave its budget */
  assert(sched_place_thread(t, 3U, 0U) == K_ERR_DENIED);
  assert_has(t, 1U, TASK);
  assert(sched_place_thread(t, 3U, BACKGROUND) == K_OK);
  assert_has(t, 3U, BACKGROUND);
  assert(sched_sys_set_priority(tid, TASK) == K_ERR_DENIED);
}

/* The budget is on one CPU, and before the thread could run on each */
static void test_place_goes_to_the_budget_first(void) {
  static const uint32_t before[] = {BACKGROUND, SCHED_PRIORITY_SYSTEM_MIN};
  for (uint32_t i = 0; i < 2U; ++i) {
    bh_thread_t *t = start();
    give(g_program, 0U);
    assert(sched_place_thread(t, ALL, before[i]) == K_OK);
    assert(sched_place_thread(t, 1U, TASK) == K_OK);
    assert_has(t, 1U, TASK);

    /* The same for a thread that belongs to another CPU, which acts later */
    t = start();
    give(g_program, 0U);
    give(g_program, 1U);
    assert(sched_place_thread(t, 2U, before[i]) == K_OK);
    run_all(20U);
    assert(t->owner_cpu == 1U);
    g_cpu = 1U;
    assert(sched_place_thread(t, ALL, 0U) == K_OK);
    g_cpu = 0U;
    assert(sched_place_thread(t, 2U, TASK) == K_OK);
    assert_has(t, ALL, before[i]);
    run_all(20U);
    assert_has(t, 2U, TASK);
  }
}

/* That CPU takes no system thread, as in RT, so the thread cannot go there as it is */
static void test_place_of_a_system_thread(void) {
  bh_thread_t *t = start();
  g_real_time_cpu = 1U;
  give(g_program, 0U);
  give(g_program, 1U);
  assert(sched_place_thread(t, 1U, SCHED_PRIORITY_SYSTEM_MIN) == K_OK);
  assert(sched_place_thread(t, 2U, TASK) == K_OK);
  run_all(20U);
  assert_has(t, 2U, TASK);
  assert_settled_on(t, 1U);
}

/* The caller hears at once what a thread on another CPU may not have */
static void test_answer_for_another_cpu(void) {
  bh_thread_t *t = start();
  assert(sched_place_thread(t, 2U, BACKGROUND) == K_OK);
  run_all(20U);
  assert(t->owner_cpu == 1U);
  g_cpu = 0U;
  assert(sched_sys_set_priority(t->thread_id, TASK) == K_ERR_DENIED);
  give(g_program, 0U);
  give(g_program, 1U);
  assert(sched_sys_set_priority(t->thread_id, TASK) == 0);
  run_all(20U);
  g_cpu = 0U;
  assert(sched_sys_set_affinity(t->thread_id, ALL) == K_ERR_DENIED);
  run_all(20U);
  assert_has(t, 2U, TASK);
}

/* Two threads of the program change a third one, on another CPU. Each change alone is allowed. */
static void test_two_changes_at_once(void) {
  for (uint32_t priority_first = 0U; priority_first < 2U; ++priority_first) {
    bh_thread_t *t = start();
    give(g_program, 0U);
    give(g_program, 1U);
    assert(sched_place_thread(t, 2U, BACKGROUND) == K_OK);
    run_all(20U);
    assert(t->owner_cpu == 1U);
    g_cpu = 0U;
    if (priority_first) assert(sched_sys_set_priority(t->thread_id, TASK) == 0);
    assert(sched_sys_set_affinity(t->thread_id, ALL) == 0);
    if (!priority_first) assert(sched_sys_set_priority(t->thread_id, TASK) == 0);
    run_all(20U);
    assert_has(t, priority_first ? 2U : ALL, priority_first ? TASK : BACKGROUND);
  }
}

static void test_copy_of_a_program_starts_without(void) {
  bh_thread_t *t = start();
  const arch_user_entry_t at = {0};
  give(g_program, 0U);
  assert(sched_place_thread(t, 1U, TASK) == K_OK);
  become(t);
  assert_has(user_thread_create(g_program, &at), 1U, TASK);
  bh_process_t *copy = process_create("copy");
  assert_has(user_thread_create(copy, &at), 1U, BACKGROUND);
  assert(sched_place_thread(t, ALL, SCHED_PRIORITY_SYSTEM_MIN) == K_OK);
  assert_has(user_thread_create(copy, &at), ALL, SCHED_PRIORITY_SYSTEM_MIN);
}

int main(void) {
  test_rule();
  test_thread_calls();
  test_place_goes_to_the_budget_first();
  test_place_of_a_system_thread();
  test_answer_for_another_cpu();
  test_two_changes_at_once();
  test_copy_of_a_program_starts_without();
  printf("sched budget required: ok\n");
  return 0;
}
