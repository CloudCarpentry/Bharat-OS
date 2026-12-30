#include "sched_host_cpus.h"

#include <bharat/uapi/bootstrap/service_launch.h>

#include "arch/user_entry.h"
#include "process/user_thread.h"
#include "syscall/usercopy.h"
#include "trap/syscall_status.h"

/* Locks that know their holder, through the calls of a program */

static uint32_t g_locks[4]; /* memory of the program */
static bool g_no_writes;
static void (*g_before_write)(void); /* the same for the thread that unlocks */
static void (*g_before_read)(void); /* runs once, before a thread that waits looks at the lock */

bh_status_t bh_copy_from_user(void *to, const void *from, size_t size) {
  if (size == sizeof(uint32_t) && g_before_read) {
    void (*const hook)(void) = g_before_read;
    g_before_read = NULL;
    hook();
  }
  memcpy(to, from, size);
  return BH_OK;
}
bh_status_t bh_copy_to_user(void *to, const void *from, size_t size) {
  if (g_no_writes) return BH_ERR_FAULT;
  if (size == sizeof(uint32_t) && g_before_write) {
    void (*const hook)(void) = g_before_write;
    g_before_write = NULL;
    hook();
  }
  memcpy(to, from, size);
  return BH_OK;
}
bh_status_t bh_user_range_validate(const void *address, size_t size, uint32_t access) {
  (void)address; (void)size; (void)access;
  return BH_OK;
}
kstatus_t arch_user_entry_prepare(arch_user_entry_t *out, address_space_t *space, uintptr_t entry_at,
                                  uintptr_t stack, uintptr_t argument) {
  (void)out; (void)space; (void)entry_at; (void)stack; (void)argument;
  return K_ERR_UNSUPPORTED;
}
void arch_enter_user(const arch_user_entry_t *entry_state) { (void)entry_state; abort(); }

static bh_process_t *g_program;

static void begin(void) {
  for (uint32_t i = 0; g_program && i < 4U; ++i) { /* nobody waits any more */
    thread_lock_release(g_program, (uintptr_t)&g_locks[i]);
  }
  reset();
  memset(g_locks, 0, sizeof(g_locks));
  g_program = process_create("locks");
}

static bh_thread_t *add_thread(uint32_t priority) {
  bh_thread_t *t = thread_of(g_program);
  t->kernel_work = false;
  assert(sched_set_priority(t->thread_id, priority) == 0);
  assert(sched_set_affinity(t->thread_id, 1U) == 0); /* only this CPU */
  return t;
}

/* Lets the thread run on its CPU, whatever the priorities say */
static void become(bh_thread_t *thread) {
  g_cpu = thread->owner_cpu;
  bh_thread_t *before = sched_current_thread();
  if (before == thread) return;
  const uint32_t priority = thread->priority;
  assert(thread->state == THREAD_STATE_READY);
  sched_rq_remove(thread);
  thread->priority = SCHED_MAX_PRIORITY;
  assert(sched_enqueue(thread, g_cpu) == 0);
  sched_reschedule();
  thread->priority = priority;
  assert(sched_current_thread() == thread);
}

/* The threads compute, and only interrupts stop them */
static void compute_for(uint32_t ms) {
  for (uint32_t i = 0; i < ms; ++i) {
    g_now += BH_KTIME_NS_PER_MS;
    for (g_cpu = 0U; g_cpu < CPUS; ++g_cpu) {
      const bool rung = (g_rung & (1U << g_cpu)) != 0U;
      g_rung &= ~(1U << g_cpu);
      if (rung) sched_handle_ipi(HAL_IPI_RESCHEDULE);
      sched_on_timer_tick();
    }
  }
  g_cpu = 0U;
}

static uint32_t number_of(const bh_thread_t *thread) {
  return sched_thread_number(thread->thread_id);
}

static kstatus_t request_lock(uint32_t *lock, uint32_t ticks) {
  *lock |= BH_LOCK_WAITERS;
  bh_lock_request_t request = {.version = BH_LOCK_ABI_VERSION, .struct_size = sizeof(request),
      .address = (uintptr_t)lock, .expected = *lock, .ticks = ticks};
  return user_thread_lock_word(g_program, (uintptr_t)&request);
}

/* As the library does: without the kernel if the lock is free */
static void take(bh_thread_t *thread, uint32_t *lock) {
  assert(*lock == 0U);
  become(thread);
  *lock = number_of(thread);
}

static jmp_buf g_asleep;
static void leave_the_waiting_one(void) { longjmp(g_asleep, 1); }

