/* Locks with priority inheritance of a Linux program, with the real scheduler */
#include "sched/sched_lock_threads.h"

#include "linux_errno.h"
#include "linux_futex.h"
#include "linux_signal.h"
#include "linux_thread.h"
#include "mm/user_range.h"
#include "process/user_thread.h"
#include "trap/user_word.h"

#define FIRST_NUMBER 0x70U /* of the program, and so of its first thread */

/* --- The memory of the program --- */
static void (*g_before_change)(void); /* runs once, before the kernel changes the word */
static bool g_read_only;
static uint32_t g_faults, g_disturbed, g_changes;

kstatus_t mm_user_range_validate_current(uintptr_t address, size_t size, uint32_t access) {
  assert(size == sizeof(uint32_t) && access == (BH_USER_ACCESS_READ | BH_USER_ACCESS_WRITE));
  return g_read_only && address != 0U ? K_ERR_DENIED : K_OK;
}
kstatus_t arch_user_word_replace_nofault(uint32_t *word, uint32_t *expected, uint32_t value) {
  if (g_before_change) {
    void (*const hook)(void) = g_before_change;
    g_before_change = NULL;
    hook();
  }
  if (g_faults != 0U) {
    --g_faults;
    return K_ERR_FAULT;
  }
  if (g_disturbed != 0U) {
    --g_disturbed;
    return K_ERR_AGAIN;
  }
  ++g_changes;
  return __atomic_compare_exchange_n(word, expected, value, false, __ATOMIC_SEQ_CST,
                                     __ATOMIC_SEQ_CST) ? K_OK : K_ERR_AGAIN;
}

/* --- linux_thread.c and linux_signal.c --- */
static bh_thread_t *g_first;
static bool g_signal_waits;
static linux_repeat_t g_repeat;

long linux_number_of(const bh_process_t *process, uint64_t thread_id) {
  assert(process == g_program);
  return g_first && g_first->thread_id == thread_id ? (long)FIRST_NUMBER
                                                    : (long)sched_thread_number(thread_id);
}
long linux_thread_number(const bh_thread_t *thread) {
  return linux_number_of(thread->process, thread->thread_id);
}
uint64_t linux_find_thread(const bh_process_t *process, long number) {
  if (number == (long)FIRST_NUMBER) return g_first ? g_first->thread_id : 0U;
  return sched_find_thread_number(process, (uint32_t)number);
}
long linux_read_time(const bh_syscall_ctx_t *ctx, uintptr_t address, uint64_t *ns) {
  (void)ctx; (void)address; (void)ns;
  abort();
}
bool linux_signal_waits(void) { return g_signal_waits; }
bool linux_sleep_or_signal(uint64_t until) { (void)until; abort(); }
uint64_t linux_call_end(const bh_syscall_ctx_t *ctx, uint64_t end) { (void)ctx; return end; }
long linux_interrupted_until(bh_syscall_ctx_t *ctx, uint64_t end) { (void)ctx; (void)end; abort(); }
long linux_interrupted(bh_syscall_ctx_t *ctx, linux_repeat_t repeat) {
  (void)ctx;
  g_repeat = repeat;
  return -LINUX_EINTR;
}

/* --- The program --- */
static void begin_linux(void) {
  begin();
  g_first = NULL;
  g_before_change = NULL;
  g_read_only = g_signal_waits = false;
  g_faults = g_disturbed = 0U;
  g_repeat = LINUX_REPEAT_NOT;
}

static long futex(uint32_t operation, uint32_t *lock) {
  bh_syscall_ctx_t ctx = {.thread = sched_current_thread(), .process = g_program,
                          .regs.arg = {(uintptr_t)lock, operation | FUTEX_PRIVATE_FLAG}};
  return (long)linux_futex_dispatch(&ctx).value;
}

static long lock_as(bh_thread_t *thread, uint32_t *lock) {
  become(thread);
  return futex(FUTEX_LOCK_PI, lock);
}
static long unlock_as(bh_thread_t *thread, uint32_t *lock) {
  become(thread);
  return futex(FUTEX_UNLOCK_PI, lock);
}

