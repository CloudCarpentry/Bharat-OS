#include "sched/sched.h"
#include "sched_internal.h"
#include "hal/hal.h"

/*
 * Locks that know their holder. The priority of a thread that waits for one also counts for the
 * holder, and for whom that one waits, so that threads in between cannot keep the lock from the
 * waiting one.
 *
 * All threads of a program that wait for such locks are in one bucket of sched_wait.c, whatever
 * the lock. Its lock therefore protects who waits for whom, and the lock_raise of every thread
 * of the program. The CPU that owns a thread is the only one that changes its priority: others
 * send it a command without a value, and it takes the value as it then is.
 */

static wait_bucket_t *lock_bucket(const bh_process_t *process) {
  return wait_bucket_lock(wait_bucket_of(process, 0U));
}

static uint32_t with_raise(const bh_thread_t *thread, uint32_t raise) {
  return raise > thread->base_priority ? raise : thread->base_priority;
}

static uint32_t lock_priority(const bh_thread_t *thread) {
  return with_raise(thread, thread->lock_raise);
}

/* A thread that has not yet looked at the word may have come for nothing. It counts for nobody,
 * and nobody finds a circle through it. */
static bool waits_surely(const bh_thread_t *thread) {
  return thread->wait_kind == THREAD_WAIT_LOCK && !thread->wait_given && thread->wait_sure;
}

/* The next thread after link that waits for this lock, or with 0 for any. Call it, and the next
 * one, with the lock of the bucket held. */
static bh_thread_t *next_waiter(const wait_bucket_t *bucket, const list_head_t *link,
                                const bh_process_t *process, uint64_t address) {
  bh_thread_t *thread = wait_next(bucket, link);
  while (thread && (thread->wait_kind != THREAD_WAIT_LOCK || thread->process != process ||
                    (address != 0U && thread->wait_key != address))) {
    thread = wait_next(bucket, &thread->wait_link);
  }
  return thread;
}

static uint32_t highest_waiter_of(const wait_bucket_t *bucket, const bh_thread_t *holder) {
  uint32_t highest = 0U;
  for (const bh_thread_t *thread = next_waiter(bucket, &bucket->threads, holder->process, 0U);
       thread; thread = next_waiter(bucket, &thread->wait_link, holder->process, 0U)) {
    if (thread->wait_sure && thread->wait_holder == holder->thread_id && lock_priority(thread) > highest) {
      highest = lock_priority(thread);
    }
  }
  return highest;
}

/* On the thread's CPU. The queue depends on the priority. */
static void put_priority(bh_thread_t *thread, uint32_t priority) {
  hal_irq_state_t irq_state = hal_irq_save_disable();
  sched_entity_t *entity = sched_find_entity_by_thread(thread);
  const bool queued = entity && entity->is_on_runqueue != 0U;
  if (queued) {
    sched_rq_remove(thread);
  }
  thread->priority = priority;
  sched_budget_settle_priority(thread);
  if (entity) {
    entity->priority = thread->priority;
    entity->base_priority = thread->base_priority;
  }
  if (queued) {
    (void)sched_enqueue(thread, sched_current_core_or_panic());
  }
  hal_irq_restore(irq_state);
}

/* A command to the CPU that owns the thread */
static int send_to_owner(const bh_thread_t *thread, uint32_t owner, sched_remote_cmd_type_t type,
                         uint32_t priority) {
  sched_remote_cmd_t *cmd = sched_allocate_outbound_cmd();
  if (!cmd) {
    return K_ERR_NO_RESOURCES;
  }
  cmd->type = type;
  cmd->source_cpu = sched_current_core_or_panic();
  cmd->target_cpu = owner;
  cmd->thread_id = thread->thread_id;
  cmd->expected_thread_generation = thread->sched_generation;
  cmd->priority = priority;
  cmd->state = SCHED_REMOTE_CMD_PENDING;
  const kstatus_t status = sched_remote_submit(owner, cmd);
  if (status != K_OK) {
    sched_remote_cmd_release(cmd);
  }
  return status;
}

