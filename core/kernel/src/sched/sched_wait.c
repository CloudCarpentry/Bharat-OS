#include "sched/sched.h"
#include "sched_internal.h"
#include "spinlock.h"
#include "time/ktime.h"

void sched_wait_queue_init(wait_queue_t* queue) {
  if (queue) {
    queue->head = NULL;
    queue->tail = NULL;
  }
}

void sched_wait_queue_enqueue(wait_queue_t* queue, bh_thread_t* thread) {
  if (!queue || !thread) {
    return;
  }

  thread->next_waiter = NULL;

  if (!queue->tail) {
    queue->head = thread;
    queue->tail = thread;
  } else {
    queue->tail->next_waiter = thread;
    queue->tail = thread;
  }
}

bh_thread_t* sched_wait_queue_dequeue(wait_queue_t* queue) {
  if (!queue || !queue->head) {
    return NULL;
  }

  bh_thread_t* thread = queue->head;
  // Skip any threads that were already woken up by timeout (state != BLOCKED)
  // or that had their next_waiter cleared by the timeout sweep.
  while (thread && thread->state != THREAD_STATE_BLOCKED) {
      thread = thread->next_waiter;
      queue->head = thread;
  }

  if (!queue->head) {
    queue->tail = NULL;
    return NULL;
  }

  thread = queue->head;
  queue->head = thread->next_waiter;
  if (!queue->head) {
    queue->tail = NULL;
  }

  thread->next_waiter = NULL;
  return thread;
}

void sched_block(void) {
  uint32_t core = sched_current_core_or_panic();
  sched_rq_t *rq = sched_local_rq();
  bh_thread_t *current = rq->current_thread;
  if (current) {
    current->state = THREAD_STATE_BLOCKED;
    if (current->sched_ctx && current->sched_ctx->deg) {
        deg_block_member(current, 0);
    }

    if (current->ipc_deadline_ticks > 0) {
      thread_slot_t *slot = sched_find_thread_slot_by_tid(current->thread_id);
      if (slot) {
        sched_block_enqueue(slot, core);
      }
    }

    /* Preserve the outgoing context until sched_switch_to saves it. Returning
     * here while still executing the blocked thread loses process identity and
     * makes a second IPC operation fail instead of waiting for its receiver. */
    sched_reschedule();
  }
}

void sched_sleep(uint64_t millis) {
  uint32_t core = sched_current_core_or_panic();
  sched_rq_t *rq = sched_local_rq();
  bh_thread_t *current = rq->current_thread;
  if (!current || current == rq->idle_thread) {
    return;
  }

  /* The slot belongs to the CPU that created the thread, maybe not this one. */
  thread_slot_t *slot = sched_find_thread_slot_by_tid(current->thread_id);
  if (!slot) {
    return;
  }

  current->wake_deadline_ms = rq->total_ticks + millis;
  current->state = THREAD_STATE_SLEEPING;
  sched_sleep_enqueue(slot, core);
  /* As in sched_block(): stay current until sched_switch_to() saves the context,
   * or the thread wakes with stale registers. */
  sched_reschedule();
}

/* Asks the CPU that has the thread. wait_number: 0, or the only wait that this may end. */
static int sched_wake_remote(const bh_thread_t *thread, uint32_t priority, uint32_t wait_number) {
  const uint32_t owner = __atomic_load_n(&thread->owner_cpu, __ATOMIC_ACQUIRE);
  sched_remote_cmd_t *cmd = sched_allocate_outbound_cmd();
  if (!cmd) {
    return K_ERR_NO_RESOURCES;
  }

  cmd->type = SCHED_REMOTE_WAKE;
  cmd->source_cpu = sched_current_core_or_panic();
  cmd->target_cpu = owner;
  cmd->thread_id = thread->thread_id;
  cmd->expected_thread_generation = thread->sched_generation;
  cmd->flags = wait_number;
  cmd->priority = priority;
  cmd->state = SCHED_REMOTE_CMD_PENDING;

  kstatus_t status = sched_remote_submit(owner, cmd);
  if (status != K_OK) {
    sched_remote_cmd_release(cmd);
    return status;
  }
  return 0;
}

