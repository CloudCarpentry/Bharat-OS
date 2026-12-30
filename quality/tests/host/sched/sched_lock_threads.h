/* A program with locks, and the threads that use them, for the tests of locks that know their
 * holder. Include it once. */
#ifndef SCHED_LOCK_THREADS_H
#define SCHED_LOCK_THREADS_H

#include "sched_host_cpus.h"

#include "arch/user_entry.h"
#include "syscall/usercopy.h"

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

static uint32_t number_of(const bh_thread_t *thread) {
  return sched_thread_number(thread->thread_id);
}

static jmp_buf g_asleep;
static void leave_the_waiting_one(void) { longjmp(g_asleep, 1); }

static void end_thread(bh_thread_t *thread) {
  const uint64_t tid = thread->thread_id;
  g_cpu = thread->owner_cpu;
  assert(sched_terminate_tid(tid) == K_OK);
  run_all(8U);
  assert(!sched_find_thread_by_id(tid));
  g_cpu = 0U;
}

#endif