int sched_take_lock_priority(uint64_t tid) {
  bh_thread_t *thread = sched_find_thread_by_id(tid);
  if (!thread) {
    return 0; /* it has ended */
  }
  const uint32_t owner = __atomic_load_n(&thread->owner_cpu, __ATOMIC_ACQUIRE);
  if (owner != sched_current_core_or_panic()) {
    return send_to_owner(thread, owner, SCHED_REMOTE_LOCK_PRIORITY, 0U);
  }
  const uint32_t priority =
      with_raise(thread, __atomic_load_n(&thread->lock_raise, __ATOMIC_ACQUIRE));
#if SCHED_HAS_LOANS
  if (thread->loan.link.number != 0U || thread->ipc_serves.number != 0U) {
    hal_irq_state_t irq_state = hal_irq_save_disable();
    const bool runs = thread == sched_current_thread();
    if (runs) {
      sched_charge_time(sched_local_rq()); /* who paid until now */
    }
    put_priority(thread, priority); /* also decides whether its own program has time */
    if (runs) {
      sched_budget_set_timer(sched_local_rq());
    }
    hal_irq_restore(irq_state);
    return 0;
  }
#endif
  if (priority != thread->priority) {
    put_priority(thread, priority);
  }
  return 0;
}

#if SCHED_HAS_LOANS
/* If this message is lost, the CPU of the thread finds out when it next counts the thread's time */
void sched_loans_changed(uint64_t tid) { (void)sched_take_lock_priority(tid); }
#endif

/* Who waits for this thread has changed. The change also counts for whom it waits itself. The
 * chain ends, because lock_wait_make_sure() lets nobody wait for itself. */
static void settle(const bh_process_t *process, uint64_t tid) {
  while (tid != 0U) {
    wait_bucket_t *bucket = lock_bucket(process);
    bh_thread_t *thread = sched_find_thread_by_id(tid);
    const uint32_t raise =
        thread && thread->process == process ? highest_waiter_of(bucket, thread) : 0U;
    if (!thread || thread->process != process || raise == thread->lock_raise) {
      spin_unlock(&bucket->lock);
      return;
    }
    const bool other = with_raise(thread, raise) != lock_priority(thread);
    __atomic_store_n(&thread->lock_raise, raise, __ATOMIC_RELEASE);
    const uint64_t next = waits_surely(thread) ? thread->wait_holder : 0U;
    spin_unlock(&bucket->lock);
    if (!other) {
      return;
    }
    /* As with a wake-up, nobody would repeat it */
    while (sched_take_lock_priority(tid) == K_ERR_NO_RESOURCES) {
      thread = sched_find_thread_by_id(tid);
      if (!thread || sched_cpu_is_silent(thread->owner_cpu)) {
        break;
      }
      sched_sleep(1U);
    }
    tid = next;
  }
}

void thread_lock_wait_begin(uint64_t address, uint64_t holder) {
  bh_thread_t *thread = sched_current_thread();
  wait_bucket_t *bucket = lock_bucket(thread->process);
  thread->wait_holder = holder;
  thread->wait_given = false;
  thread->wait_sure = false;
  thread->wait_status = K_OK;
  wait_begin_in(bucket, thread, THREAD_WAIT_LOCK, address, UINT32_MAX);
  spin_unlock(&bucket->lock);
}

/* From here on the wait counts, unless it could never end. Then it is over. */
static kstatus_t lock_wait_make_sure(bh_thread_t *self) {
  wait_bucket_t *bucket = lock_bucket(self->process);
  kstatus_t status = K_OK;
  const bh_thread_t *thread = self;
  self->wait_sure = true;
  while (status == K_OK && waits_surely(thread)) {
    const bh_thread_t *holder = sched_find_thread_by_id(thread->wait_holder);
    if (!holder || holder->process != self->process) {
      /* Others in the chain are told by thread_lock_holder_ended() */
      status = thread == self ? K_ERR_BAD_STATE : K_OK;
      break;
    }
    thread = holder;
    if (thread == self) {
      status = K_ERR_INVALID_ARG;
    }
  }
  if (status != K_OK) {
    wait_end(self);
  }
  spin_unlock(&bucket->lock);
  return status;
}

kstatus_t thread_lock_wait_finish(uint64_t ticks) {
  bh_thread_t *thread = sched_current_thread();
  kstatus_t status = lock_wait_make_sure(thread);
  if (status != K_OK) {
    return status;
  }
  settle(thread->process, thread->wait_holder);
  status = thread_wait_finish(ticks);
  if (status == K_OK) {
    return thread->wait_status;
  }
  settle(thread->process, thread->wait_holder);
  return status;
}

bool thread_lock_wait_cancel(void) { return thread_wait_cancel(); }