int sched_wake_tid_with_priority(uint64_t tid, uint32_t priority) {
  bh_thread_t *thread = sched_find_thread_by_id(tid);
  if (!thread) return -1;

  uint32_t current_core = sched_current_core_or_panic();
  uint32_t owner = __atomic_load_n(&thread->owner_cpu, __ATOMIC_ACQUIRE);

  if (owner != current_core) {
    return sched_wake_remote(thread, priority, 0U);
  }

  // Local wakeup
  if (priority <= SCHED_MAX_PRIORITY && priority > thread->priority) {
    thread->priority = priority;
  }

  thread_slot_t *slot = sched_find_thread_slot_by_tid(thread->thread_id);
  if (!slot) {
    return -1;
  }

  if (thread->state == THREAD_STATE_SLEEPING || thread->state == THREAD_STATE_BLOCKED) {
    thread->state = THREAD_STATE_READY;
    thread->wake_deadline_ms = 0U;
    if (slot->is_sleeping != 0U) {
      sched_sleep_dequeue(slot);
    }
    if (slot->is_blocked != 0U) {
      sched_block_dequeue(slot);
    }
    (void)sched_enqueue(thread, thread->bound_core_id);
  }
  return 0;
}

int sched_wake_tid(uint64_t tid) {
  return sched_wake_tid_with_priority(tid, SCHED_MAX_PRIORITY + 1U);
}

kstatus_t sched_start_prepared(const bh_thread_t *thread) {
  if (sched_cpu_is_silent(__atomic_load_n(&thread->owner_cpu, __ATOMIC_ACQUIRE))) {
    return K_ERR_DEV_OFFLINE;
  }
  return (kstatus_t)sched_wake_tid(thread->thread_id);
}

void sched_wakeup_with_priority(bh_thread_t *thread, uint32_t wakeup_priority) {
  if (thread) {
    sched_wake_tid_with_priority(thread->thread_id, wakeup_priority);
  }
}

void sched_wakeup(bh_thread_t *thread) {
  if (thread) {
    sched_wake_tid(thread->thread_id);
  }
}

#define WAIT_BUCKETS 64U

static wait_bucket_t g_wait_buckets[WAIT_BUCKETS];
/* How many wait for a shared word, because the end of a capability has to look for them. The
 * CPU on which that happens sees its own threads, and no others are meant. */
static uint32_t g_shared_waits;

uint32_t wait_bucket_of(const bh_process_t *process, uint64_t key) {
  /* Words are next to each other, and a program has its stacks far apart */
  const uint32_t low = (uint32_t)(key >> 2U) ^ (uint32_t)(key >> 12U);
  const uint32_t program = process ? (uint32_t)process->process_id * 0x9E3779B1U : 0U;
  return ((low * 0x9E3779B1U) ^ program) >> 26U;
}
_Static_assert(WAIT_BUCKETS == 1U << (32U - 26U), "the hash gives a bucket");

wait_bucket_t *wait_bucket_lock(uint32_t number) {
  wait_bucket_t *bucket = &g_wait_buckets[number];
  spin_lock(&bucket->lock);
  if (!bucket->threads.next) {
    list_init(&bucket->threads);
  }
  return bucket;
}

/* The bucket of a thread, which may be moved until the lock is taken */
static wait_bucket_t *wait_bucket_lock_of(const bh_thread_t *thread) {
  for (;;) {
    const uint32_t number = __atomic_load_n(&thread->wait_bucket, __ATOMIC_RELAXED);
    wait_bucket_t *bucket = wait_bucket_lock(number);
    if (number == __atomic_load_n(&thread->wait_bucket, __ATOMIC_RELAXED)) {
      return bucket;
    }
    spin_unlock(&bucket->lock);
  }
}

/* With the lock of the bucket held */
static void wait_add(wait_bucket_t *bucket, bh_thread_t *thread, uint64_t key) {
  thread->wait_key = key;
  __atomic_store_n(&thread->wait_bucket, (uint32_t)(bucket - g_wait_buckets), __ATOMIC_RELAXED);
  list_add_tail(&thread->wait_link, &bucket->threads);
}