/* The thread asks for a lock that another one has, and sleeps */
static void wait_for(bh_thread_t *thread, uint32_t *lock) {
  become(thread);
  g_after_switch = leave_the_waiting_one;
  if (setjmp(g_asleep) == 0) {
    (void)request_lock(lock, BH_WAIT_FOREVER);
    assert(!"it does not wait");
  }
  assert(thread->state == THREAD_STATE_BLOCKED && thread->wait_kind == THREAD_WAIT_LOCK);
}

static kstatus_t unlock(bh_thread_t *thread, uint32_t *lock) {
  become(thread);
  return user_thread_unlock_word(g_program, (uintptr_t)lock);
}

static void assert_has(const bh_thread_t *thread, const uint32_t *lock) {
  assert((*lock & BH_LOCK_HOLDER) == number_of(thread));
  assert(thread->wait_kind == THREAD_WAIT_NONE && thread->wait_status == K_OK);
}

static void end_thread(bh_thread_t *thread) {
  const uint64_t tid = thread->thread_id;
  g_cpu = thread->owner_cpu;
  assert(sched_terminate_tid(tid) == K_OK);
  run_all(8U);
  assert(!sched_find_thread_by_id(tid));
  g_cpu = 0U;
}

/* The picture of the documentation */
static void test_nobody_in_between_delays_it(void) {
  begin();
  bh_thread_t *low = add_thread(8U);
  take(low, &g_locks[0]);
  bh_thread_t *medium = add_thread(12U);
  bh_thread_t *high = add_thread(20U);
  wait_for(high, &g_locks[0]);
  assert(low->priority == 20U && low->base_priority == 8U);

  /* The one that lends its priority also lends the right to the objects for real-time threads. */
  bh_thread_t *background = add_thread(4U);
  g_locks[1] = number_of(background);
  assert(!sched_is_above_background(background));
  bh_thread_t *waits = add_thread(20U);
  wait_for(waits, &g_locks[1]);
  assert(sched_is_above_background(background));
  assert(unlock(background, &g_locks[1]) == K_OK && !sched_is_above_background(background));
  end_thread(waits);
  end_thread(background);
  become(low);
  assert(sched_current_thread() == low && medium->state == THREAD_STATE_READY);
  compute_for(5U);
  assert(sched_current_thread() == low);

  assert(user_thread_unlock_word(g_program, (uintptr_t)&g_locks[0]) == K_OK);
  assert_has(high, &g_locks[0]);
  assert(low->priority == 8U && sched_current_thread() == high); /* at once, not at a tick */
  assert(unlock(high, &g_locks[0]) == K_OK && g_locks[0] == 0U);
}

static void test_who_gets_it(void) {
  begin();
  bh_thread_t *holder = add_thread(8U);
  bh_thread_t *first = add_thread(10U), *second = add_thread(15U), *third = add_thread(15U);
  take(holder, &g_locks[0]);
  wait_for(first, &g_locks[0]);
  assert(holder->priority == 10U);
  wait_for(second, &g_locks[0]);
  wait_for(third, &g_locks[0]);
  assert(holder->priority == 15U);
  assert(unlock(holder, &g_locks[0]) == K_OK && holder->priority == 8U);
  assert_has(second, &g_locks[0]);
  assert(second->lock_raise == 15U && (g_locks[0] & BH_LOCK_WAITERS) != 0U);

  /* The others now wait for the new holder. */
  bh_thread_t *fourth = add_thread(20U);
  wait_for(fourth, &g_locks[0]);
  assert(second->priority == 20U && holder->priority == 8U);
  assert(unlock(second, &g_locks[0]) == K_OK && second->priority == 15U);
  assert_has(fourth, &g_locks[0]);
  assert(unlock(fourth, &g_locks[0]) == K_OK && fourth->priority == 20U);
  assert_has(third, &g_locks[0]);
  assert(unlock(third, &g_locks[0]) == K_OK);
  assert_has(first, &g_locks[0]);
  assert(unlock(first, &g_locks[0]) == K_OK && g_locks[0] == 0U);
  assert(unlock(first, &g_locks[0]) == K_ERR_BAD_STATE);
}