uint64_t thread_lock_choose(const bh_process_t *process, uint64_t address) {
  wait_bucket_t *bucket = lock_bucket(process);
  bh_thread_t *chosen = NULL;
  for (bh_thread_t *thread = next_waiter(bucket, &bucket->threads, process, address); thread;
       thread = next_waiter(bucket, &thread->wait_link, process, address)) {
    if (!chosen || lock_priority(thread) > lock_priority(chosen)) {
      chosen = thread; /* the longest wait among equals */
    }
  }
  const uint64_t tid = chosen ? chosen->thread_id : 0U;
  if (chosen) {
    chosen->wait_given = true;
  }
  spin_unlock(&bucket->lock);
  return tid;
}

/* Ends the first wait for the lock that is for this thread, or with 0 for any, and for this
 * holder, or with 0 for any. Returns false if there is none. */
static bool end_one(const bh_process_t *process, uint64_t address, uint64_t tid, uint64_t holder,
                    kstatus_t status, bool passes_on) {
  wait_bucket_t *bucket = lock_bucket(process);
  bh_thread_t *thread = next_waiter(bucket, &bucket->threads, process, address);
  while (thread && ((tid != 0U && thread->thread_id != tid) ||
                    (holder != 0U && thread->wait_holder != holder))) {
    thread = next_waiter(bucket, &thread->wait_link, process, address);
  }
  if (!thread) {
    spin_unlock(&bucket->lock);
    return false;
  }
  const uint64_t ended = thread->thread_id;
  const uint32_t wait_number = thread->wait_number;
  const bool asleep = thread->wait_asleep;
  thread->wait_status = status;
  thread->wait_given = false;
  wait_end(thread);
  if (passes_on) {
    for (bh_thread_t *next = next_waiter(bucket, &bucket->threads, process, address); next;
         next = next_waiter(bucket, &next->wait_link, process, address)) {
      next->wait_holder = ended;
    }
  }
  spin_unlock(&bucket->lock);
  if (passes_on) {
    settle(process, ended);
  }
  if (asleep) {
    wait_wake(ended, wait_number);
  }
  return true;
}

bool thread_lock_give(const bh_process_t *process, uint64_t address, uint64_t tid,
                      kstatus_t status) {
  return end_one(process, address, tid, 0U, status, status == K_OK);
}

void thread_lock_release(const bh_process_t *process, uint64_t address) {
  while (address != 0U && end_one(process, address, 0U, 0U, K_ERR_AGAIN, false)) {
  }
}

void thread_lock_released(void) {
  bh_thread_t *thread = sched_current_thread();
  settle(thread->process, thread->thread_id);
  sched_give_way();
}

void thread_lock_holder_ended(const bh_process_t *process, uint64_t tid) {
  while (end_one(process, 0U, 0U, tid, K_ERR_BAD_STATE, false)) {
  }
}

void thread_lock_waiter_ended(const bh_thread_t *thread) {
  settle(thread->process, thread->wait_holder);
}

int sched_adjust_priority_local(bh_thread_t *thread, uint32_t new_priority) {
  if (!thread) {
    return -1;
  }
  thread->base_priority = new_priority > SCHED_MAX_PRIORITY ? SCHED_MAX_PRIORITY : new_priority;
  put_priority(thread, lock_priority(thread));
  return 0;
}

int sched_set_priority(uint64_t tid, uint32_t priority) {
  bh_thread_t *thread = sched_find_thread_by_id(tid);
  if (!thread) return -1;

  if (priority > SCHED_MAX_PRIORITY) {
    priority = SCHED_MAX_PRIORITY;
  }
  const uint32_t owner = __atomic_load_n(&thread->owner_cpu, __ATOMIC_ACQUIRE);
  if (owner != sched_current_core_or_panic()) {
    return send_to_owner(thread, owner, SCHED_REMOTE_SET_PRIORITY, priority);
  }
  /* Only here, because somebody else may have changed the affinity in the meantime */
  if (!sched_budget_permits(thread->process, thread->affinity_mask, priority)) {
    return K_ERR_DENIED;
  }
  return sched_adjust_priority_local(thread, priority);
}

int sched_set_thread_priority(uint64_t tid, uint32_t new_priority) {
  return sched_set_priority(tid, new_priority);
}

int sched_sys_set_priority(uint64_t tid, uint32_t new_priority) {
#if defined(BHARAT_SCHED_BUDGET_REQUIRED)
  const bh_thread_t *thread = sched_find_thread_by_id(tid);
  if (thread && !sched_budget_permits(thread->process, thread->affinity_mask, new_priority)) {
    return K_ERR_DENIED;
  }
#endif
  return sched_set_priority(tid, new_priority);
}