void wait_end(bh_thread_t *thread) {
  list_del(&thread->wait_link);
  if (thread->wait_kind == THREAD_WAIT_SHARED_WORD) {
    (void)__atomic_fetch_sub(&g_shared_waits, 1U, __ATOMIC_RELAXED);
  }
  thread->wait_kind = THREAD_WAIT_NONE;
}

bh_thread_t *wait_next(const wait_bucket_t *bucket, const list_head_t *link) {
  link = link->next;
  return link == &bucket->threads
             ? NULL
             : (bh_thread_t *)(uintptr_t)((uintptr_t)link - offsetof(bh_thread_t, wait_link));
}

/* The next thread after link that waits for this, or NULL */
static bh_thread_t *wait_find(const wait_bucket_t *bucket, const list_head_t *link,
                              const bh_process_t *process, thread_wait_kind_t kind, uint64_t key,
                              uint32_t bits) {
  for (bh_thread_t *thread = wait_next(bucket, link); thread;
       thread = wait_next(bucket, &thread->wait_link)) {
    if ((!process || thread->process == process) && thread->wait_kind == kind && thread->wait_key == key &&
        (thread->wait_bits & bits) != 0U) {
      return thread;
    }
  }
  return NULL;
}

void wait_begin_in(wait_bucket_t *bucket, bh_thread_t *thread, thread_wait_kind_t kind,
                   uint64_t key, uint32_t bits) {
  thread->wait_kind = kind;
  thread->wait_bits = bits;
  thread->wait_interrupted = false;
  if (++thread->wait_number == 0U) {
    thread->wait_number = 1U; /* 0 is any wake-up */
  }
  wait_add(bucket, thread, key);
}

static void wait_begin(const bh_process_t *process, thread_wait_kind_t kind, uint64_t key,
                       uint32_t bits) {
  wait_bucket_t *bucket = wait_bucket_lock(wait_bucket_of(process, key));
  wait_begin_in(bucket, sched_current_thread(), kind, key, bits);
  spin_unlock(&bucket->lock);
}

void thread_wait_begin(thread_wait_kind_t kind, uint64_t key, uint32_t bits) {
  wait_begin(kind == THREAD_WAIT_SOURCE ? NULL : sched_current_thread()->process, kind, key, bits);
}

void thread_wait_begin_shared(uint64_t key, const void *table, uint32_t cap_id) {
  bh_thread_t *thread = sched_current_thread();
  thread->wait_table = table;
  thread->wait_cap = cap_id;
  (void)__atomic_fetch_add(&g_shared_waits, 1U, __ATOMIC_RELAXED);
  wait_begin(NULL, THREAD_WAIT_SHARED_WORD, key, UINT32_MAX);
}

static bool is_given_lock(const bh_thread_t *thread) {
  return thread->wait_kind == THREAD_WAIT_LOCK && thread->wait_given;
}

/* Returns whether the thread still waited, and for nothing that it is about to get */
static bool wait_give_up(bh_thread_t *thread, bool has_ended) {
  wait_bucket_t *bucket = wait_bucket_lock_of(thread);
  const bool waited =
      thread->wait_kind != THREAD_WAIT_NONE && (has_ended || !is_given_lock(thread));
  if (waited) {
    wait_end(thread);
  }
  spin_unlock(&bucket->lock);
  return waited;
}

bool thread_wait_cancel(void) {
  bh_thread_t *thread = sched_current_thread();
  return !wait_give_up(thread, false) && !thread->wait_interrupted;
}

void thread_wait_forget(bh_thread_t *thread) {
  const bool for_lock = thread->wait_kind == THREAD_WAIT_LOCK;
  if (wait_give_up(thread, true) && for_lock) {
    thread_lock_waiter_ended(thread);
  }
}

/* The other waits are parts of kernel work that has to be completed. Call it with the lock of
 * the bucket held. */
static bool wait_interrupt(bh_thread_t *thread) {
  if (thread->wait_kind != THREAD_WAIT_WORD && thread->wait_kind != THREAD_WAIT_SOURCE &&
      (thread->wait_kind != THREAD_WAIT_LOCK || thread->wait_given)) {
    return false;
  }
  thread->wait_interrupted = true;
  wait_end(thread);
  return true;
}

