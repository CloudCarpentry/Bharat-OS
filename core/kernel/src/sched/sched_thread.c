#include <bharat/uapi/system/intent.h>
#include "lib/base/string.h"
#include "capability/cap_access.h"
#include "hal/hal_timer.h"
#include "ipc_endpoint.h"
#include "mm/aspace.h"
#include "mm/rt_pool.h"
#include "sched/sched.h"
#include "sched/wait_source.h"
#include "sched_internal.h"

bool process_is_here(const bh_process_t *process, uint64_t process_id) {
  const process_slot_t *slots = (const process_slot_t *)sched_local_rq()->processes;
  for (size_t i = 0; i < SCHED_MAX_PROCESSES; ++i) {
    if (&slots[i].process == process) {
      return slots[i].in_use != 0U && process->process_id == process_id;
    }
  }
  return false;
}

kstatus_t process_free_old_space(bh_process_t *process) {
  if (!process->old_space) return K_OK;
  const uint32_t begun = sched_begin_long_work();
  const kstatus_t status = (kstatus_t)aspace_destroy(process->old_space);
  sched_end_long_work(begun);
  if (status == K_OK) process->old_space = NULL;
  return status;
}

/* Every step may be repeated, and the slot stays in use until all are done. More urgent threads
 * may run between two steps. */
static kstatus_t process_finish_steps(process_slot_t *slot) {
  const personality_ops_t *personality = slot->process.personality_ops;
  if (personality && personality->process_ended) personality->process_ended(&slot->process);

  /* Revoke the loader's self-process roots and every derived manager/export
   * handle before the process slot can be reused. All mutations here belong to this
   * core. */
  capability_table_t *table = slot->process.security_sandbox_ctx;
  if (table) {
    for (uint32_t i = 0; i < cap_table_slots(table); ++i) {
      capability_entry_t *entry = cap_table_entry(table, i);
      if (entry->in_use) sched_pause_long_work();
      uint32_t handle = entry->id | (entry->generation << 16);
      if (entry->in_use && entry->type == CAP_TYPE_PROCESS &&
          entry->object_ref == (uint64_t)(uintptr_t)&slot->process) {
        if (cap_table_revoke(table, handle) != 0) return K_ERR_TIMEOUT;
      }
      if (entry->in_use && entry->type == CAP_TYPE_VM_SPACE) {
        /* An address space that the process made and did not destroy. No other process
         * can hold a capability to it, because the type cannot be delegated. */
        address_space_t *space = (address_space_t *)(uintptr_t)entry->object_ref;
        if (space) {
          kstatus_t status = (kstatus_t)aspace_destroy(space);
          if (status != K_OK) return status;
          entry->object_ref = 0U;
        }
        if (cap_table_revoke(table, handle) != 0) return K_ERR_TIMEOUT;
      }
    }
  }

  if (process_free_old_space(&slot->process) != K_OK) return K_ERR_BUSY;
  if (slot->process.addr_space) {
    /* Mappings that hang on capabilities end first, while the space still exists. */
    kstatus_t status = (kstatus_t)aspace_destroy(slot->process.addr_space);
    if (status != K_OK) return status;
    slot->process.addr_space = NULL;
  }

  if (table) {
    kstatus_t status = cap_table_destroy(table);
    if (status != K_OK) return status;
    slot->process.security_sandbox_ctx = NULL;
  }
  rt_pool_end_program(&slot->process);
  sched_budget_end_program(&slot->process);
  mem_account_put(slot->process.account);
  slot->process.account = NULL;
  mem_account_give_object(slot->process.starter, MEM_ACCOUNT_PROCESSES);
  mem_account_put(slot->process.starter);
  slot->process.starter = NULL;

  sched_rq_t *rq = sched_local_rq();
  slot->in_use = 0U;
  slot->ended = false;
  uint32_t idx = (uint32_t)(slot - (process_slot_t*)rq->processes);
  slot->next_free = rq->free_process_head;
  rq->free_process_head = idx;
  return K_OK;
}

