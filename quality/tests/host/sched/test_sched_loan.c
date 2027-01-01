#include "sched_lock_calls.h"

/* A service works with the time and the priority of a program that waits for it, see ADR-062. The
 * scheduler is real. The endpoint code is in test_ipc_loans.c, so this test says itself which loans
 * count. Each CPU keeps 1 ms in every 10 ms for the system, and as much for locks. The tick is 1 ms. */
#define PERIOD_US 10000U
#define ENDPOINT 77U

static bh_process_t g_first; /* stands for the first program, which nobody started */
static bh_process_t *g_asker, *g_other;
static bh_thread_t *g_service, *g_middle; /* the second one computes all the time */
static uint32_t g_counts; /* the number of the loan that counts */
static sched_lender_t g_helps; /* somebody who waits behind that request, if it has a number */

bool ipc_endpoint_loan_counts(sched_link_t loan) {
  if (loan.number == 0U) return false;
  assert(loan.endpoint == ENDPOINT || loan.endpoint == ENDPOINT + 1U);
  return loan.number == (loan.endpoint == ENDPOINT ? g_counts : g_helps.link.number);
}
uint32_t ipc_endpoint_lenders(const bh_thread_t *thread, sched_lender_t out[SCHED_LENDERS_MAX]) {
  uint32_t count = 0U;
  if (ipc_endpoint_loan_counts(thread->loan.link)) {
    out[count++] = (sched_lender_t){g_asker->process_id, thread->loan.link, 20U};
  }
  if (thread->ipc_serves.number != 0U && g_helps.link.number != 0U) out[count++] = g_helps;
  return count;
}
void ipc_endpoint_call_end(bh_thread_t *thread) { (void)thread; }
void ipc_endpoint_give_place_on(bh_thread_t *thread) { (void)thread; }

static void give(bh_process_t *program, uint32_t cpu, uint32_t budget_us) {
  uint8_t which = 0U;
  g_cpu = cpu;
  assert(sched_budget_reserve(&g_first, program->process_id, budget_us, PERIOD_US, &which) == K_OK);
  assert(sched_budget_attach(program, cpu, which) == K_OK);
  g_cpu = 0U;
}

static uint32_t time_us(const bh_thread_t *thread) { return (uint32_t)sched_usage_time_us(&thread->usage); }

static void move_to(bh_thread_t *thread, uint32_t cpu) {
  g_cpu = thread->owner_cpu;
  assert(sched_set_affinity(thread->thread_id, 1U << cpu) == 0);
  for (uint32_t i = 0; i < 20U && thread->owner_cpu != cpu; ++i) run_all(1U);
  assert(thread->owner_cpu == cpu);
  g_cpu = 0U;
}

static void set_priority(bh_thread_t *thread, uint32_t priority) {
  g_cpu = thread->owner_cpu;
  assert(sched_set_priority(thread->thread_id, priority) == 0);
  g_cpu = 0U;
}

/* All on this CPU: the service with its own budget, or none, the program that asks it and has 3 ms
 * there, and one between the two priorities that has 4 ms, or less if the service has some */
static void set_up(uint32_t cpu, uint32_t priority, uint32_t service_us) {
  begin();
  for (g_cpu = 0U; g_cpu < CPUS; ++g_cpu) sched_tick_init(rq_of(g_cpu));
  g_cpu = 0U;
  g_counts = 0U;
  g_helps = (sched_lender_t){0};
  memset(&g_first, 0, sizeof(g_first));
  g_asker = process_create("asks");
  g_other = process_create("other");
  give(g_asker, cpu, 3000U);
  give(g_other, cpu, service_us != 0U ? 4000U - service_us / 2U : 4000U);
  if (cpu != 0U) give(g_other, 0U, 1000U); /* its home */
  if (service_us != 0U) {
    give(g_program, cpu, service_us);
    if (cpu != 0U) give(g_program, 0U, service_us);
  }
  g_service = add_thread(4U);
  g_middle = thread_of(g_other);
  g_middle->kernel_work = false;
  assert(sched_set_affinity(g_middle->thread_id, 1U) == 0);
  if (cpu != 0U) {
    move_to(g_service, cpu);
    move_to(g_middle, cpu);
  }
  set_priority(g_service, priority);
  set_priority(g_middle, 12U);
}

static sched_loan_t loan_of(uint32_t number) {
  return (sched_loan_t){.link = {ENDPOINT, number}, .from = 1U, .taken = true};
}

/* The thread takes a request that comes with a loan */
static void take_request(uint32_t number) {
  const sched_loan_t loan = loan_of(number);
  become(g_service);
  g_counts = number;
  sched_loan_begin(&loan);
  g_cpu = 0U;
}