static kstatus_t wait_result(const bh_thread_t *thread) {
  return thread->wait_interrupted ? K_ERR_INTERRUPTED : K_OK;
}

/* Who wakes the thread sees that it is asleep, or the thread sees here that it was woken. The
 * thread cannot run elsewhere before sched_reschedule() has left it, and a CPU looks at
 * requests from others only there. */
static bool wait_may_sleep(bh_thread_t *thread) {
  wait_bucket_t *bucket = wait_bucket_lock_of(thread);
  if (__atomic_load_n(&thread->notice, __ATOMIC_ACQUIRE)) {
    (void)wait_interrupt(thread);
  }
  thread->wait_asleep = thread->wait_kind != THREAD_WAIT_NONE;
  spin_unlock(&bucket->lock);
  return thread->wait_asleep;
}

kstatus_t thread_wait_finish(uint64_t ticks) {
  bh_thread_t *thread = sched_current_thread();
  const uint64_t start = sched_local_rq()->total_ticks;
  for (;;) {
    const uint64_t passed = sched_local_rq()->total_ticks - start;
    if (ticks != THREAD_WAIT_FOREVER && passed >= ticks) {
      if (wait_give_up(thread, false)) {
        return K_ERR_TIMEOUT;
      }
      ticks = THREAD_WAIT_FOREVER; /* it has ended, or does so in a moment */
    }
    if (!wait_may_sleep(thread)) {
      return wait_result(thread);
    }
    if (ticks == THREAD_WAIT_FOREVER) {
      sched_block();
    } else {
      sched_sleep(ticks - passed);
    }
    thread->wait_asleep = false;
    sched_note_wakeup();
  }
}

int sched_wake_from_wait(uint64_t tid, uint32_t wait_number) {
  bh_thread_t *thread = sched_find_thread_by_id(tid);
  if (!thread) {
    return -1;
  }
  if (__atomic_load_n(&thread->owner_cpu, __ATOMIC_ACQUIRE) != sched_current_core_or_panic()) {
    return sched_wake_remote(thread, SCHED_MAX_PRIORITY + 1U, wait_number);
  }
  thread->turns.woken_by = 0U;
  /* It may have woken by itself, and may even wait again */
  return thread->wait_asleep && thread->wait_number == wait_number ? sched_wake_tid(tid) : 0;
}

void wait_wake(uint64_t tid, uint32_t wait_number) {
  const bh_thread_t *thread;
  while (sched_wake_from_wait(tid, wait_number) == K_ERR_NO_RESOURCES &&
         (thread = sched_find_thread_by_id(tid)) != NULL && !sched_cpu_is_silent(thread->owner_cpu)) {
    /* Too many requests are on their way. This CPU takes the answers here. */
    sched_sleep(1U);
  }
}

/* A thread that waits through the capability, with the lock of its bucket held, or NULL */
static bh_thread_t *wait_find_through(const void *table, uint32_t cap_id,
                                      wait_bucket_t **out_bucket) {
  if (__atomic_load_n(&g_shared_waits, __ATOMIC_RELAXED) == 0U) {
    return NULL;
  }
  for (uint32_t number = 0U; number < WAIT_BUCKETS; ++number) {
    wait_bucket_t *bucket = wait_bucket_lock(number);
    for (bh_thread_t *thread = wait_next(bucket, &bucket->threads); thread;
         thread = wait_next(bucket, &thread->wait_link)) {
      if (thread->wait_kind == THREAD_WAIT_SHARED_WORD && thread->wait_table == table &&
          thread->wait_cap == cap_id) {
        *out_bucket = bucket;
        return thread;
      }
    }
    spin_unlock(&bucket->lock);
  }
  return NULL;
}

bool thread_waits_through(const void *table, uint32_t cap_id) {
  wait_bucket_t *bucket;
  if (!wait_find_through(table, cap_id, &bucket)) {
    return false;
  }
  spin_unlock(&bucket->lock);
  return true;
}