static void process_finish(process_slot_t *slot) {
  if (slot->finishing) return; /* the thread that does it only pauses */
  slot->finishing = true;
  (void)process_finish_steps(slot);
  slot->finishing = false;
}

kstatus_t process_destroy(bh_process_t *process) {
  if (!process) {
    return K_ERR_INVALID_ARG;
  }

  sched_rq_t *rq = sched_local_rq();

  process_slot_t *slot = NULL;
  for (size_t i = 0; i < SCHED_MAX_PROCESSES; ++i) {
    process_slot_t *s = &((process_slot_t*)rq->processes)[i];
    if (s->in_use != 0U && &s->process == process) {
      slot = s;
      break;
    }
  }

  if (!slot || slot->ended) {
    return K_ERR_NOT_FOUND;
  }

  /* Drain local terminated thread reap queue before checking for live threads. */
  sched_reap_terminated_threads();

  for (size_t i = 0; i < SCHED_MAX_THREADS; ++i) {
    thread_slot_t *ts = &((thread_slot_t*)rq->threads)[i];
    if (ts->in_use != 0U && ts->thread.process_id == slot->process.process_id) {
      return K_ERR_BUSY;
    }
  }

  /* The caller may lose its own capability to the process in the first step, so it could
   * not ask again if a later one fails. */
  slot->ended = true;
  process_finish(slot);
  return K_OK;
}

/* All CPUs have the same clock, so a rest keeps its meaning on every one. */
static void usage_add_time(sched_usage_t *usage, uint32_t ms, uint64_t steps, uint32_t ms_length) {
  steps += usage->time_rest;
  /* A tick brings a few milliseconds. A 32-bit CPU subtracts them much faster than it divides. */
  for (int i = 0; i < 8 && steps >= ms_length && ms_length != 0U; ++i) {
    steps -= ms_length;
    ++ms;
  }
  if (steps >= ms_length) {
    const uint64_t whole = ms_length != 0U ? steps / ms_length : 0U;
    ms += (uint32_t)whole;
    steps -= whole * ms_length;
  }
  if (ms != 0U) __atomic_store_n(&usage->time_ms, usage->time_ms + ms, __ATOMIC_RELAXED);
  __atomic_store_n(&usage->time_rest, (uint32_t)steps, __ATOMIC_RELAXED);
}

void sched_charge_time(sched_rq_t *rq) {
  if (rq->ms_length == 0U) return;
  const uint64_t now = hal_timer_read_counter();
  if (rq->current_thread && now > rq->charged_until) {
    const uint64_t steps = now - rq->charged_until;
    usage_add_time(&rq->current_thread->usage, 0U, steps, rq->ms_length);
    sched_budget_charge(rq, steps);
  }
  rq->charged_until = now;
}

uint64_t sched_usage_time_us(const sched_usage_t *usage) {
  const uint32_t ms_length = sched_local_rq()->ms_length;
  return (uint64_t)usage->time_ms * 1000U +
         (ms_length != 0U ? (uint64_t)usage->time_rest * 1000U / ms_length : 0U);
}

void sched_usage_add(sched_usage_t *sum, const sched_usage_t *more) {
  /* A thread may be on another CPU, which goes on counting */
  sum->faults += __atomic_load_n(&more->faults, __ATOMIC_RELAXED);
  sum->waits += __atomic_load_n(&more->waits, __ATOMIC_RELAXED);
  sum->preempts += __atomic_load_n(&more->preempts, __ATOMIC_RELAXED);
  sum->moves += __atomic_load_n(&more->moves, __ATOMIC_RELAXED);
  sum->flushes += __atomic_load_n(&more->flushes, __ATOMIC_RELAXED);
  /* If it does so between these two, the sum is less than a millisecond off until the next time */
  usage_add_time(sum, __atomic_load_n(&more->time_ms, __ATOMIC_RELAXED),
                 __atomic_load_n(&more->time_rest, __ATOMIC_RELAXED), sched_local_rq()->ms_length);
}

