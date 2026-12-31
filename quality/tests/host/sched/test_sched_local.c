/*
 * What a CPU does without asking another one, through the real scheduler sources. Built for a
 * kernel that supports one CPU, with each memory profile, and for one that supports many.
 */
#include "sched_host_cpus.h"

static uint32_t g_ended_calls;
static void on_threads_ended(bh_process_t *process) {
  assert(process->threads == 0U);
  ++g_ended_calls;
}

static void test_most_memory_of_an_account(void) {
  mem_account_t *account = mem_account_create(100U);
  assert(account && account->most == 0U);
  assert(mem_account_charge(account, 60U) == K_OK);
  assert(mem_account_charge(account, 60U) == K_ERR_QUOTA_EXCEEDED && account->most == 60U);
  mem_account_uncharge(account, 50U);
  assert(mem_account_charge(account, 20U) == K_OK && account->most == 60U);
  assert(mem_account_charge(account, 40U) == K_OK && account->most == 70U);
  mem_account_put(account);
}

/* Each clean-up step of an ended process fails in turn. The slot must not be reused, and
 * its address space not be forgotten, until all steps are confirmed. */
static void test_process_cleanup_is_retried(void) {
  for (uint32_t failing = 0; failing <= 5U; ++failing) {
    reset();
    memset(&g_table, 0, sizeof(g_table));
    g_table.id_allocator.capacity = BH_CAP_FIRST_SLOTS;
    bh_process_t *p = process_create("ended");
    assert(p);
    g_table.entries[0] = (capability_entry_t){.id = 1U, .in_use = 1U, .type = CAP_TYPE_PROCESS,
                                              .object_ref = (uint64_t)(uintptr_t)p};
    g_table.entries[1] = (capability_entry_t){.id = 2U, .in_use = 1U, .type = CAP_TYPE_VM_SPACE,
                                              .object_ref = (uint64_t)(uintptr_t)&g_aspace};
    process_slot_t *slot = (process_slot_t *)(void *)((char *)p - offsetof(process_slot_t, process));
    g_cleanups = 0U;
    g_fail_in = failing;
    assert(process_destroy(p) == K_OK);
    assert(slot->in_use == (failing != 0U));
    assert(process_destroy(p) == K_ERR_NOT_FOUND); /* it has ended for everybody */
    sched_finish_ended_processes();
    assert(!slot->in_use);
    /* two revokes, two address spaces and the table, each confirmed once */
    assert(g_cleanups == 5U);
    sched_finish_ended_processes();
    assert(g_cleanups == 5U);
  }
}

/* The program that starts others pays for them until each is gone for good. */
static void test_started_processes_are_limited(void) {
  reset();
  memset(&g_table, 0, sizeof(g_table));
  bh_process_t *root = process_create("root");
  mem_account_t *account = root->account;
  assert(account->object_limit[MEM_ACCOUNT_PROCESSES] == MEM_ACCOUNT_NO_LIMIT);
  bh_process_t *child = NULL, *second = NULL, *third = NULL;

  /* A child has a part of each table, and what it starts no more than itself */
  assert(process_create_for("child", account, &child) == K_OK);
  assert(child->account->object_limit[MEM_ACCOUNT_PROCESSES] == SCHED_MAX_PROCESSES / 4U);
  assert(child->account->object_limit[MEM_ACCOUNT_ENDPOINTS] ==
         BHARAT_IPC_ENDPOINTS_PER_CORE / 4U);
  assert(account->objects[MEM_ACCOUNT_PROCESSES] == 1U);
  mem_account_t *starter = child->account;
  starter->object_limit[MEM_ACCOUNT_PROCESSES] = 1U;
  starter->object_limit[MEM_ACCOUNT_ENDPOINTS] = 2U;
  starter->limit = 12345U;
  assert(process_create_for("second", starter, &second) == K_OK);
  assert(second->account->object_limit[MEM_ACCOUNT_PROCESSES] == 1U);
  assert(second->account->object_limit[MEM_ACCOUNT_ENDPOINTS] == 2U);
  assert(second->account->limit == 12345U);
  assert(process_create_for("third", starter, &third) == K_ERR_QUOTA_EXCEEDED && third == NULL);
  assert(process_create_for("third", account, &third) == K_OK);

  /* It counts until its slot is free, also if its starter has gone */
  g_fail_in = 1U;
  assert(process_destroy(second) == K_OK);
  assert(starter->objects[MEM_ACCOUNT_PROCESSES] == 1U);
  assert(process_create_for("again", starter, &second) == K_ERR_QUOTA_EXCEEDED);
  mem_account_get(starter);
  assert(process_destroy(child) == K_OK && starter->objects[MEM_ACCOUNT_PROCESSES] == 1U);
  sched_finish_ended_processes();
  assert(starter->objects[MEM_ACCOUNT_PROCESSES] == 0U && starter->refs == 1U);
  mem_account_put(starter);
  assert(process_destroy(third) == K_OK && account->objects[MEM_ACCOUNT_PROCESSES] == 0U);

  /* The table is full: what is refused does not count */
  uint32_t started = 0U;
  while (process_create_for("many", account, &child) == K_OK) ++started;
  assert(started > 20U && account->objects[MEM_ACCOUNT_PROCESSES] == started);
}

