/* How the threads of sched_lock_threads.h take, wait for and free their locks. Include it once. */
#ifndef SCHED_LOCK_CALLS_H
#define SCHED_LOCK_CALLS_H

#include "sched_lock_threads.h"

#include <bharat/uapi/bootstrap/service_launch.h>

#include "process/user_thread.h"
#include "trap/syscall_status.h"

/* The threads compute, and only interrupts stop them */
static inline void compute_for(uint32_t ms) {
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

static kstatus_t request_lock(uint32_t *lock, uint32_t ticks) {
  *lock |= BH_LOCK_WAITERS;
  bh_lock_request_t request = {.version = BH_LOCK_ABI_VERSION, .struct_size = sizeof(request),
      .address = (uintptr_t)lock, .expected = *lock, .ticks = ticks};
  return user_thread_lock_word(g_program, (uintptr_t)&request);
}

/* As the library does: without the kernel if the lock is free */
static inline void take(bh_thread_t *thread, uint32_t *lock) {
  assert(*lock == 0U);
  become(thread);
  *lock = number_of(thread);
}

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

#endif