static void test_several_locks(void) {
  begin();
  bh_thread_t *holder = add_thread(8U);
  bh_thread_t *one = add_thread(15U), *two = add_thread(20U);
  take(holder, &g_locks[0]);
  take(holder, &g_locks[1]);
  wait_for(one, &g_locks[0]);
  wait_for(two, &g_locks[1]);
  assert(holder->priority == 20U);
  assert(unlock(holder, &g_locks[1]) == K_OK && holder->priority == 15U);
  /* A new priority of its own does not take away what it has from the lock. */
  assert(sched_set_priority(holder->thread_id, 10U) == 0 && holder->priority == 15U);
  assert(sched_set_priority(holder->thread_id, 17U) == 0 && holder->priority == 17U);
  assert(sched_set_priority(holder->thread_id, 9U) == 0 && holder->priority == 15U);
  assert(unlock(holder, &g_locks[0]) == K_OK && holder->priority == 9U);
  assert_has(one, &g_locks[0]);
  assert_has(two, &g_locks[1]);
}

static void test_chain_and_circle(void) {
  begin();
  bh_thread_t *a = add_thread(8U), *b = add_thread(10U), *c = add_thread(12U), *d = add_thread(20U);
  take(a, &g_locks[0]);
  take(b, &g_locks[1]);
  take(c, &g_locks[2]);
  wait_for(b, &g_locks[0]);
  wait_for(c, &g_locks[1]);
  assert(a->priority == 12U && b->priority == 12U);
  wait_for(d, &g_locks[2]);
  assert(a->priority == 20U && b->priority == 20U && c->priority == 20U);

  become(a);
  assert(request_lock(&g_locks[2], 0U) == K_ERR_INVALID_ARG); /* c waits for b, and b for a */
  assert(request_lock(&g_locks[0], 0U) == K_ERR_INVALID_ARG);
  assert(a->wait_kind == THREAD_WAIT_NONE && a->priority == 20U);

  assert(unlock(a, &g_locks[0]) == K_OK && a->priority == 8U);
  assert_has(b, &g_locks[0]);
  assert(b->priority == 20U && unlock(b, &g_locks[1]) == K_OK);
  assert_has(c, &g_locks[1]);
  assert(b->priority == 10U && c->priority == 20U);
  assert(unlock(c, &g_locks[2]) == K_OK && c->priority == 12U);
  assert_has(d, &g_locks[2]);
}

static bh_thread_t *g_waits;
static void let_time_pass(void) {
  for (uint32_t i = 0; i < 6U; ++i) {
    g_now += BH_KTIME_NS_PER_MS;
    tick(0U);
  }
  become(g_waits);
}

static bh_thread_t *g_holds;
static uint64_t g_chosen;
static void choose_and_let_time_pass(void) {
  become(g_holds);
  g_chosen = thread_lock_choose(g_program, (uintptr_t)&g_locks[0]);
  let_time_pass(); /* a wait with a limit wakes up by itself */
}
static void now_give_it(void) {
  assert(g_waits->wait_given && g_waits->wait_kind == THREAD_WAIT_LOCK);
  become(g_holds);
  assert(thread_lock_give(g_program, (uintptr_t)&g_locks[0], g_chosen, K_OK));
  become(g_waits);
}
static void choose_then_give(void) {
  choose_and_let_time_pass();
  g_after_switch = now_give_it;
}

static void test_time_limit(void) {
  begin();
  bh_thread_t *a = add_thread(8U), *b = add_thread(10U), *c = add_thread(20U);
  take(a, &g_locks[0]);
  take(b, &g_locks[1]);
  wait_for(b, &g_locks[0]);
  become(c);
  g_waits = c;
  g_after_switch = let_time_pass;
  assert(request_lock(&g_locks[1], 3U) == K_ERR_TIMEOUT);
  assert(a->priority == 10U && b->priority == 10U && c->wait_kind == THREAD_WAIT_NONE);
  assert(a->lock_raise == 10U && b->lock_raise == 0U);

  /* The word stays as it was, and the next unlock finds nobody */
  assert((g_locks[1] & BH_LOCK_WAITERS) != 0U);

  /* Who is about to get the lock does not give up any more */
  begin();
  g_holds = add_thread(8U);
  g_waits = add_thread(20U);
  take(g_holds, &g_locks[0]);
  become(g_waits);
  g_after_switch = choose_then_give;
  assert(request_lock(&g_locks[0], 3U) == K_OK);
  assert(!g_waits->wait_given);
}

static void notify_it(void) {
  thread_notify(g_waits);
  become(g_waits);
}

static void test_interrupted(void) {
  begin();
  bh_thread_t *a = add_thread(8U);
  g_waits = add_thread(20U);
  take(a, &g_locks[0]);
  become(g_waits);
  g_after_switch = notify_it;
  assert(request_lock(&g_locks[0], BH_WAIT_FOREVER) == K_ERR_INTERRUPTED);
  assert(a->priority == 8U);
}

