#include "sched_lock_calls.h"

/* One thread at a time changes the regions of a program, and may pause meanwhile */

static address_space_t g_memory;

static uint32_t begin_as(bh_thread_t *thread) {
  become(thread);
  const uint32_t begun = aspace_begin_change(&g_memory);
  assert(begun != 0U && g_memory.changer == thread && thread->long_work);
  return begun;
}

static void wait_to_begin(bh_thread_t *thread) {
  become(thread);
  g_after_switch = leave_the_waiting_one;
  if (setjmp(g_asleep) == 0) {
    (void)aspace_begin_change(&g_memory);
    assert(!"it does not wait");
  }
  assert(thread->state == THREAD_STATE_BLOCKED && g_memory.changer != thread);
}

static void end_as(bh_thread_t *thread, uint32_t begun) {
  become(thread);
  aspace_end_change(&g_memory, begun);
  assert(g_memory.changer != thread && !thread->long_work);
}

static void test_alone(void) {
  begin();
  bh_thread_t *one = add_thread(8U);
  aspace_wait_for_change(&g_memory);
  const uint32_t begun = begin_as(one);
  aspace_wait_for_change(&g_memory); /* not for itself */
  const uint32_t part = aspace_begin_change(&g_memory);
  aspace_end_change(&g_memory, part);
  assert(part == 0U && g_memory.changer == one && one->long_work);
  end_as(one, begun);
  assert(!g_memory.change_awaited);
}

/* Who waits is not delayed by threads in between */
static void test_waiting_lends_the_priority(void) {
  begin();
  bh_thread_t *low = add_thread(8U);
  const uint32_t begun = begin_as(low);
  bh_thread_t *high = add_thread(20U);
  wait_to_begin(high);
  assert(low->priority == 20U && low->base_priority == 8U);
  bh_thread_t *medium = add_thread(12U);
  become(low);
  sched_pause_long_work();
  assert(sched_current_thread() == low && medium->state == THREAD_STATE_READY);

  aspace_end_change(&g_memory, begun);
  assert(sched_current_thread() == high && low->priority == 8U); /* at once */
  assert(!g_memory.changer && !g_memory.change_awaited);
}

/* Also for threads that wait for a lock that the waiting one has */
static void test_chain(void) {
  begin();
  bh_thread_t *low = add_thread(8U), *medium = add_thread(12U), *high = add_thread(20U);
  take(medium, &g_locks[0]);
  const uint32_t begun = begin_as(low);
  wait_to_begin(medium);
  assert(low->priority == 12U);
  wait_for(high, &g_locks[0]);
  assert(low->priority == 20U && medium->priority == 20U);
  aspace_end_change(&g_memory, begun);
  assert(sched_current_thread() == low || sched_current_thread() == medium);
  assert(low->priority == 8U && medium->priority == 20U);
}

/* A thread that is ended while it changes the memory completes that */
static void test_ended_meanwhile(void) {
  begin();
  bh_thread_t *low = add_thread(8U);
  become(low);
  assert(sched_begin_kernel_work() == K_OK);
  const uint32_t begun = begin_as(low);
  bh_thread_t *high = add_thread(20U);
  become(high);
  (void)sched_terminate_tid(low->thread_id);
  assert(low->state == THREAD_STATE_READY && g_memory.changer == low);
  end_as(low, begun);
  assert(low->terminate_pending);
}

/* A signal ends every wait for a lock, but the change still has to wait */
static uint32_t g_sleeps;
static bh_thread_t *g_low;
static uint32_t g_begun;
static void low_ends_it(void) {
  ++g_sleeps;
  assert(sched_current_thread() == g_low);
  aspace_end_change(&g_memory, g_begun);
}
static void test_with_a_signal(void) {
  begin();
  g_low = add_thread(8U);
  g_begun = begin_as(g_low);
  bh_thread_t *high = add_thread(20U);
  become(high);
  __atomic_store_n(&high->notice, true, __ATOMIC_RELEASE);
  g_sleeps = 0U;
  g_after_switch = low_ends_it;
  assert(aspace_begin_change(&g_memory) != 0U);
  assert(g_sleeps == 1U && g_memory.changer != NULL);
  g_memory.changer = NULL;
}

int main(void) {
  test_alone();
  test_waiting_lends_the_priority();
  test_chain();
  test_ended_meanwhile();
  test_with_a_signal();
  puts("test_aspace_change passed");
  return 0;
}