/* Asks for a lock that another thread has, and sleeps */
static void wait_for(bh_thread_t *thread, uint32_t *lock) {
  become(thread);
  g_after_switch = leave_the_waiting_one;
  if (setjmp(g_asleep) == 0) {
    (void)futex(FUTEX_LOCK_PI, lock);
    assert(!"it does not wait");
  }
  assert(thread->state == THREAD_STATE_BLOCKED && thread->wait_kind == THREAD_WAIT_LOCK);
  assert((*lock & FUTEX_WAITERS) != 0U);
}

static uint32_t linux_number(const bh_thread_t *thread) {
  return (uint32_t)linux_thread_number(thread);
}

static void test_priority_goes_to_the_holder(void) {
  begin_linux();
  bh_thread_t *low = add_thread(8U);
  g_first = low; /* its number in the word is that of the program */
  assert(lock_as(low, &g_locks[0]) == 0 && g_locks[0] == FIRST_NUMBER);
  (void)add_thread(12U);
  bh_thread_t *high = add_thread(20U), *next = add_thread(15U);
  wait_for(next, &g_locks[0]);
  assert(low->priority == 15U);
  wait_for(high, &g_locks[0]);
  assert(low->priority == 20U && low->base_priority == 8U);

  assert(unlock_as(low, &g_locks[0]) == 0 && low->priority == 8U);
  assert(g_locks[0] == (linux_number(high) | FUTEX_WAITERS) && high->wait_status == K_OK);
  assert(sched_current_thread() == high);
  /* The first thread can be the one that gets it */
  wait_for(low, &g_locks[0]);
  assert(unlock_as(high, &g_locks[0]) == 0 && g_locks[0] == (linux_number(next) | FUTEX_WAITERS));
  assert(unlock_as(next, &g_locks[0]) == 0 && g_locks[0] == (FIRST_NUMBER | FUTEX_WAITERS));
  assert(unlock_as(low, &g_locks[0]) == 0 && g_locks[0] == 0U);
}

static void test_answers(void) {
  begin_linux();
  bh_thread_t *a = add_thread(8U), *b = add_thread(10U);
  assert(lock_as(a, &g_locks[0]) == 0);
  assert(futex(FUTEX_LOCK_PI, &g_locks[0]) == -LINUX_EDEADLK);
  assert(futex(FUTEX_TRYLOCK_PI, &g_locks[0]) == -LINUX_EDEADLK);
  become(b);
  assert(futex(FUTEX_TRYLOCK_PI, &g_locks[0]) == -LINUX_EAGAIN && g_locks[0] == linux_number(a));
  assert(futex(FUTEX_UNLOCK_PI, &g_locks[0]) == -LINUX_EPERM);
  assert(futex(FUTEX_TRYLOCK_PI, &g_locks[1]) == 0 && g_locks[1] == linux_number(b));

  /* b waits for a, which then asks for the lock of b */
  wait_for(b, &g_locks[0]);
  assert(lock_as(a, &g_locks[1]) == -LINUX_EDEADLK && a->priority == 10U);

  /* No such thread, and bits that a C library may have left there */
  g_locks[2] = FUTEX_TID_MASK - 1U;
  assert(futex(FUTEX_TRYLOCK_PI, &g_locks[2]) == -LINUX_ESRCH);
  assert(futex(FUTEX_LOCK_PI, &g_locks[2]) == -LINUX_ESRCH);
  g_locks[2] = FUTEX_WAITERS | FUTEX_OWNER_DIED;
  assert(futex(FUTEX_LOCK_PI, &g_locks[2]) == 0);
  assert(g_locks[2] == (FUTEX_OWNER_DIED | linux_number(a)));

  /* The kernel does not know the time of day */
  bh_syscall_ctx_t ctx = {.thread = a, .process = g_program,
                          .regs.arg = {(uintptr_t)&g_locks[3], FUTEX_LOCK_PI, 0U, 0x1000U}};
  assert((long)linux_futex_dispatch(&ctx).value == -LINUX_ENOSYS && g_locks[3] == 0U);
}

static bh_thread_t *g_holds, *g_waits;
static uint32_t g_taken_by;
static void holder_frees_it(void) { g_locks[0] = 0U; }
static void other_takes_it(void) { g_locks[0] = g_taken_by; }