static void test_threads_that_end(void) {
  begin();
  bh_thread_t *holder = add_thread(8U), *one = add_thread(15U), *two = add_thread(20U);
  bh_thread_t *runs = add_thread(5U);
  take(holder, &g_locks[0]);
  wait_for(one, &g_locks[0]);
  wait_for(two, &g_locks[0]);
  end_thread(two);
  assert(holder->priority == 15U);

  /* Nobody knows whether what the lock protects is complete */
  end_thread(holder);
  assert(one->wait_kind == THREAD_WAIT_NONE && one->wait_status == K_ERR_BAD_STATE);
  become(runs);
  assert(request_lock(&g_locks[0], 0U) == K_ERR_BAD_STATE);
  assert(runs->wait_kind == THREAD_WAIT_NONE);

  /* One that was to get the lock, and ended before that */
  begin();
  holder = add_thread(8U), one = add_thread(15U), two = add_thread(20U);
  take(holder, &g_locks[0]);
  wait_for(one, &g_locks[0]);
  wait_for(two, &g_locks[0]);
  const uint64_t chosen = thread_lock_choose(g_program, (uintptr_t)&g_locks[0]);
  assert(chosen == two->thread_id);
  end_thread(two);
  assert(!thread_lock_give(g_program, (uintptr_t)&g_locks[0], chosen, K_OK));
  assert(unlock(holder, &g_locks[0]) == K_OK);
  assert_has(one, &g_locks[0]);
}

static void free_the_lock(void) { g_locks[0] = 0U; }
static void unlock_meanwhile(void) {
  assert(unlock(g_holds, &g_locks[0]) == K_OK);
  become(g_waits);
}

static void comes_to_wait(void) {
  wait_for(g_waits, &g_locks[0]);
  become(g_holds);
}
static bh_thread_t *g_other;
static void other_comes(void) {
  wait_for(g_other, &g_locks[0]);
  assert(g_holds->priority == 12U); /* not more because of one that may not wait at all */
  g_locks[0] = number_of(g_holds);
  become(g_waits);
}

static void test_word_changes_meanwhile(void) {
  begin();
  g_holds = add_thread(8U), g_other = add_thread(12U), g_waits = add_thread(20U);
  take(g_holds, &g_locks[0]);
  become(g_waits);
  g_before_read = other_comes;
  assert(request_lock(&g_locks[0], 0U) == K_ERR_AGAIN && g_holds->priority == 12U);

  begin();
  g_holds = add_thread(8U);
  g_waits = add_thread(20U);
  take(g_holds, &g_locks[0]);
  become(g_waits);
  g_before_read = free_the_lock;
  assert(request_lock(&g_locks[0], 0U) == K_ERR_AGAIN);
  assert(g_holds->priority == 8U && g_waits->wait_kind == THREAD_WAIT_NONE);

  /* The holder finds it before it has looked at the word: it gets the lock. */
  take(g_holds, &g_locks[0]);
  become(g_waits);
  g_before_read = unlock_meanwhile;
  assert(request_lock(&g_locks[0], 0U) == K_OK);
  assert_has(g_waits, &g_locks[0]);
  assert(unlock(g_waits, &g_locks[0]) == K_OK && g_locks[0] == 0U);

  /* Who comes after the holder has looked for others is told to look again. */
  take(g_holds, &g_locks[0]);
  g_before_write = comes_to_wait;
  assert(user_thread_unlock_word(g_program, (uintptr_t)&g_locks[0]) == K_OK && g_locks[0] == 0U);
  assert(g_holds->priority == 8U);
  assert(g_waits->wait_kind == THREAD_WAIT_NONE && g_waits->wait_status == K_ERR_AGAIN);

  /* Nobody gets a lock that the kernel cannot write. */
  begin();
  bh_thread_t *holder = add_thread(8U), *one = add_thread(20U);
  take(holder, &g_locks[0]);
  wait_for(one, &g_locks[0]);
  g_no_writes = true;
  assert(unlock(holder, &g_locks[0]) == K_ERR_FAULT);
  g_no_writes = false;
  assert(one->wait_kind == THREAD_WAIT_NONE && one->wait_status == K_ERR_FAULT);
  assert(holder->priority == 8U && (g_locks[0] & BH_LOCK_HOLDER) == number_of(holder));
}

/* Two threads that both look for the other one's lock are a circle only once both have found it
 * taken. A third one that comes in between must not follow them forever. */
