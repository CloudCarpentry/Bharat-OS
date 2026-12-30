#include "sched/sched.h"
#include "sched/sched_invariants.h"
#include "sched_internal.h"
#include "panic.h"

thread_slot_t *sched_find_thread_slot_by_tid_local(sched_rq_t *rq, uint64_t tid) {
  uint16_t home_core = bh_tid_home_core(tid);
  uint16_t slot_idx = bh_tid_slot(tid);
  if (!sched_core_id_valid(home_core) || !rq || rq != &g_cpu_locals[home_core].runqueue) {
    return NULL;
  }
  if (slot_idx < SCHED_MAX_THREADS) {
    thread_slot_t *slots = (thread_slot_t *)rq->threads;
    if (slots && slots[slot_idx].in_use && slots[slot_idx].thread.thread_id == tid) {
      return &slots[slot_idx];
    }
  } else if (slot_idx >= SCHED_MAX_THREADS && slot_idx < SCHED_MAX_THREADS + 2U) {
    thread_slot_t *slots = (thread_slot_t *)rq->bootstrap_threads;
    uint32_t b_idx = slot_idx - SCHED_MAX_THREADS;
    if (slots && slots[b_idx].in_use && slots[b_idx].thread.thread_id == tid) {
      return &slots[b_idx];
    }
  }
  return NULL;
}

thread_slot_t *sched_find_thread_slot_by_tid(uint64_t tid) {
  uint16_t home_core = bh_tid_home_core(tid);
  if (!sched_core_id_valid(home_core)) {
    return NULL;
  }
  sched_rq_t *rq = &g_cpu_locals[home_core].runqueue;
  return sched_find_thread_slot_by_tid_local(rq, tid);
}

uint64_t sched_find_thread_number(const bh_process_t *process, uint32_t number) {
  const uint32_t slot = number & ((1U << SCHED_THREAD_SLOT_BITS) - 1U);
  const uint32_t core = (number >> SCHED_THREAD_SLOT_BITS) & ((1U << SCHED_CPU_BITS) - 1U);
  if (!sched_core_id_valid(core) || slot >= SCHED_MAX_THREADS) {
    return 0U;
  }
  const thread_slot_t *slots = (const thread_slot_t *)g_cpu_locals[core].runqueue.threads;
  if (!slots || slots[slot].in_use == 0U || slots[slot].thread.process != process) {
    return 0U;
  }
  const uint64_t tid = slots[slot].thread.thread_id;
  return sched_thread_number(tid) == number ? tid : 0U;
}

thread_slot_t *sched_find_free_thread_slot(void) {
  uint32_t current_core = sched_current_core_or_panic();
  sched_rq_t *rq = &g_cpu_locals[current_core].runqueue;

  if (rq->free_thread_head == UINT32_MAX) {
    return NULL;
  }
  uint32_t idx = rq->free_thread_head;
  thread_slot_t *slots = (thread_slot_t *)rq->threads;
  rq->free_thread_head = slots[idx].next_free;
  return &slots[idx];
}

process_slot_t *sched_find_free_process_slot(void) {
  uint32_t current_core = sched_current_core_or_panic();
  sched_rq_t *rq = &g_cpu_locals[current_core].runqueue;

  if (rq->free_process_head == UINT32_MAX) {
    return NULL;
  }
  uint32_t idx = rq->free_process_head;
  process_slot_t *slots = (process_slot_t *)rq->processes;
  rq->free_process_head = slots[idx].next_free;
  return &slots[idx];
}

void sched_sleep_enqueue(thread_slot_t *slot, uint32_t core_id) {
  if (!slot || !sched_core_id_valid(core_id) || slot->is_sleeping != 0U || slot->is_blocked != 0U) {
    return;
  }
  uint32_t current_core = sched_current_core_or_panic();
  if (core_id != current_core || slot->thread.owner_cpu != current_core) {
    kernel_panic("sched_sleep_enqueue: core ownership violation");
  }
  list_add(&slot->wait_node, &g_cpu_locals[core_id].runqueue.sleeping_list);
  slot->is_sleeping = 1U;
}

void sched_sleep_dequeue(thread_slot_t *slot) {
  if (!slot || slot->is_sleeping == 0U) {
    return;
  }
  list_del(&slot->wait_node);
  list_init(&slot->wait_node);
  slot->is_sleeping = 0U;
}

void sched_block_enqueue(thread_slot_t *slot, uint32_t core_id) {
  if (!slot || !sched_core_id_valid(core_id) || slot->is_sleeping != 0U || slot->is_blocked != 0U) {
    return;
  }
  uint32_t current_core = sched_current_core_or_panic();
  if (core_id != current_core || slot->thread.owner_cpu != current_core) {
    kernel_panic("sched_block_enqueue: core ownership violation");
  }
  list_add(&slot->wait_node, &g_cpu_locals[core_id].runqueue.blocked_list);
  slot->is_blocked = 1U;
}

void sched_block_dequeue(thread_slot_t *slot) {
  if (!slot || slot->is_blocked == 0U) {
    return;
  }
  list_del(&slot->wait_node);
  list_init(&slot->wait_node);
  slot->is_blocked = 0U;
}