static void unlock_it(void) {
  assert(unlock_as(g_holds, &g_locks[0]) == 0);
  become(g_waits);
}
static void then_unlock(void) { g_before_read = unlock_it; }

/* What programs on other CPUs do between two steps of the kernel */
static void test_word_changes_meanwhile(void) {
  begin_linux();
  g_holds = add_thread(8U), g_waits = add_thread(20U);
  assert(lock_as(g_holds, &g_locks[0]) == 0);
  become(g_waits);
  g_before_change = holder_frees_it; /* must not become a free lock with FUTEX_WAITERS */
  assert(futex(FUTEX_LOCK_PI, &g_locks[0]) == 0 && g_locks[0] == linux_number(g_waits));
  assert(g_holds->priority == 8U);

  g_locks[0] = 0U;
  g_taken_by = linux_number(g_holds);
  g_before_change = other_takes_it;
  become(g_waits);
  assert(futex(FUTEX_TRYLOCK_PI, &g_locks[0]) == -LINUX_EAGAIN && g_locks[0] == g_taken_by);

  /* The holder frees it after the kernel has noted that somebody waits, but before it looks */
  begin_linux();
  g_holds = add_thread(8U), g_waits = add_thread(20U);
  assert(lock_as(g_holds, &g_locks[0]) == 0);
  become(g_waits);
  g_before_change = then_unlock;
  assert(futex(FUTEX_LOCK_PI, &g_locks[0]) == 0);
  assert(g_locks[0] == (linux_number(g_waits) | FUTEX_WAITERS) && g_holds->priority == 8U);

  /* The exclusive access of ARM and RISC-V can fail for no reason */
  g_locks[1] = 0U;
  g_disturbed = 5U;
  assert(futex(FUTEX_LOCK_PI, &g_locks[1]) == 0 && g_disturbed == 0U);
  g_disturbed = 5U;
  assert(futex(FUTEX_UNLOCK_PI, &g_locks[1]) == 0 && g_locks[1] == 0U);
}

static void then_free_it(void) { g_before_read = holder_frees_it; }
static void somebody_comes(void) {
  wait_for(g_waits, &g_locks[0]);
  become(g_holds);
}
static void chosen_one_ends(void) {
  end_thread(g_waits);
  become(g_holds);
}

static void test_unlock_and_bad_programs(void) {
  begin_linux();
  bh_thread_t *a = add_thread(8U), *b = add_thread(20U);
  g_holds = a, g_waits = b;
  assert(lock_as(a, &g_locks[0]) == 0);
  g_before_change = somebody_comes; /* too late to be chosen, so it has to look again */
  assert(futex(FUTEX_UNLOCK_PI, &g_locks[0]) == 0 && g_locks[0] == 0U);
  assert(b->wait_kind == THREAD_WAIT_NONE && b->wait_status == K_ERR_AGAIN);

  /* The one that gets the lock ends just then */
  bh_thread_t *next = add_thread(10U);
  g_waits = add_thread(21U);
  assert(lock_as(a, &g_locks[0]) == 0);
  wait_for(next, &g_locks[0]);
  wait_for(g_waits, &g_locks[0]);
  become(a);
  g_before_change = chosen_one_ends;
  assert(futex(FUTEX_UNLOCK_PI, &g_locks[0]) == 0);
  assert(g_locks[0] == (linux_number(next) | FUTEX_WAITERS) && next->wait_status == K_OK);
  assert(unlock_as(next, &g_locks[0]) == 0 && g_locks[0] == 0U);

  /* The holder has freed the lock and ended */
  become(a);
  g_locks[0] = FUTEX_TID_MASK - 1U;
  g_before_read = then_free_it;
  assert(futex(FUTEX_TRYLOCK_PI, &g_locks[0]) == 0 && g_locks[0] == linux_number(a));
  g_locks[0] = 0U;

  /* The program gives the word another holder while the kernel passes the lock on */
  assert(lock_as(a, &g_locks[0]) == 0);
  wait_for(b, &g_locks[0]);
  become(a);
  g_taken_by = 0x123U;
  g_before_change = other_takes_it;
  assert(futex(FUTEX_UNLOCK_PI, &g_locks[0]) == -LINUX_EINVAL && g_locks[0] == 0x123U);
  assert(b->wait_kind == THREAD_WAIT_NONE && b->wait_status == K_ERR_AGAIN && a->priority == 8U);

  /* Or disturbs it without end. The CPU must not stay in the kernel. */
  g_locks[1] = 0U;
  g_disturbed = UINT32_MAX;
  g_signal_waits = true;
  assert(lock_as(a, &g_locks[1]) == -LINUX_EINTR && g_repeat == LINUX_REPEAT_ALWAYS);
  g_locks[1] = linux_number(a);
  assert(unlock_as(a, &g_locks[1]) == -LINUX_EINVAL);
}