/* As thread_wait_begin() and sched_block() do for a receive */
static void sleep_until_asked(void) {
  become(g_service);
  g_service->state = THREAD_STATE_BLOCKED;
  g_after_switch = leave_the_waiting_one;
  if (setjmp(g_asleep) == 0) {
    sched_block();
    assert(!"it does not wait");
  }
  g_cpu = 0U;
}

/* From CPU 0 */
static void ask(uint32_t number) {
  sched_loan_t loan = loan_of(number);
  loan.taken = false;
  g_counts = number;
  g_service->offered_loan = loan;
  sched_wakeup(g_service);
}

typedef struct { uint32_t service_us, middle_us; } times_t;
static times_t watch(uint32_t ms) {
  const uint32_t service = time_us(g_service), middle = time_us(g_middle);
  compute_for(ms);
  return (times_t){time_us(g_service) - service, time_us(g_middle) - middle};
}

static bool about(uint32_t us, uint32_t expected_ms) {
  return us + 4000U >= expected_ms * 1000U && us <= expected_ms * 1000U + 4000U;
}

/* A thread that takes what the programs leave, so that a service without time really gets none */
static bh_thread_t *keep_busy(uint32_t cpu) {
  bh_thread_t *busy = ready_thread();
  assert(sched_set_affinity(busy->thread_id, 1U) == 0);
  if (cpu != 0U) move_to(busy, cpu);
  set_priority(busy, 7U);
  return busy;
}

/* The service gets the 3 ms of the caller in each period, before the program in the middle, and no more.
 * After that it is as if nobody had asked. */
static void test_the_caller_pays(uint32_t cpu) {
  set_up(cpu, 4U, 0U);
  (void)keep_busy(cpu);
  compute_for(20U);
  times_t times = watch(100U);
  assert(times.service_us == 0U && about(times.middle_us, 40U));

  take_request(5U);
  assert(g_service->priority == 20U);
  compute_for(2U);
  assert(g_service->priority == 20U && rq_of(cpu)->current_thread == g_service);
  compute_for(20U);
  times = watch(100U);
  assert(about(times.service_us, 30U) && about(times.middle_us, 40U));
  /* never the priority without the time */
  uint32_t raised = 0U;
  for (uint32_t i = 0; i < 20U; ++i) {
    compute_for(1U);
    raised += g_service->priority == 20U;
    assert(g_service->priority == 20U || g_service->priority == 4U);
  }
  assert(raised >= 4U && raised <= 8U);

  /* The caller has its answer, or gives up */
  g_counts = 0U;
  sched_loans_changed(g_service->thread_id);
  compute_for(1U);
  assert(g_service->priority == 4U && g_service->loan.link.number == 0U);
  times = watch(100U);
  assert(times.service_us == 0U && about(times.middle_us, 40U));
}

static sched_budget_counts_t counts_of(const bh_process_t *program, uint32_t cpu) {
  sched_budget_counts_t counts = {0};
  g_cpu = cpu;
  assert(sched_budget_watch(program->process_id, 0U, &counts) == K_OK);
  g_cpu = 0U;
  return counts;
}

/* Only what runs out while the service uses it counts as a loan */
static void test_counts(void) {
  set_up(0U, 4U, 0U);
  (void)keep_busy(0U);
  bh_thread_t *own = thread_of(g_asker);
  own->kernel_work = false;
  assert(sched_set_affinity(own->thread_id, 1U) == 0);
  set_priority(own, 20U);
  compute_for(50U);
  sched_budget_counts_t counts = counts_of(g_asker, 0U);
  assert(counts.used_up >= 4U && counts.loans_used_up == 0U);
  set_priority(own, 1U); /* it waits for the answer */
  take_request(5U);
  compute_for(12U);
  const sched_budget_counts_t before = counts_of(g_asker, 0U);
  compute_for(50U);
  counts = counts_of(g_asker, 0U);
  assert(counts.used_up - before.used_up == 5U && counts.loans_used_up - before.loans_used_up == 5U);
  assert(counts_of(g_other, 0U).used_up >= 5U && counts_of(g_other, 0U).loans_used_up == 0U);
}

/* The message about the end may be lost, so a tick finds out too */
static void test_lost_message(void) {
  set_up(1U, 4U, 0U);
  bh_thread_t *busy = keep_busy(1U);
  compute_for(20U);
  take_request(5U);
  compute_for(1U);
  g_counts = 6U;
  compute_for(2U);
  g_cpu = 1U;
  assert(g_service->priority == 4U && g_service->loan.link.number == 0U);
  assert(rq_of(1U)->current_thread == (sched_budget_rests(g_middle) ? busy : g_middle));
  g_cpu = 0U;
}