void thread_wait_end_through(const void *table, uint32_t cap_id) {
  wait_bucket_t *bucket;
  bh_thread_t *thread;
  while ((thread = wait_find_through(table, cap_id, &bucket)) != NULL) {
    const uint64_t tid = thread->thread_id;
    const uint32_t wait_number = thread->wait_number;
    const bool asleep = thread->wait_asleep;
    wait_end(thread);
    spin_unlock(&bucket->lock);
    if (asleep) {
      /* A thread sleeps on the CPU where it looked up the capability, which is this one */
      (void)sched_wake_from_wait(tid, wait_number);
    }
  }
}

uint32_t thread_wake(const bh_process_t *process, thread_wait_kind_t kind, uint64_t key,
                     uint32_t bits, uint32_t max) {
  const uint32_t number = wait_bucket_of(process, key);
  uint32_t left = 0U; /* not more than wait now, or threads that come back keep this busy */
  uint32_t woken = 0U;
  do {
    wait_bucket_t *bucket = wait_bucket_lock(number);
    bh_thread_t *thread = wait_find(bucket, &bucket->threads, process, kind, key, bits);
    if (woken == 0U) {
      for (const bh_thread_t *next = thread; next && left < max; ++left) {
        next = wait_find(bucket, &next->wait_link, process, kind, key, bits);
      }
    }
    if (!thread || left == 0U) {
      spin_unlock(&bucket->lock);
      break;
    }
    /* Without the lock the thread may already be gone */
    const uint64_t tid = thread->thread_id;
    const uint32_t wait_number = thread->wait_number;
    const bool asleep = thread->wait_asleep;
    wait_end(thread);
    spin_unlock(&bucket->lock);
    if (asleep) {
      wait_wake(tid, wait_number);
    }
    ++woken;
  } while (woken < left);
  return woken;
}

uint32_t thread_wait_move(const bh_process_t *process, uint64_t from, uint64_t to, uint32_t max) {
  const uint32_t source = wait_bucket_of(process, from);
  const uint32_t target = wait_bucket_of(process, to);
  uint32_t moved = 0U;
  if (from == to) {
    return 0U;
  }
  /* Always in the same order, or two CPUs could wait for each other */
  wait_bucket_t *first = wait_bucket_lock(source < target ? source : target);
  wait_bucket_t *second = source != target ? wait_bucket_lock(source < target ? target : source) : NULL;
  bh_thread_t *thread;
  while (moved < max &&
         (thread = wait_find(&g_wait_buckets[source], &g_wait_buckets[source].threads, process,
                             THREAD_WAIT_WORD, from, UINT32_MAX)) != NULL) {
    list_del(&thread->wait_link);
    wait_add(&g_wait_buckets[target], thread, to);
    ++moved;
  }
  if (second) {
    spin_unlock(&second->lock);
  }
  spin_unlock(&first->lock);
  return moved;
}

void thread_notify(bh_thread_t *thread) {
  const uint64_t tid = thread->thread_id;
  /* Before the lock: a thread that is about to sleep sees this, or is seen here */
  __atomic_store_n(&thread->notice, true, __ATOMIC_SEQ_CST);
  wait_bucket_t *bucket = wait_bucket_lock_of(thread);
  const uint32_t wait_number = thread->wait_number;
  const bool wake = thread->wait_asleep && wait_interrupt(thread);
  spin_unlock(&bucket->lock);
  if (wake) {
    wait_wake(tid, wait_number);
    return;
  }
  /* Its CPU is read after the notice is there. A thread that moves in between looks at the
   * notice when it goes on, wherever that is. */
  const uint32_t owner = __atomic_load_n(&thread->owner_cpu, __ATOMIC_SEQ_CST);
  if (owner != sched_current_core_or_panic()) {
    /* It may compute, and looks when it returns from this interrupt */
    hal_send_ipi_payload(owner, MK_MSG_THREAD_ENQUEUE_REQ);
  }
}

uint64_t sched_ticks_for_ns(uint64_t ns) {
  const uint32_t hz = sched_local_rq()->tick_hz;
  if (hz == 0U) {
    return 1U;
  }
  const uint64_t tick_ns = BH_KTIME_NS_PER_SEC / hz;
  return ns / tick_ns + (ns % tick_ns != 0U ? 2U : 1U);
}