void process_usage(const bh_process_t *process, sched_usage_t *out) {
  hal_irq_state_t irq_state = hal_irq_save_disable();
  sched_charge_time(sched_local_rq()); /* the caller may ask about itself */
  hal_irq_restore(irq_state);
  *out = process->ended_usage;
  uint32_t cursor = 0U;
  const bh_thread_t *thread;
  while ((thread = process_next_thread(process->process_id, &cursor)) != NULL) {
    sched_usage_add(out, &thread->usage);
  }
}

void sched_finish_ended_processes(void) {
  process_slot_t *slots = (process_slot_t *)sched_local_rq()->processes;
  for (size_t i = 0; i < SCHED_MAX_PROCESSES; ++i) {
    if (slots[i].in_use != 0U && slots[i].ended) {
      process_finish(&slots[i]);
    } else if (slots[i].in_use != 0U &&
               __atomic_load_n(&slots[i].process.ending, __ATOMIC_ACQUIRE)) {
      if (slots[i].process.threads != 0U) (void)process_end_threads(&slots[i].process);
      else if (slots[i].process.unattended) (void)process_destroy(&slots[i].process);
    } else if (slots[i].in_use != 0U) {
      (void)process_free_old_space(&slots[i].process);
    }
  }
}

void process_record_end(bh_process_t *process, process_end_reason_t reason, int32_t status) {
  uint32_t nothing = 0U;
  if (!__atomic_compare_exchange_n(&process->end_recorded, &nothing, 1U, false,
                                   __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) return;
  process->end_reason = reason;
  process->end_status = status;
  __atomic_store_n(&process->end_recorded, 2U, __ATOMIC_RELEASE);
}

process_end_reason_t process_ended_by(const bh_process_t *process, int32_t *status) {
  if (process->threads != 0U || __atomic_load_n(&process->end_recorded, __ATOMIC_ACQUIRE) != 2U)
    return PROCESS_RUNS;
  *status = process->end_status;
  return (process_end_reason_t)process->end_reason;
}

bh_process_t *process_next(uint32_t *cursor) {
  process_slot_t *slots = (process_slot_t *)sched_local_rq()->processes;
  while (*cursor < SCHED_MAX_PROCESSES) {
    process_slot_t *slot = &slots[(*cursor)++];
    if (slot->in_use != 0U && !slot->ended) return &slot->process;
  }
  return NULL;
}

bh_thread_t *process_next_thread(uint64_t process_id, uint32_t *cursor) {
  thread_slot_t *slots = (thread_slot_t *)sched_local_rq()->threads;
  while (*cursor < SCHED_MAX_THREADS) {
    thread_slot_t *slot = &slots[(*cursor)++];
    if (slot->in_use != 0U && slot->thread.process_id == process_id) {
      return &slot->thread;
    }
  }
  return NULL;
}

kstatus_t process_end_thread(bh_thread_t *thread) {
  const uint64_t thread_id = thread->thread_id;
  if (__atomic_load_n(&thread->owner_cpu, __ATOMIC_ACQUIRE) == sched_current_core_or_panic() &&
      thread->state == THREAD_STATE_BLOCKED) {
    ipc_endpoint_cancel_all_for_thread(thread, IPC_ERR_CANCELLED);
    if (!sched_thread_exists(thread_id)) return K_OK;
  }
  return sched_terminate_tid(thread_id);
}

kstatus_t process_end_threads(bh_process_t *process) {
  /* A cancelled wait may let another thread run, which may reap the process. */
  const uint64_t process_id = process->process_id;
  const bh_thread_t *self = sched_current_thread();
  kstatus_t result = K_OK;
  uint32_t cursor = 0U;
  bh_thread_t *thread;

  __atomic_store_n(&process->ending, true, __ATOMIC_RELEASE);
  while ((thread = process_next_thread(process_id, &cursor)) != NULL) {
    if (thread == self) continue;
    const kstatus_t status = process_end_thread(thread);
    if (status != K_OK) result = status;
  }
  return result;
}

kstatus_t thread_destroy(bh_thread_t *thread) {
  // Reaper-only contract:
  // - call only from deferred reap context, never inline on the running thread.
  // - never destroy while executing on the victim thread's stack.
  if (!thread) {
    return K_ERR_INVALID_ARG;
  }
  if (thread == sched_current_thread()) {
    return K_ERR_BAD_STATE;
  }

  sched_rq_t *rq = sched_local_rq();
  thread_slot_t *slot = sched_find_thread_slot_by_tid_local(rq, thread->thread_id);
  if (!slot) {
    return K_ERR_BAD_THREAD;
  }

  // Prevent race with background reaper or other cores
  hal_irq_state_t irq_state = hal_irq_save_disable();
  
  spin_lock(&rq->lock);
  
  if (slot->reap_pending != 0U) {
      // Thread is already being reaped, let the reaper finish it
      spin_unlock(&rq->lock);
      hal_irq_restore(irq_state);
      return K_OK;
  }
  
  slot->reap_pending = 1U; // Mark as pending so reaper doesn't touch it
  spin_unlock(&rq->lock);

  sched_detach_thread_from_queues(slot);

  sched_entity_t *entity = sched_find_entity_by_thread(thread);
  if (entity) {
    sched_free_entity(thread->owner_cpu, entity);
  }

  if (thread->process) {
    bh_process_t *owner = thread->process;
    if (owner->main_thread == thread) owner->main_thread = NULL;
    sched_usage_add(&owner->ended_usage, &thread->usage);
    if (--owner->threads == 0U) {
      /* The program ends with its last thread */
      __atomic_store_n(&owner->ending, true, __ATOMIC_RELEASE);
      process_record_end(owner, PROCESS_EXITED, owner->first_thread_status);
    }
  }

  thread_wait_forget(thread);
  wait_set_forget(thread);
#if defined(BHARAT_IPC_URGENT_REQUESTS)
  ipc_endpoint_give_place_on(thread);
#endif
#if SCHED_HAS_LOANS
  ipc_endpoint_call_end(thread);
#endif

  // Clean up architecture extended state
  arch_ext_state_thread_destroy(thread);

  if (thread->capability_list) {
    cap_table_destroy(thread->capability_list);
    thread->capability_list = NULL;
  }

  if (thread->kernel_stack) {
    void *stack_ptr = (void*)(uintptr_t)thread->kernel_stack;
    thread->kernel_stack = 0U; // Clear first to prevent double-free if re-entered
    kfree(stack_ptr);
    mem_account_uncharge(thread->stack_account, KERNEL_STACK_SIZE);
    mem_account_give_object(thread->stack_account, MEM_ACCOUNT_THREADS);
    mem_account_put(thread->stack_account);
    thread->stack_account = NULL;
  }

  // Final slot reclamation
  bh_process_t *process = thread->process;
  const uint64_t thread_id = thread->thread_id;
  spin_lock(&rq->lock);
  slot->in_use = 0U;
  slot->reap_pending = 0U;

  if (!slot->is_bootstrap) {
    uint32_t idx = (uint32_t)(slot - (thread_slot_t*)rq->threads);
    slot->next_free = rq->free_thread_head;
    rq->free_thread_head = idx;
  }
  spin_unlock(&rq->lock);

  if (process) {
    /* Whoever waits for its end may now use its stack */
    (void)thread_wake(process, THREAD_WAIT_END, thread_id, UINT32_MAX, UINT32_MAX);
    thread_lock_holder_ended(process, thread_id);
    if (process->threads == 0U) {
      const personality_ops_t *personality = process->personality_ops;
      if (personality && personality->threads_ended) personality->threads_ended(process);
      if (process->exit_endpoint != 0U) ipc_endpoint_notify(process->exit_endpoint);
      if (process->exit_source) (void)wait_source_notify(process->exit_source);
    }
  }

  hal_irq_restore(irq_state);
  return K_OK;
}

kstatus_t sched_sys_thread_create(bh_process_t *parent, void (*entry_point)(void), uint64_t *out_tid) {
  bh_thread_t *t = thread_create(parent, entry_point);
  if (!t) {
    return K_ERR_NO_RESOURCES;
  }
  if (out_tid) {
    *out_tid = t->thread_id;
  }
  return K_OK;
}

kstatus_t sched_terminate_tid(uint64_t tid) {
  bh_thread_t *thread = sched_find_thread_by_id(tid);
  if (!thread) return K_ERR_BAD_THREAD;

  uint32_t current_core = sched_current_core_or_panic();
  uint32_t owner = __atomic_load_n(&thread->owner_cpu, __ATOMIC_ACQUIRE);

  if (owner != current_core) {
      sched_remote_cmd_t *cmd = sched_allocate_outbound_cmd();
      if (!cmd) return K_ERR_NO_RESOURCES;
      cmd->type = SCHED_REMOTE_TERMINATE;
      cmd->source_cpu = current_core;
      cmd->target_cpu = owner;
      cmd->thread_id = thread->thread_id;
      cmd->expected_thread_generation = thread->sched_generation;
      cmd->state = SCHED_REMOTE_CMD_PENDING;

      kstatus_t status = sched_remote_submit(owner, cmd);
      if (status != K_OK) {
          sched_remote_cmd_release(cmd);
          return status;
      }
      return K_OK;
  }

  return sched_mark_thread_terminated(thread);
}

kstatus_t sched_sys_thread_destroy(uint64_t tid) {
  return sched_terminate_tid(tid);
}

kstatus_t thread_raise_fault(bh_thread_t *thread, thread_fault_t fault) {
    if (!thread) return K_ERR_INVALID_ARG;

    bh_process_t *process = thread->first_user_entry_valid ? thread->process : NULL;
    if (process) {
        process_record_end(process, PROCESS_FAULTED, (int32_t)fault);
        /* The other threads may depend on what this one did not finish */
        __atomic_store_n(&process->ending, true, __ATOMIC_RELEASE);
        /* If its home does not answer, that CPU ends them when it runs again */
        if (sched_current_core_or_panic() == thread->home_core_id) {
            (void)process_end_threads(process);
        }
    }

    thread->pending_fault = fault;
    thread->fault_pending = true;
    thread->state = THREAD_STATE_TERMINATED; // Mark as doomed

    /* TODO(personality/linux): translate THREAD_FAULT_SEGV / STACK_OVERFLOW to SIGSEGV */

    sched_reschedule();
    return K_OK;
}

kstatus_t sched_sys_intent_set(uint64_t tid, const void* intent) {
    if (!intent) return K_ERR_INVALID_ARG;
    bh_thread_t *thread = sched_find_thread_by_id(tid);
    if (!thread) return K_ERR_BAD_THREAD;
    // Basic validation and copy
    bharat_intent_t local_intent;
    memcpy(&local_intent, intent, sizeof(bharat_intent_t));
    if (local_intent.version != BHARAT_INTENT_V1) return K_ERR_UNSUPPORTED;

    // High-level Intent is NOT evaluated in the kernel.
    // Intent is evaluated by the user-space Accelmgr execution planner.
    // The planner translates Intent -> Execution Plan -> CPU constraints.
    // Those constraints are then submitted via sys_thread_set_constraints().
    (void)thread;
    return K_ERR_UNSUPPORTED;
}

kstatus_t sched_sys_intent_get(uint64_t tid, void* intent) {
    if (!intent) return K_ERR_INVALID_ARG;
    bh_thread_t *thread = sched_find_thread_by_id(tid);
    if (!thread) return K_ERR_BAD_THREAD;
    // Never report success until the entire output can be initialized from stored state.
    (void)thread;
    return K_ERR_UNSUPPORTED;
}