void sched_detach_thread_from_queues(thread_slot_t *slot) {
  if (!slot) {
    return;
  }
  bh_thread_t *thread = &slot->thread;
  uint32_t current_core = sched_current_core_or_panic();

  // Assert local ownership and local runqueue
  if (thread->owner_cpu != current_core &&
      thread->owner_state != THREAD_OWNER_REMOTE_PENDING) {
      kernel_panic("sched_detach_thread_from_queues failed: not local owner");
  }

  sched_rq_t *rq = sched_local_rq();
  sched_assert_local_rq(rq);

  hal_irq_state_t irq_state = hal_irq_save_disable();

  sched_rq_remove(thread);
  sched_validate_rq(rq);
  if (slot->is_sleeping != 0U) {
    sched_sleep_dequeue(slot);
  }
  if (slot->is_blocked != 0U) {
    sched_block_dequeue(slot);
  }

  hal_irq_restore(irq_state);
}

int sched_enqueue_reap(thread_slot_t *slot) {
  if (!slot || slot->is_bootstrap != 0U) {
    return -1;
  }

  uint16_t home_core = bh_tid_home_core(slot->thread.thread_id);
  uint16_t slot_idx = bh_tid_slot(slot->thread.thread_id);
  if (!sched_core_id_valid(home_core) || slot_idx >= SCHED_MAX_THREADS) {
    return -1;
  }

  sched_rq_t *rq = &g_cpu_locals[home_core].runqueue;
  thread_slot_t *slots = (thread_slot_t *)rq->threads;
  if (!slots || &slots[slot_idx] != slot) {
    return -1;
  }

  spin_lock(&rq->lock);
  if (slot->reap_pending == 0U) {
    slot->reap_pending = 1U;
    slot->reap_next = UINT32_MAX;
    if (rq->reap_tail == UINT32_MAX) {
      rq->reap_head = slot_idx;
      rq->reap_tail = slot_idx;
    } else {
      slots[rq->reap_tail].reap_next = slot_idx;
      rq->reap_tail = slot_idx;
    }
  }
  spin_unlock(&rq->lock);
  return 0;
}

/* Gives a terminated thread back to its home CPU, which owns the slot and stack.
 * After this the owner must not touch the thread. */
static bool sched_return_to_home(thread_slot_t *slot) {
  bh_thread_t *thread = &slot->thread;
  uint32_t core = sched_current_core_or_panic();
  uint32_t home = thread->home_core_id;
  sched_remote_cmd_t *cmd = NULL;

  if (home != core) {
    cmd = sched_allocate_outbound_cmd();
    if (!cmd) {
      return false;
    }
  }

  sched_idle_leave_space(core);

  /* The entity is freed below, so its context goes back to the slot. */
  sched_entity_t *entity = sched_find_entity_by_thread(thread);
  if (entity) {
    if (thread->cpu_context == &entity->context) {
      slot->context = entity->context;
      thread->cpu_context = &slot->context;
    }
    sched_free_entity(core, entity);
  }
  __atomic_store_n(&thread->owner_state, THREAD_OWNER_NONE, __ATOMIC_RELEASE);
  __atomic_store_n(&thread->owner_cpu, home, __ATOMIC_RELEASE);

  if (home == core) {
    (void)sched_enqueue_reap(slot);
    return true;
  }

  cmd->type = SCHED_REMOTE_REAP;
  cmd->source_cpu = core;
  cmd->target_cpu = home;
  cmd->thread_id = thread->thread_id;
  cmd->expected_thread_generation = thread->sched_generation;
  if (sched_remote_submit(home, cmd) != K_OK) {
    __atomic_store_n(&thread->owner_cpu, core, __ATOMIC_RELEASE);
    sched_remote_cmd_release(cmd);
    return false;
  }
  return true;
}

void sched_retire_thread(thread_slot_t *slot) {
  list_add(&slot->wait_node, &sched_local_rq()->retired_list);
}

/* Runs on a later pass through the scheduler, when this CPU has left the stacks of
 * the threads on the list. A thread that cannot be returned now stays queued. */
void sched_flush_retired_threads(void) {
  list_head_t *head = &sched_local_rq()->retired_list;
  while (!list_empty(head)) {
    thread_slot_t *slot =
        (thread_slot_t *)(void *)((char *)head->prev - offsetof(thread_slot_t, wait_node));
    list_del(&slot->wait_node);
    list_init(&slot->wait_node);
    if (!sched_return_to_home(slot)) {
      sched_retire_thread(slot);
      return;
    }
  }
}

void sched_reap_terminated_threads(void) {
  sched_flush_retired_threads();

  uint32_t current_core = sched_current_core_or_panic();
  sched_rq_t *rq = &g_cpu_locals[current_core].runqueue;

  while (1) {
    thread_slot_t *slot = NULL;

    spin_lock(&rq->lock);
    if (rq->reap_head != UINT32_MAX) {
      uint32_t idx = rq->reap_head;
      slot = &((thread_slot_t*)rq->threads)[idx];
      rq->reap_head = slot->reap_next;
      if (rq->reap_head == UINT32_MAX) {
        rq->reap_tail = UINT32_MAX;
      }
      slot->reap_next = UINT32_MAX;
      slot->reap_pending = 0U;
    }
    spin_unlock(&rq->lock);

    if (!slot) {
      break;
    }
    (void)thread_destroy(&slot->thread);
  }
}