/* A copy of a program has a part in the limits of the original, and may have nobody who asks
 * how it ended */
static void test_copies_of_a_program(void) {
  static const personality_ops_t ops = {.threads_ended = on_threads_ended};
  reset();
  memset(&g_table, 0, sizeof(g_table));
  bh_process_t *root = process_create("root");
  bh_process_t *program = NULL, *copy = NULL, *second = NULL;
  assert(process_create_for("child", root->account, &program) == K_OK);
  mem_account_t *account = program->account;
  account->object_limit[MEM_ACCOUNT_PROCESSES] = 2U;
  program->personality_ops = &ops;
  program->brk_start = 0x5000U;
  program->priority_limit = 7U;
  assert(process_create_copy(program, &copy) == K_OK);
  assert(copy->account == account && copy->process_id != program->process_id);
  assert(copy->personality_ops == &ops && copy->brk_start == 0x5000U && copy->priority_limit == 7U);
  assert(process_create_copy(program, &second) == K_OK);
  bh_process_t *third = NULL;
  assert(process_create_copy(program, &third) == K_ERR_QUOTA_EXCEEDED && !third);
  assert(account->objects[MEM_ACCOUNT_PROCESSES] == 2U);

  uint32_t cursor = 0U, seen = 0U;
  const bh_process_t *next;
  while ((next = process_next(&cursor)) != NULL)
    seen += next == root || next == program || next == copy || next == second;
  assert(seen == 4U);

  /* Its end tells the personality, then whoever waits. It stays until it is asked for. */
  wait_source_t ended = {0};
  copy->exit_source = &ended;
  g_ended_calls = 0U;
  bh_thread_t *thread = thread_create(copy, entry);
  assert(thread && thread_destroy(thread) == K_OK && g_ended_calls == 1U);
  sched_finish_ended_processes();
  assert(account->objects[MEM_ACCOUNT_PROCESSES] == 2U);
  assert(process_destroy(copy) == K_OK && account->objects[MEM_ACCOUNT_PROCESSES] == 1U);

  second->unattended = true;
  thread = thread_create(second, entry);
  sched_finish_ended_processes();
  assert(thread && account->objects[MEM_ACCOUNT_PROCESSES] == 1U);
  assert(thread_destroy(thread) == K_OK);
  sched_finish_ended_processes();
  assert(account->objects[MEM_ACCOUNT_PROCESSES] == 0U);
}