static void notify_it(void) {
  thread_notify(g_waits);
  become(g_waits);
}

static void test_signals(void) {
  begin_linux();
  g_holds = add_thread(8U), g_waits = add_thread(20U);
  assert(lock_as(g_holds, &g_locks[0]) == 0);
  become(g_waits);
  g_signal_waits = true;
  g_after_switch = notify_it;
  assert(futex(FUTEX_LOCK_PI, &g_locks[0]) == -LINUX_EINTR && g_repeat == LINUX_REPEAT_ALWAYS);
  assert(g_holds->priority == 8U && g_waits->wait_kind == THREAD_WAIT_NONE);
}

/* The threads that waited take over one after the other, and those that come later are told */
static void end_the_holder(void) {
  end_thread(g_holds);
  become(g_waits);
}
static void test_holder_ends(void) {
  begin_linux();
  g_holds = add_thread(8U), g_waits = add_thread(20U);
  assert(lock_as(g_holds, &g_locks[0]) == 0);
  bh_thread_t *late = add_thread(9U);
  become(g_waits);
  g_after_switch = end_the_holder;
  assert(futex(FUTEX_LOCK_PI, &g_locks[0]) == 0);
  assert(g_locks[0] == (linux_number(g_waits) | FUTEX_WAITERS | FUTEX_OWNER_DIED));
  wait_for(late, &g_locks[0]);
  assert(unlock_as(g_waits, &g_locks[0]) == 0);
  assert(g_locks[0] == (linux_number(late) | FUTEX_WAITERS));

  const uint32_t gone = linux_number(g_waits);
  end_thread(g_waits);
  g_locks[1] = gone;
  assert(lock_as(late, &g_locks[1]) == -LINUX_ESRCH);
}

static void test_memory(void) {
  begin_linux();
  bh_thread_t *a = add_thread(8U);
  g_read_only = true;
  assert(lock_as(a, &g_locks[0]) == -LINUX_EFAULT && g_locks[0] == 0U);
  g_locks[0] = linux_number(a);
  assert(futex(FUTEX_UNLOCK_PI, &g_locks[0]) == -LINUX_EFAULT);
  g_read_only = false;
  g_locks[0] = 0U;
  g_faults = 1U;
  assert(futex(FUTEX_LOCK_PI, &g_locks[0]) == -LINUX_EFAULT && g_locks[0] == 0U);
  uint32_t expected = 0U;
  assert(user_word_replace((uintptr_t)&g_locks[0] + 1U, &expected, 1U) == K_ERR_INVALID_ARG);
  assert(user_word_replace(0U, &expected, 1U) == K_ERR_INVALID_ARG);

  /* Away from home a page can go between the check and the change, so that is repeated there */
  a->kernel_work = true;
  a->home_core_id = 1U;
  g_faults = 1U;
  assert(sched_kernel_work_is_away());
  g_after_switch = leave_the_waiting_one;
  if (setjmp(g_asleep) == 0) {
    (void)user_word_replace((uintptr_t)&g_locks[0], &expected, 1U);
    assert(!"it does not go home");
  }
  assert(g_faults == 0U && g_locks[0] == 0U);
}

int main(void) {
  test_priority_goes_to_the_holder();
  test_answers();
  test_word_changes_meanwhile();
  test_unlock_and_bad_programs();
  test_signals();
  test_holder_ends();
  test_memory();
  puts("Linux locks: OK");
  return 0;
}