static bh_thread_t *g_third;
static void third_comes(void) {
  become(g_third);
  g_after_switch = leave_the_waiting_one;
  if (setjmp(g_asleep) == 0) (void)request_lock(&g_locks[1], BH_WAIT_FOREVER);
  become(g_waits);
}
static void test_third_one_during_a_circle(void) {
  begin();
  bh_thread_t *a = add_thread(8U), *b = add_thread(10U);
  g_third = add_thread(20U);
  take(a, &g_locks[0]);
  take(b, &g_locks[1]);
  wait_for(a, &g_locks[1]);
  g_waits = b;
  become(b);
  g_before_read = third_comes;
  assert(request_lock(&g_locks[0], BH_WAIT_FOREVER) == K_ERR_INVALID_ARG);
  assert(b->priority == 20U && b->wait_kind == THREAD_WAIT_NONE);
}

static void test_bad_requests(void) {
  begin();
  bh_thread_t *a = add_thread(8U);
  become(a);
  bh_lock_request_t request = {.version = BH_LOCK_ABI_VERSION, .struct_size = sizeof(request)};
  assert(user_thread_lock_word(g_program, (uintptr_t)&request) == K_OK);
  assert(request.number == number_of(a) && (request.number & ~BH_LOCK_HOLDER) == 0U);
  assert(user_thread_lock_word(g_program, (uintptr_t)&request) == K_OK);
  const bh_lock_request_t good = {.version = BH_LOCK_ABI_VERSION, .struct_size = sizeof(good),
      .address = (uintptr_t)&g_locks[0], .expected = BH_LOCK_WAITERS | 5U};
  for (uint32_t i = 0; i < 6U; ++i) {
    request = good;
    if (i == 0U) request.version++;
    if (i == 1U) request.struct_size--;
    if (i == 2U) request.address++;
    if (i == 3U) request.expected = 5U;
    if (i == 4U) request.number = 1U;
    if (i == 5U) request.reserved = 1U;
    assert(user_thread_lock_word(g_program, (uintptr_t)&request) == K_ERR_INVALID_ARG);
  }
  assert(user_thread_unlock_word(g_program, 0U) == K_ERR_INVALID_ARG);

  /* A thread of another program is not a holder here. */
  bh_process_t *other = process_create("other");
  bh_thread_t *stranger = thread_of(other);
  g_locks[0] = number_of(stranger);
  assert(request_lock(&g_locks[0], 0U) == K_ERR_BAD_STATE);
  assert(stranger->priority == stranger->base_priority);
  assert(sched_find_thread_number(other, number_of(stranger)) == stranger->thread_id);
  assert(sched_find_thread_number(other, number_of(stranger) + (1U << SCHED_THREAD_PLACE_BITS)) == 0U);
}

static void test_holder_on_another_cpu(void) {
#if MAX_SUPPORTED_CORES > 1
  begin();
  bh_thread_t *holder = add_thread(4U), *waits = add_thread(20U);
  assert(sched_set_affinity(holder->thread_id, 2U) == 0);
  run_all(10U);
  assert_settled_on(holder, 1U);
  /* What the lock adds does not make a CPU for background work refuse the thread. */
  g_best_effort_cpu = 1U;
  g_cpu = 1U;
  become(holder);
  g_locks[0] = number_of(holder);
  wait_for(waits, &g_locks[0]);
  assert(holder->priority == 4U); /* only its own CPU changes it */
  run_all(2U);
  assert(holder->priority == 20U && holder->owner_cpu == 1U);
  assert(rq_of(1U)->current_thread == holder);
  assert(unlock(holder, &g_locks[0]) == K_OK && holder->priority == 4U);
  run_all(2U);
  assert(waits->owner_cpu == 0U && rq_of(0U)->current_thread == waits);
  assert_has(waits, &g_locks[0]);
  g_best_effort_cpu = UINT32_MAX;

  /* The queue of its CPU follows */
  begin();
  holder = add_thread(4U), waits = add_thread(20U);
  bh_thread_t *medium = add_thread(12U);
  g_locks[0] = number_of(holder);
  assert(sched_set_affinity(holder->thread_id, 2U) == 0);
  assert(sched_set_affinity(medium->thread_id, 2U) == 0);
  run_all(10U);
  compute_for(2U);
  assert(rq_of(1U)->current_thread == medium && holder->state == THREAD_STATE_READY);
  wait_for(waits, &g_locks[0]);
  compute_for(2U);
  assert(rq_of(1U)->current_thread == holder);
#endif
}

int main(void) {
  test_nobody_in_between_delays_it();
  test_who_gets_it();
  test_several_locks();
  test_chain_and_circle();
  test_time_limit();
  test_interrupted();
  test_threads_that_end();
  test_word_changes_meanwhile();
  test_third_one_during_a_circle();
  test_bad_requests();
  test_holder_on_another_cpu();
  puts("scheduler locks: OK");
  return 0;
}