/* Never too few: the tick that is running now is not a whole one */
static void test_ticks_for_a_time(void) {
  reset();
  sched_local_rq()->tick_hz = 250U;
  assert(sched_ticks_for_ns(0U) == 1U);
  assert(sched_ticks_for_ns(1U) == 2U);
  assert(sched_ticks_for_ns(4000000U) == 2U);
  assert(sched_ticks_for_ns(4000001U) == 3U);
  assert(sched_ticks_for_ns(UINT64_MAX) == UINT64_MAX / 4000000U + 2U);
  /* On each board: never too short, at most two ticks more */
  static const uint32_t rates[] = {100U, 250U, 500U, 1000U};
  static const uint64_t times[] = {1U, 999999U, 1000000U, 1000001U, 10000000U, 123456789U};
  for (uint32_t r = 0; r < 4U; ++r) {
    const uint64_t tick_ns = 1000000000U / rates[r];
    sched_local_rq()->tick_hz = rates[r];
    for (uint32_t t = 0; t < 6U; ++t) {
      const uint64_t ns = sched_ticks_for_ns(times[t]) * tick_ns;
      assert(ns >= times[t] + tick_ns && ns < times[t] + 2U * tick_ns);
    }
  }
  sched_local_rq()->tick_hz = 0U;
  assert(sched_ticks_for_ns(UINT64_MAX) == 1U);
}

static void test_threads_are_limited(void) {
  reset();
  memset(&g_table, 0, sizeof(g_table));
  bh_process_t *root = process_create("root");
  bh_process_t *program = NULL;
  assert(root->account->object_limit[MEM_ACCOUNT_THREADS] == MEM_ACCOUNT_NO_LIMIT);
  assert(process_create_for("child", root->account, &program) == K_OK);
  assert(program->account->object_limit[MEM_ACCOUNT_THREADS] == SCHED_MAX_THREADS / 4U);
  program->account->object_limit[MEM_ACCOUNT_THREADS] = 2U;
  (void)thread_of(program);
  bh_thread_t *second = thread_of(program);
  assert(!thread_create(program, entry) && threads_of(program) == 2U);
  assert(sched_terminate_tid(second->thread_id) == K_OK);
  run_all(5U);
  assert(threads_of(program) == 1U);

  /* No memory for its stack */
  const size_t limit = program->account->limit;
  program->account->limit = program->account->used;
  assert(!thread_create(program, entry) && threads_of(program) == 1U);
  program->account->limit = limit;
  (void)thread_of(program);

  /* No free thread: root has no limit */
  root->account->limit = (size_t)-1;
  while (thread_create(root, entry)) {}
  const uint32_t threads = threads_of(root);
  assert(threads > SCHED_MAX_THREADS / 2U);
  assert(!thread_create(root, entry) && threads_of(root) == threads);
}

#if MAX_SUPPORTED_CORES == 1
static void test_one_cpu_has_no_one_to_ask(void) {
  _Static_assert(MAX_SUPPORTED_CORES > 1 ||
                     sizeof(cpu_local_t) < sizeof(((sched_rq_t *)0)->entities) + 2048U,
                 "storage for other CPUs in a kernel without them");
  reset();
  assert(!sched_allocate_outbound_cmd());
  const sched_remote_cmd_t cmd = {.type = SCHED_REMOTE_WAKE};
  assert(sched_remote_submit(0U, &cmd) != K_OK && sched_remote_submit(1U, &cmd) != K_OK);
  const sched_cmd_handle_t handle = {.generation = 1U};
  uint16_t outcome;
  int32_t result;
  sched_log_txn(rq_of(0U), handle, 1U, 0U, SCHED_REMOTE_REAP, SCHED_COMPLETION_ACK, 0);
  assert(!sched_find_txn(rq_of(0U), handle, &outcome, &result));
  assert(sched_remote_respond_cell(0U, 0U, 1U, SCHED_COMPLETION_ACK, 0) != K_OK);

  /* What another CPU could be asked for happens here at once */
  bh_thread_t *t = ready_thread();
  run_all(3U);
  assert_settled_on(t, 0U);
  assert(sched_set_priority(t->thread_id, 7U) == 0 && t->priority == 7U);
  assert(sched_set_affinity(t->thread_id, 1U) == 0);
  assert(sched_migrate_tid(t->thread_id, 1U) != 0 && sched_enqueue(t, 1U) != 0);
  assert_settled_on(t, 0U);
  const uint64_t tid = t->thread_id;
  assert(sched_terminate_tid(tid) == K_OK);
  run_all(5U);
  assert(entities_of(tid) == 0U && !sched_find_thread_by_id(tid));
}
#endif