/* The service sleeps with its own priority. The request wakes it with that of the caller. */
static void test_request_wakes_the_service(uint32_t cpu) {
  set_up(cpu, 4U, 0U);
  sleep_until_asked();
  compute_for(20U);
  while (rq_of(cpu)->current_thread != g_middle) compute_for(1U);
  ask(9U);
  compute_for(1U);
  assert(rq_of(cpu)->current_thread == g_service && g_service->priority == 20U);
  assert(g_service->loan.link.number == 9U && g_service->offered_loan.link.number == 0U);

  /* The caller gives up before the service has its CPU */
  set_up(cpu, 4U, 0U);
  sleep_until_asked();
  compute_for(20U);
  ask(9U);
  g_counts = 0U;
  sched_loans_changed(g_service->thread_id);
  compute_for(1U);
  assert(g_service->priority == 4U && g_service->loan.link.number == 0U);
}

/* A service that has used up its own time works on for a caller that has some */
static void test_service_without_time_of_its_own(void) {
  set_up(1U, 10U, 1000U);
  compute_for(20U);
  times_t times = watch(100U);
  assert(about(times.service_us, 10U) && about(times.middle_us, 35U));
  g_cpu = 1U;
  while (sched_budget_rests(g_service)) {
    compute_for(1U);
    g_cpu = 1U;
  }
  become(g_service);
  g_now += 2U * BH_KTIME_NS_PER_MS; /* the end of its last answer */
  sleep_until_asked();
  g_cpu = 1U;
  assert(sched_budget_rests(g_service));
  g_cpu = 0U;
  ask(3U);
  compute_for(1U);
  g_cpu = 1U;
  assert(!sched_budget_rests(g_service) && rq_of(1U)->current_thread == g_service);
  g_cpu = 0U;
  compute_for(20U);
  times = watch(100U);
  assert(about(times.service_us, 40U) && about(times.middle_us, 35U));

  g_counts = 0U;
  sched_loans_changed(g_service->thread_id);
  compute_for(20U);
  times = watch(100U);
  assert(about(times.service_us, 10U) && about(times.middle_us, 35U));
}

/* The program that pays ends, and another one gets its place among the budgets */
static void test_caller_ends(void) {
  set_up(1U, 4U, 0U);
  (void)keep_busy(1U);
  take_request(5U);
  compute_for(1U);
  assert(g_service->priority == 20U);
  sched_budget_end_program(g_asker); /* and the message about it comes late */
  compute_for(2U);
  assert(g_service->priority == 4U);
  bh_process_t *next = process_create("next");
  give(next, 1U, 3000U);
  compute_for(20U);
  assert(g_service->priority == 4U);
}

/* The caller has time on CPU 1 only */
static void test_service_on_other_cpus(void) {
  set_up(1U, 4U, 0U);
  take_request(5U);
  compute_for(1U);
  assert(g_service->priority == 20U);
  move_to(g_service, 2U);
  assert(g_service->priority == 4U && g_service->loan.link.number == 5U);
  move_to(g_service, 1U);
  compute_for(12U);
  uint32_t raised = 0U;
  for (uint32_t i = 0; i < 10U; ++i) {
    compute_for(1U);
    raised += g_service->priority == 20U;
  }
  assert(raised >= 2U && raised <= 4U);
}

/* A service of the system does not use the time for the system then, and keeps its higher priority */
static void test_system_service(void) {
  set_up(0U, 4U, 0U);
  set_priority(g_service, 26U);
  sched_system_time_t before, after;
  compute_for(10U);
  sched_system_time(0U, &before);
  compute_for(10U);
  sched_system_time(0U, &after);
  assert(after.steps > before.steps);
  take_request(5U);
  compute_for(1U);
  compute_for(10U);
  sched_system_time(0U, &before);
  assert(g_service->priority == 26U);
  compute_for(10U);
  sched_system_time(0U, &after);
  /* 3 ms of the 10 are of the caller now */
  assert(after.steps - before.steps <= 8U * BH_KTIME_NS_PER_MS);
}

/* Somebody waits for a lock that the service has, too */
static void test_service_with_a_lock(void) {
  set_up(0U, 4U, 0U);
  bh_thread_t *urgent = add_thread(7U);
  g_locks[0] = number_of(g_service);
  take_request(5U);
  wait_for(urgent, &g_locks[0]);
  g_cpu = 0U;
  assert(g_service->priority == 20U && g_service->lock_raise == 7U);
  compute_for(1U);
  g_counts = 0U;
  sched_loans_changed(g_service->thread_id);
  assert(g_service->priority == 7U);
  assert(unlock(g_service, &g_locks[0]) == K_OK);
  assert(g_service->priority == 4U);
}