/* All thread slots of a CPU in use, with those that the kernel starts itself: each has an entity */
static void test_every_thread_of_a_cpu_can_run(void) {
  reset();
  bh_process_t *root = process_create("root");
  root->account->limit = (size_t)-1;
  bh_thread_t *last = NULL;
  uint32_t threads = 0U;
  for (bh_thread_t *t = NULL; (t = thread_create_detached(root, entry)) != NULL; ++threads) {
    t->affinity_mask = 1U;
    assert(sched_enqueue(t, 0U) == 0);
    last = t;
  }
#if defined(BHARAT_PROFILE_MPU_ONLY) || defined(BHARAT_PROFILE_MMU_LITE)
  assert(threads == 128U);
#else
  assert(threads == 256U);
#endif
  assert(threads == SCHED_MAX_THREADS && entities_of(last->thread_id) == 1U);
  for (uint32_t kind = 0; kind < SCHED_BOOTSTRAP_THREAD_TYPES; ++kind) {
    assert(sched_allocate_entity(0U));
  }
  if (CPUS == 1U) {
    assert(!sched_allocate_entity(0U)); /* and no room is left unused */
  }
}

/* Whatever happens on the CPU, a thread of lower priority runs only when this one lets it */
static void test_lower_priority_waits(void) {
  reset();
  sched_rq_t *rq = rq_of(0U);
  bh_thread_t *high = ready_thread();
  assert(sched_set_priority(high->thread_id, 30U) == 0);
  sched_reschedule();
  assert(rq->current_thread == high);
  bh_thread_t *low = ready_thread();
  high->affinity_mask = low->affinity_mask = 1U;
  assert(low->priority < high->priority);
  sched_note_irq_origin(false);
  sched_handle_ipi(HAL_IPI_RESCHEDULE); /* low became ready since the last choice */
  assert(rq->current_thread == high && high->state == THREAD_STATE_RUNNING);
  for (uint32_t i = 0; i < 10U * high->time_slice_ticks; ++i) {
    g_now += BH_KTIME_NS_PER_MS;
    sched_on_timer_tick();
    assert(rq->current_thread == high);
    sched_handle_ipi(HAL_IPI_RESCHEDULE);
    assert(rq->current_thread == high);
  }
  assert(low->context_switch_count == 0U);

  /* Another one of the same priority has its turns */
  bh_thread_t *equal = ready_thread();
  equal->affinity_mask = 1U; /* no other CPU takes it */
  assert(sched_set_priority(equal->thread_id, 30U) == 0);
  for (uint32_t i = 0; i < 4U * high->time_slice_ticks; ++i) sched_on_timer_tick();
  assert(equal->context_switch_count >= 1U && high->context_switch_count >= 2U);
  assert(low->context_switch_count == 0U);

  /* It yields to anyone, and is back at the next tick. When it sleeps the others go on. */
  assert(sched_terminate_tid(equal->thread_id) == K_OK);
  run_all(3U);
  g_cpu = 0U;
  while (rq->current_thread != high) sched_on_timer_tick();
  bh_thread_yield();
  assert(rq->current_thread == low);
  sched_on_timer_tick();
  assert(rq->current_thread == high);
  sched_sleep(3U);
  assert(rq->current_thread == low);
  for (uint32_t i = 0; i < 4U; ++i) sched_on_timer_tick();
  assert(rq->current_thread == high);
}

int main(void) {
  test_lower_priority_waits();
  test_every_thread_of_a_cpu_can_run();
#if MAX_SUPPORTED_CORES == 1
  test_one_cpu_has_no_one_to_ask();
#endif
  test_most_memory_of_an_account();
  test_process_cleanup_is_retried();
  test_started_processes_are_limited();
  test_copies_of_a_program();
  test_ticks_for_a_time();
  test_threads_are_limited();
  printf("test_sched_local passed: %u CPUs supported, %u threads and %zu entities each\n",
         (unsigned)MAX_SUPPORTED_CORES, (unsigned)SCHED_MAX_THREADS,
         (size_t)SCHED_MAX_LOCAL_ENTITIES);
  return 0;
}