/* Who waits for its turn helps, also when nobody else lends anything */
static void waits_for_its_turn(const bh_process_t *program, uint32_t priority) {
  g_helps = (sched_lender_t){program->process_id, {ENDPOINT + 1U, 7U}, priority};
  sched_loans_changed(g_service->thread_id);
}

static void test_who_waits_helps(uint32_t cpu) {
  set_up(cpu, 4U, 0U);
  bh_process_t *next = process_create("next");
  give(next, cpu, 1000U);
  (void)keep_busy(cpu);
  g_service->ipc_serves = (sched_link_t){1U, 1U};
  compute_for(20U);
  times_t times = watch(100U);
  assert(times.service_us == 0U);
  waits_for_its_turn(next, 22U);
  compute_for(20U);
  times = watch(100U);
  assert(about(times.service_us, 10U) && times.service_us >= 8000U && about(times.middle_us, 40U));

  /* The one that is served pays first. Its time and that of the next one are both there for the service. */
  take_request(5U);
  compute_for(20U);
  times = watch(100U);
  assert(about(times.service_us, 40U) && times.service_us >= 37000U);
  while (g_service->payer.program_id != next->process_id) compute_for(1U);

  /* It gives up, and then the first one does */
  g_helps.link.number = 0U;
  sched_loans_changed(g_service->thread_id);
  compute_for(20U);
  times = watch(100U);
  assert(about(times.service_us, 30U) && times.service_us <= 32000U);
  g_counts = 0U;
  sched_loans_changed(g_service->thread_id);
  compute_for(1U);
  assert(g_service->priority == 4U && g_service->payer.link.number == 0U);
  times = watch(100U);
  assert(times.service_us == 0U);

  /* If the message about the end is lost, a tick finds out */
  waits_for_its_turn(next, 22U);
  while (g_service->priority != 22U) compute_for(1U);
  g_helps.link.number = 0U;
  compute_for(2U);
  assert(g_service->priority == 4U);
}

/* The service computes, and a tick is not needed for it to become more urgent or to stop in time */
static void test_help_for_the_running_service(void) {
  set_up(0U, 4U, 0U);
  g_service->ipc_serves = (sched_link_t){1U, 1U};
  bh_process_t *next = process_create("next");
  give(next, 0U, 1000U);
  compute_for(20U);
  become(g_service);
  waits_for_its_turn(next, 22U);
  assert(g_service->priority == 22U && g_service->payer.program_id == next->process_id);
  /* The one that is served pays, and the priority is that of the better one */
  take_request(5U);
  assert(g_service->priority == 22U && g_service->payer.program_id == g_asker->process_id);
  waits_for_its_turn(next, 11U);
  assert(g_service->priority == 20U);
  g_counts = 0U;
  waits_for_its_turn(next, 22U);
  assert(g_service->priority == 22U && g_service->payer.program_id == next->process_id);
  bh_thread_t *urgent = add_thread(7U);
  g_locks[0] = number_of(g_service);
  wait_for(urgent, &g_locks[0]);
  g_cpu = 0U;
  g_helps.link.number = 0U;
  sched_loans_changed(g_service->thread_id);
  assert(g_service->priority == 7U);
}

/* A CPU that does not answer any more does not hold up the caller, and the service may end */
static void test_cpu_goes_off_and_service_ends(void) {
  set_up(1U, 4U, 0U);
  take_request(5U);
  compute_for(1U);
  g_counts = 0U;
  for (uint32_t i = 0; i < 2U * SCHED_REMOTE_CMD_CAPACITY; ++i) { /* nobody reads them */
    g_cpu = 0U;
    sched_loans_changed(g_service->thread_id);
  }
  compute_for(3U); /* it goes on */
  assert(g_service->priority == 4U);

  set_up(1U, 4U, 0U);
  take_request(5U);
  const uint64_t tid = g_service->thread_id;
  end_thread(g_service);
  sched_loans_changed(tid);
}

int main(void) {
  for (uint32_t cpu = 0; cpu < 2U; ++cpu) {
    test_the_caller_pays(cpu);
    test_request_wakes_the_service(cpu);
    test_who_waits_helps(cpu);
  }
  test_help_for_the_running_service();
  test_counts();
  test_lost_message();
  test_service_without_time_of_its_own();
  test_caller_ends();
  test_service_on_other_cpus();
  test_system_service();
  test_service_with_a_lock();
  test_cpu_goes_off_and_service_ends();
  puts("sched loans: ok");
  return 0;
}
