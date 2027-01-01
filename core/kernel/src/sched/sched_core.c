#include "sched/sched.h"
#include "sched_internal.h"
#include "sched_completion_protocol.h"
#include "hal/hal_ipi.h"
#include "arch/cpu_relax.h"
#include "mm/prot_domain.h"
#include "ipc/mk_proto.h"
#include "panic.h"
#include "device/watchdog.h"

/* Messages from other CPUs handled at one reschedule or tick */
#define SCHED_FABRIC_DRAIN_BUDGET 16U

void arch_post_switch(void) {
  uint32_t core = sched_current_core_or_panic();
  hal_cpu_enable_interrupts();
}

/* The CPU that moves a thread sends the next step when it sees the answer. Without an
 * interrupt it would look at its next tick only. Nobody waits for the other answers. */
static void sched_ring_mover(const sched_remote_cmd_envelope_t *env) {
    if (env->type == SCHED_REMOTE_MIGRATE_RESERVE || env->type == SCHED_REMOTE_MIGRATE_STAGE ||
        env->type == SCHED_REMOTE_MIGRATE_COMMIT_IDENTITY) {
        hal_send_ipi_payload(env->handle.origin_cpu, MK_MSG_THREAD_ENQUEUE_REQ);
    }
}

static void sched_remote_respond(const sched_remote_cmd_envelope_t *env, uint8_t kind, int32_t result) {
    sched_remote_respond_cell(env->handle.origin_cpu, env->handle.slot, env->handle.generation, kind, result);
    sched_ring_mover(env);
}

static kstatus_t sched_validate_remote_envelope(uint32_t current_cpu, const sched_remote_cmd_envelope_t *env) {
    if (env->target_cpu != current_cpu)
        return K_ERR_INVALID_ARG;
    if (env->handle.origin_cpu >= g_active_core_count)
        return K_ERR_INVALID_ARG;
    if (env->handle.slot >= SCHED_REMOTE_CMD_CAPACITY)
        return K_ERR_INVALID_ARG;
    if (env->handle.generation == 0)
        return K_ERR_INVALID_ARG;
    if (env->source_cpu != env->handle.origin_cpu)
        return K_ERR_INVALID_ARG;
    return K_OK;
}

static kstatus_t sched_handle_migrate_reserve(uint32_t current_cpu, sched_rq_t *rq, const sched_remote_cmd_envelope_t *env) {
    sched_entity_t *entity = NULL;

    spin_lock(&rq->lock);
    entity = sched_find_entity_by_tid_local(rq, env->thread_id);
    if (entity) {
        if (entity->migration_epoch == env->migration_epoch &&
            entity->migration_state == SCHED_MIG_TARGET_RESERVED) {
            spin_unlock(&rq->lock);
            ptrdiff_t diff = (sched_entity_slot_t *)((char *)entity - offsetof(sched_entity_slot_t, entity)) - rq->entities;
            sched_owner_locator_t loc = {
                .cpu = (uint16_t)current_cpu,
                .slot = (uint16_t)diff,
                .entity_generation = entity->entity_generation,
                .migration_epoch = entity->migration_epoch
            };
            sched_completion_publish(env->handle.origin_cpu, env->handle.slot, env->handle.generation, (uint16_t)current_cpu, SCHED_COMPLETION_ACK, (int32_t)diff, entity->migration_epoch, &loc, sizeof(loc));
            sched_ring_mover(env);
            sched_log_txn(rq, env->handle, env->thread_id, env->migration_epoch, env->type, SCHED_COMPLETION_ACK, (int32_t)diff);
            return K_OK;
        }
        spin_unlock(&rq->lock);
        sched_remote_respond(env, SCHED_COMPLETION_NACK, -5); // Conflict
        sched_log_txn(rq, env->handle, env->thread_id, env->migration_epoch, env->type, SCHED_COMPLETION_NACK, -5);
        return K_OK;
    }

    entity = sched_allocate_entity(current_cpu);
    if (!entity) {
        spin_unlock(&rq->lock);
        sched_remote_respond(env, SCHED_COMPLETION_NACK, -19); // Out of resources
        sched_log_txn(rq, env->handle, env->thread_id, env->migration_epoch, env->type, SCHED_COMPLETION_NACK, -19);
        return K_OK;
    }

    entity->tid = env->thread_id;
    entity->state = THREAD_STATE_READY;
    entity->priority = env->priority;
    entity->vruntime = env->vruntime;
    entity->absolute_deadline = env->absolute_deadline;
    entity->rt_attr = env->rt_attr;
    entity->context = env->context;
    entity->migration_state = SCHED_MIG_TARGET_RESERVED;
    entity->migration_epoch = env->migration_epoch;
    entity->runnable = false;
    entity->is_on_runqueue = 0;

    spin_unlock(&rq->lock);

    ptrdiff_t diff = (sched_entity_slot_t *)((char *)entity - offsetof(sched_entity_slot_t, entity)) - rq->entities;
    sched_owner_locator_t loc = {
        .cpu = (uint16_t)current_cpu,
        .slot = (uint16_t)diff,
        .entity_generation = entity->entity_generation,
        .migration_epoch = entity->migration_epoch
    };
    sched_completion_publish(env->handle.origin_cpu, env->handle.slot, env->handle.generation, (uint16_t)current_cpu, SCHED_COMPLETION_ACK, (int32_t)diff, entity->migration_epoch, &loc, sizeof(loc));
    sched_ring_mover(env);
    sched_log_txn(rq, env->handle, env->thread_id, env->migration_epoch, env->type, SCHED_COMPLETION_ACK, (int32_t)diff);
    return K_OK;
}

static kstatus_t sched_handle_migrate_stage(uint32_t current_cpu, sched_rq_t *rq, const sched_remote_cmd_envelope_t *env) {
    (void)current_cpu;
    spin_lock(&rq->lock);
    sched_entity_t *entity = sched_find_entity_by_tid_local(rq, env->thread_id);
    if (entity && entity->migration_epoch == env->migration_epoch) {
        if (entity->migration_state == SCHED_MIG_TARGET_RESERVED) {
            entity->vruntime = env->vruntime;
            entity->absolute_deadline = env->absolute_deadline;
            entity->rt_attr = env->rt_attr;
            entity->context = env->context;
            entity->migration_state = SCHED_MIG_TARGET_PREPARED;
        }
        spin_unlock(&rq->lock);
        sched_remote_respond(env, SCHED_COMPLETION_ACK, 0);
        sched_log_txn(rq, env->handle, env->thread_id, env->migration_epoch, env->type, SCHED_COMPLETION_ACK, 0);
        return K_OK;
    }
    spin_unlock(&rq->lock);
    sched_remote_respond(env, SCHED_COMPLETION_NACK, -3);
    sched_log_txn(rq, env->handle, env->thread_id, env->migration_epoch, env->type, SCHED_COMPLETION_NACK, -3);
    return K_OK;
}

/* Runs on the thread's home CPU, which decides who owns it. flags is the new owner. */
static kstatus_t sched_handle_migrate_commit_identity(uint32_t current_cpu, sched_rq_t *rq, const sched_remote_cmd_envelope_t *env) {
    (void)current_cpu;
    bh_thread_t *thread = sched_find_thread_by_id(env->thread_id);
    kstatus_t status = sched_commit_owner(thread, env->source_cpu, env->flags,
                                          env->target_entity_slot,
                                          env->target_entity_generation,
                                          env->migration_epoch);
    uint8_t outcome = (status == K_OK) ? SCHED_COMPLETION_ACK : SCHED_COMPLETION_NACK;
    sched_remote_respond(env, outcome, status);
    sched_log_txn(rq, env->handle, env->thread_id, env->migration_epoch, env->type, outcome, status);
    return K_OK;
}

static kstatus_t sched_handle_migrate_activate(uint32_t current_cpu, sched_rq_t *rq, const sched_remote_cmd_envelope_t *env) {
    (void)current_cpu;
    sched_entity_t *entity = sched_find_entity_by_tid_local(rq, env->thread_id);
    bh_thread_t *thread = sched_find_thread_by_id(env->thread_id);
    bool ok = entity && thread && entity->migration_epoch == env->migration_epoch &&
              entity->migration_state == SCHED_MIG_TARGET_PREPARED;

    uint8_t outcome = ok ? SCHED_COMPLETION_ACK : SCHED_COMPLETION_NACK;
    sched_log_txn(rq, env->handle, env->thread_id, env->migration_epoch, env->type, outcome, ok ? 0 : -3);
    if (ok) {
        sched_activate_migrated(thread, entity);
    }
    sched_remote_respond(env, outcome, ok ? 0 : -3);
    return K_OK;
}

/* The source gave up before the commit, so the reservation is returned. */
static kstatus_t sched_handle_migrate_rollback(uint32_t current_cpu, sched_rq_t *rq, const sched_remote_cmd_envelope_t *env) {
    sched_entity_t *entity = sched_find_entity_by_tid_local(rq, env->thread_id);
    if (entity && entity->migration_epoch == env->migration_epoch &&
        (entity->migration_state == SCHED_MIG_TARGET_RESERVED ||
         entity->migration_state == SCHED_MIG_TARGET_PREPARED)) {
        sched_free_entity(current_cpu, entity);
    }
    sched_remote_respond(env, SCHED_COMPLETION_ACK, 0);
    sched_log_txn(rq, env->handle, env->thread_id, env->migration_epoch, env->type, SCHED_COMPLETION_ACK, 0);
    return K_OK;
}

static kstatus_t sched_handle_query_state(uint32_t current_cpu, sched_rq_t *rq, const sched_remote_cmd_envelope_t *env) {
    (void)current_cpu;
    spin_lock(&rq->lock);
    sched_entity_t *entity = sched_find_entity_by_tid_local(rq, env->thread_id);
    int32_t result_code = 0; // ABSENT
    if (entity) {
        if (entity->runnable) {
            result_code = 1; // ACTIVE
        } else {
            result_code = 2; // RESERVED
        }
    }
    spin_unlock(&rq->lock);
    sched_remote_respond(env, SCHED_COMPLETION_ACK, result_code);
    sched_log_txn(rq, env->handle, env->thread_id, env->migration_epoch, env->type, SCHED_COMPLETION_ACK, result_code);
    return K_OK;
}

/* The owner may have changed while a command was on its way. The public calls act
 * here if this CPU owns the thread and otherwise send the command on to the owner. */
static kstatus_t sched_finish_thread_cmd(sched_rq_t *rq, const sched_remote_cmd_envelope_t *env, int32_t rc) {
    uint8_t outcome = (rc >= 0) ? SCHED_COMPLETION_ACK : SCHED_COMPLETION_NACK;
    sched_remote_respond(env, outcome, rc);
    sched_log_txn(rq, env->handle, env->thread_id, env->migration_epoch, env->type, outcome, rc);
    return K_OK;
}

static kstatus_t sched_handle_remote_wake(uint32_t current_cpu, sched_rq_t *rq, const sched_remote_cmd_envelope_t *env) {
    (void)current_cpu;
    (void)rq;
    /* flags is the wait that this ends, or 0 */
    const int32_t rc = env->flags != 0U
                           ? sched_wake_from_wait(env->thread_id, env->flags)
                           : sched_wake_tid_with_priority(env->thread_id, env->priority);
    bh_thread_t *thread = env->flags != 0U ? sched_find_thread_by_id(env->thread_id) : NULL;
    if (thread && sched_find_entity_by_thread(thread)) {
        thread->turns.woken_by = env->source_cpu + 1U;
    }
    sched_remote_respond(env, rc >= 0 ? SCHED_COMPLETION_ACK : SCHED_COMPLETION_NACK, rc);
    return K_OK;
}

/* First placement of a thread on this CPU. Moving a thread that already belongs to
 * a CPU has to go through the migration protocol instead. */
static kstatus_t sched_handle_remote_enqueue(uint32_t current_cpu, sched_rq_t *rq, const sched_remote_cmd_envelope_t *env) {
    bh_thread_t *thread = sched_find_thread_by_id(env->thread_id);
    int32_t rc = -1;
    if (thread && thread->sched_generation == env->expected_thread_generation &&
        !sched_find_entity_by_thread(thread)) {
        rc = sched_enqueue(thread, current_cpu);
    }
    uint16_t outcome = (rc == 0) ? SCHED_COMPLETION_ACK : SCHED_COMPLETION_NACK;
    sched_remote_respond(env, (uint8_t)outcome, rc);
    sched_log_txn(rq, env->handle, env->thread_id, env->migration_epoch, env->type, outcome, rc);
    return K_OK;
}

static kstatus_t sched_handle_set_priority(uint32_t current_cpu, sched_rq_t *rq, const sched_remote_cmd_envelope_t *env) {
    (void)current_cpu;
    return sched_finish_thread_cmd(rq, env, sched_set_priority(env->thread_id, env->priority));
}

static kstatus_t sched_handle_lock_priority(uint32_t current_cpu, sched_rq_t *rq, const sched_remote_cmd_envelope_t *env) {
    (void)current_cpu;
    return sched_finish_thread_cmd(rq, env, sched_take_lock_priority(env->thread_id));
}

static kstatus_t sched_handle_set_affinity(uint32_t current_cpu, sched_rq_t *rq, const sched_remote_cmd_envelope_t *env) {
    (void)current_cpu;
    return sched_finish_thread_cmd(rq, env, sched_set_affinity(env->thread_id, env->flags));
}

static kstatus_t sched_handle_set_constraints(uint32_t current_cpu, sched_rq_t *rq, const sched_remote_cmd_envelope_t *env) {
    (void)current_cpu;
    return sched_finish_thread_cmd(rq, env, sched_set_constraints(env->thread_id, &env->constraints));
}

static kstatus_t sched_handle_quarantine(uint32_t current_cpu, sched_rq_t *rq, const sched_remote_cmd_envelope_t *env) {
    (void)current_cpu;
    return sched_finish_thread_cmd(rq, env, sched_quarantine_tid(env->thread_id, env->flags));
}

static kstatus_t sched_handle_terminate(uint32_t current_cpu, sched_rq_t *rq, const sched_remote_cmd_envelope_t *env) {
    (void)current_cpu;
    return sched_finish_thread_cmd(rq, env, sched_terminate_tid(env->thread_id));
}

/* flags is the CPU the thread should move to. */
static kstatus_t sched_handle_migrate_prepare(uint32_t current_cpu, sched_rq_t *rq, const sched_remote_cmd_envelope_t *env) {
    (void)current_cpu;
    int rc = sched_migrate_tid(env->thread_id, env->flags);
    return sched_finish_thread_cmd(rq, env, (rc == K_ERR_IN_PROGRESS) ? 0 : rc);
}

static kstatus_t sched_handle_reap(uint32_t current_cpu, sched_rq_t *rq, const sched_remote_cmd_envelope_t *env) {
    (void)current_cpu;
    (void)rq;
    bh_thread_t *thread = sched_find_thread_by_id(env->thread_id);
    if (thread) {
        thread_slot_t *slot = sched_find_thread_slot_by_tid(thread->thread_id);
        if (slot) {
            sched_enqueue_reap(slot);
        }
    }
    sched_remote_respond(env, SCHED_COMPLETION_ACK, 0);
    sched_log_txn(rq, env->handle, env->thread_id, env->migration_epoch, env->type, SCHED_COMPLETION_ACK, 0);
    return K_OK;
}

static void sched_account_tick(uint32_t core);
static void sched_wake_due(sched_rq_t *rq);

void sched_note_irq_origin(bool from_kernel) {
  sched_rq_t *rq = sched_local_rq();
  rq->irq_from_kernel = from_kernel;
  sched_tick_catch_up(rq); /* before a handler reads the ticks */
}

/* Most interrupts from other CPUs bring a request or an answer, and no thread to run. If
 * each of them ended the turn, a service that was just woken would lose its CPU to a program
 * that computes, and wait for that one's whole time slice. */
static bool sched_may_go_on(const sched_rq_t *rq) {
  const bh_thread_t *current = rq->current_thread;
  return current && current != rq->idle_thread && current->state == THREAD_STATE_RUNNING &&
         current->migration_state == SCHED_MIG_NONE && !rq->move_needs_switch &&
         !sched_budget_rests(current);
}

static bool sched_keeps_turn(const sched_rq_t *rq) {
  return !rq->ready_added && sched_may_go_on(rq);
}

/* The running thread is not in the queue, so the best one there may be worse than it. Only a
 * thread that gives up its turn itself lets such a one run. Fair scheduling has no such order. */
static bool sched_outranks_waiting(sched_rq_t *rq) {
  const bh_thread_t *current = rq->current_thread;
  if (rq->policy == SCHED_POLICY_CLOUD_FAIR || !sched_may_go_on(rq)) {
    return false;
  }
  if (rq->policy == SCHED_POLICY_EDF) {
    const bh_thread_t *next = sched_edf_pick_next(rq);
    return !next || current->absolute_deadline_ticks < next->absolute_deadline_ticks;
  }
  if (rq->policy == SCHED_POLICY_ROUND_ROBIN) {
    const int best = sched_pick_priority_from_bitmap(rq, 0);
    return best < 0 || current->priority < (uint32_t)best;
  }
  return (!SCHED_KEEPS_SYSTEM_TIME || !sched_budget_before_work(rq, current)) &&
         (sched_budget_rivals(rq) >> current->priority) == 0U;
}

/* Is no waiting thread better than the running one? */
static bool sched_nobody_is_better(sched_rq_t *rq) {
  const bh_thread_t *current = rq->current_thread;
  if (!sched_may_go_on(rq)) {
    return false;
  }
  if (rq->policy == SCHED_POLICY_CLOUD_FAIR) {
    const bh_thread_t *next = sched_cfs_pick_next(rq);
    return !next || next->vruntime >= current->vruntime;
  }
  if (rq->policy == SCHED_POLICY_EDF) {
    return sched_outranks_waiting(rq);
  }
  if (sched_budget_before_work(rq, current)) {
    return false;
  }
  const bool highest = rq->policy != SCHED_POLICY_ROUND_ROBIN;
  const int best = sched_pick_priority_from_bitmap(rq, highest);
  return best < 0 || (highest ? current->priority >= (uint32_t)best
                              : current->priority <= (uint32_t)best);
}

void sched_irq_work_add(sched_irq_work_t *work) {
  if (work->queued) return;
  sched_rq_t *rq = sched_local_rq();
  work->queued = true;
  work->next = rq->irq_work;
  rq->irq_work = work;
}

static void sched_run_irq_work(sched_rq_t *rq) {
  while (rq->irq_work != NULL) {
    sched_irq_work_t *work = rq->irq_work;
    rq->irq_work = work->next;
    work->queued = false;
    work->run(work);
  }
}

typedef enum {
  SCHED_TURN_GIVEN_UP, /* the thread yields, sleeps or ends */
  SCHED_TURN_OVER,     /* its time is over, or a better one is ready */
  SCHED_TURN_INTERRUPTED,
  SCHED_TURN_PAUSED, /* only a better one may run */
} sched_turn_t;

static void sched_serve_and_choose(sched_turn_t turn) {
  bool may_keep_turn = turn == SCHED_TURN_INTERRUPTED;
  uint32_t core = sched_current_core_or_panic();
  hal_irq_state_t irq_state = hal_irq_save_disable(); // Fast path local lockless

  while (g_cpu_locals[core].runqueue.deferred_ticks != 0U) {
    may_keep_turn = false; /* its slice may be over */
    g_cpu_locals[core].runqueue.deferred_ticks--;
    sched_account_tick(core);
  }

  sched_remote_cmd_poll_timeouts();
  sched_reap_terminated_threads();
  sched_process_pending_ai_suggestions();
  (void)bh_mk_drain_local(SCHED_FABRIC_DRAIN_BUDGET);

  sched_rq_t *rq = &g_cpu_locals[core].runqueue;
  if (rq->timer_event) {
    rq->timer_event = false;
    sched_budget_tick(rq); /* may leave work for the next line */
    sched_wake_due(rq);
  }
  sched_run_irq_work(rq);

  #define SCHED_REMOTE_DRAIN_BUDGET 64U
  uint32_t drained = 0;

  if (SCHED_HAS_OTHER_CPUS &&
      (rq->remote.resched_pending != 0U || !sched_cmd_ring_empty(&rq->remote.cmd_ring))) {
      rq->remote.resched_pending = 0U;

      sched_remote_cmd_envelope_t envelope;
      while (drained < SCHED_REMOTE_DRAIN_BUDGET && sched_cmd_ring_pop(&rq->remote.cmd_ring, &envelope) == K_OK) {
          __atomic_fetch_add(&rq->remote.consumed, 1, __ATOMIC_RELAXED);
          drained++;
          may_keep_turn = false; /* it may change who should run */

          if (sched_validate_remote_envelope(core, &envelope) != K_OK) {
              continue;
          }

          uint16_t cached_outcome = 0;
          int32_t cached_result = 0;
          /* A wake that comes again finds the thread awake, so it need not be remembered */
          if (envelope.type != SCHED_REMOTE_WAKE &&
              sched_find_txn(rq, envelope.handle, &cached_outcome, &cached_result)) {
              sched_remote_respond(&envelope, cached_outcome, cached_result);
              continue;
          }

          if (envelope.type == SCHED_REMOTE_MIGRATE_RESERVE) {
              sched_handle_migrate_reserve(core, rq, &envelope);
          } else if (envelope.type == SCHED_REMOTE_MIGRATE_STAGE) {
              sched_handle_migrate_stage(core, rq, &envelope);
          } else if (envelope.type == SCHED_REMOTE_MIGRATE_COMMIT_IDENTITY) {
              sched_handle_migrate_commit_identity(core, rq, &envelope);
          } else if (envelope.type == SCHED_REMOTE_MIGRATE_ACTIVATE) {
              sched_handle_migrate_activate(core, rq, &envelope);
          } else if (envelope.type == SCHED_REMOTE_QUERY_STATE) {
              sched_handle_query_state(core, rq, &envelope);
          } else if (envelope.type == SCHED_REMOTE_ENQUEUE) {
              sched_handle_remote_enqueue(core, rq, &envelope);
          } else if (envelope.type == SCHED_REMOTE_WAKE) {
              sched_handle_remote_wake(core, rq, &envelope);
          } else if (envelope.type == SCHED_REMOTE_SET_PRIORITY) {
              sched_handle_set_priority(core, rq, &envelope);
          } else if (envelope.type == SCHED_REMOTE_LOCK_PRIORITY) {
              sched_handle_lock_priority(core, rq, &envelope);
          } else if (envelope.type == SCHED_REMOTE_SET_AFFINITY) {
              sched_handle_set_affinity(core, rq, &envelope);
          } else if (envelope.type == SCHED_REMOTE_SET_CONSTRAINTS) {
              sched_handle_set_constraints(core, rq, &envelope);
          } else if (envelope.type == SCHED_REMOTE_QUARANTINE) {
              sched_handle_quarantine(core, rq, &envelope);
          } else if (envelope.type == SCHED_REMOTE_TERMINATE) {
              sched_handle_terminate(core, rq, &envelope);
          } else if (envelope.type == SCHED_REMOTE_REAP) {
              sched_handle_reap(core, rq, &envelope);
          } else if (envelope.type == SCHED_REMOTE_MIGRATE_ROLLBACK) {
              sched_handle_migrate_rollback(core, rq, &envelope);
          } else if (envelope.type == SCHED_REMOTE_MIGRATE_PREPARE) {
              sched_handle_migrate_prepare(core, rq, &envelope);
          } else {
              sched_remote_respond(&envelope, SCHED_COMPLETION_ACK, 0);
              sched_log_txn(rq, envelope.handle, envelope.thread_id, envelope.migration_epoch, envelope.type, SCHED_COMPLETION_ACK, 0);
          }
      }

      if (!sched_cmd_ring_empty(&rq->remote.cmd_ring)) {
          rq->remote.resched_pending = 1;
      }
      if (rq->reap_head != UINT32_MAX) {
          sched_reap_terminated_threads(); /* what other CPUs just gave back */
      }

      sched_publish_load(rq);
  }

  sched_note_served();
  sched_budget_look(rq);

  if (g_cpu_locals[core].runqueue.throttled != 0U && g_cpu_locals[core].runqueue.idle_thread) {
    sched_publish_load(rq);
    sched_switch_to(g_cpu_locals[core].runqueue.idle_thread, core, irq_state);
    return;
  }

  if (turn == SCHED_TURN_PAUSED ? sched_nobody_is_better(rq)
                                : (may_keep_turn && sched_keeps_turn(rq)) ||
                                      (turn != SCHED_TURN_GIVEN_UP && sched_outranks_waiting(rq))) {
    rq->ready_added = false;
    sched_budget_set_timer(rq);
    sched_publish_load(rq);
    hal_irq_restore(irq_state);
    return;
  }

  rq->ready_added = false;
  bh_thread_t *next = sched_pick_next_ready(core);
  if (!sched_budget_rests(rq->current_thread)) {
    next = sched_prefer_running_over_idle(rq->current_thread, next, rq->idle_thread, core);
  }
  if (next == rq->current_thread) {
    sched_publish_load(rq); /* otherwise the switch does it */
  }
  sched_switch_to(next, core, irq_state);
}

void sched_reschedule(void) { sched_serve_and_choose(SCHED_TURN_GIVEN_UP); }

void sched_give_way(void) {
  const sched_rq_t *rq = sched_local_rq();
  if (rq->policy != SCHED_POLICY_ROUND_ROBIN && rq->current_thread &&
      sched_pick_priority_from_bitmap(rq, 1) > (int)rq->current_thread->priority) {
    sched_serve_and_choose(SCHED_TURN_OVER);
  }
}

void sched_pause_long_work(void) {
  bh_thread_t *thread = sched_current_thread();
  if (!thread || !thread->long_work) {
    return;
  }
  hal_irq_state_t irq_state = hal_irq_save_disable();
  /* Some CPUs have interrupts off during a whole system call. The handlers note what came. */
  hal_cpu_enable_interrupts();
  arch_cpu_relax();
  (void)hal_irq_save_disable();
  sched_rq_t *rq = sched_local_rq();
  thread->paused = true;
#if SCHED_HAS_BUDGETS
  rq->paused_work++;
#endif
  if (rq->deferred_ticks != 0U || rq->timer_event || rq->irq_work != NULL || rq->remote.resched_pending != 0U ||
      (SCHED_HAS_OTHER_CPUS && !sched_cmd_ring_empty(&rq->remote.cmd_ring)) ||
      !sched_nobody_is_better(rq)) {
    /* What the scheduler itself cleans up is no part of this work */
    thread->long_work = false;
    sched_serve_and_choose(SCHED_TURN_PAUSED);
    thread->long_work = true;
  }
#if SCHED_HAS_BUDGETS
  rq->paused_work--;
#endif
  thread->paused = false;
  hal_irq_restore(irq_state);
}

#if SCHED_HAS_BUDGETS
static bool sched_time_is_lent(const bh_thread_t *thread) {
#if SCHED_HAS_LOANS
  if (thread->payer.link.number != 0U || thread->loan.link.number != 0U) return true;
#endif
  return SCHED_LIMITS_LENT && thread->priority > thread->base_priority;
}

void sched_budget_leave_kernel(const bh_thread_t *thread) {
  hal_irq_state_t irq_state = hal_irq_save_disable(); /* so that it stays here */
  const uint32_t core = sched_current_core_or_panic();
  const sched_rq_t *rq = &g_cpu_locals[core].runqueue;
  if (thread->process && (__atomic_load_n(&thread->process->budget_on[core], __ATOMIC_RELAXED) != 0U ||
                          sched_time_is_lent(thread))) {
    if (rq->deferred_ticks != 0U || sched_budget_rests(thread)) sched_serve_and_choose(SCHED_TURN_OVER);
  } else if (SCHED_KEEPS_SYSTEM_TIME && thread->priority >= SCHED_PRIORITY_SYSTEM_MIN &&
             (rq->deferred_ticks != 0U || sched_budget_before_work(rq, thread))) {
    sched_serve_and_choose(SCHED_TURN_OVER);
  }
  hal_irq_restore(irq_state);
}
#endif

/* The time of a thread is not over because another one wakes, unless that one is better */
static void sched_serve_event_and_choose(const sched_rq_t *rq) {
  sched_serve_and_choose(rq->deferred_ticks != 0U ? SCHED_TURN_INTERRUPTED : SCHED_TURN_PAUSED);
}

void sched_serve_timer_event(void) {
  hal_irq_state_t irq_state = hal_irq_save_disable();
  const sched_rq_t *rq = sched_local_rq();
  if (rq->timer_event) {
    sched_serve_event_and_choose(rq);
  }
  hal_irq_restore(irq_state);
}

/* More threads than this do not wake in one go, because interrupts are off meanwhile. The timer
 * interrupts again at once for the others. */
#define SCHED_WAKE_AT_ONCE 16U

static void sched_wake_due(sched_rq_t *rq) {
  const sched_deadline_t *first = sched_deadline_first(&rq->deadlines);
  const uint64_t now = first ? sched_time_now(rq) : 0U;
  for (uint32_t i = 0; i < SCHED_WAKE_AT_ONCE && first && first->when <= now; ++i) {
    thread_slot_t *slot = list_entry(first, thread_slot_t, deadline);
    sched_deadline_end(slot);
    if (slot->thread.state == THREAD_STATE_SLEEPING) {
      sched_wake_tid(slot->thread.thread_id);
    } else if (slot->thread.state == THREAD_STATE_BLOCKED && slot->thread.ipc_deadline_ticks > 0) {
      slot->thread.ipc_wakeup_reason = -3; // IPC_ERR_WOULD_BLOCK or TIMEOUT
      slot->thread.ipc_deadline_ticks = 0;

      /* It stays linked in its wait queue, which another CPU may be walking, and
       * unlinks itself under the queue's lock when it runs. */
      sched_wake_tid(slot->thread.thread_id);
    } /* else another CPU gave it a message, and its request to wake it is on its way */
    first = sched_deadline_first(&rq->deadlines);
  }
  sched_set_timer(rq);
}

/* Advance time by one tick, and by those that were lost before it, and wake threads whose deadline has passed. */
static void sched_account_tick(uint32_t core) {
  sched_rq_t *rq = &g_cpu_locals[core].runqueue;
  sched_tick_count(rq);
  sched_budget_tick(rq);

  sched_publish_load(&g_cpu_locals[core].runqueue);

  if (core == 0U) { /* the timeout heap is global and is owned by the boot CPU */
    ipc_async_check_timeouts(g_cpu_locals[core].runqueue.total_ticks);
  }

  sched_wake_due(rq);
}

/* Kernel code may hold any spinlock, so an interrupt that arrives in it must neither
 * take locks nor switch threads. The idle thread holds nothing and has to be
 * preemptible, but only once: it is switched out inside the interrupt, and a further
 * one can arrive as soon as it is back. If each of those switched too, they would pile
 * up on its stack. */
static bool sched_interrupted_kernel(const sched_rq_t *rq) {
  return rq->irq_from_kernel && rq->current_thread &&
         (rq->current_thread != rq->idle_thread || rq->idle_in_irq);
}

/* Around everything that may switch threads in an interrupt. The CPU's idle thread is
 * the only one that comes back to where it was interrupted in the kernel. */
static bool sched_idle_irq_begin(sched_rq_t *rq) {
  if (!rq->irq_from_kernel || !rq->current_thread || rq->current_thread != rq->idle_thread) {
    return false;
  }
  rq->idle_in_irq = true;
  return true;
}

static void sched_idle_irq_end(sched_rq_t *rq, bool idle) {
  if (!idle) {
    return;
  }
  hal_irq_state_t irq_state = hal_irq_save_disable();
  while (rq->idle_irq_pending || rq->deferred_ticks != 0U || rq->timer_event) {
    rq->idle_irq_pending = false;
    sched_reschedule();
  }
  rq->idle_in_irq = false;
  hal_irq_restore(irq_state);
}

void sched_handle_ipi(hal_ipi_reason_t reason) {
  if (reason == HAL_IPI_NOP) {
    sched_smp_check_ping();
  } else if (reason == HAL_IPI_TLB_SHOOTDOWN) {
    prot_domain_serve_reload();
  } else if (reason == HAL_IPI_RESCHEDULE || reason == HAL_IPI_URPC_NOTIFY) {
    sched_rq_t *rq = sched_local_rq();
    if (sched_interrupted_kernel(rq)) {
      /* The interrupted thread serves both queues when it yields */
      rq->idle_irq_pending = rq->idle_in_irq;
      return;
    }
    bool idle = sched_idle_irq_begin(rq);
    sched_serve_and_choose(SCHED_TURN_INTERRUPTED);
    sched_idle_irq_end(rq, idle);
  }
}

static void sched_serve_tick(void);

void sched_on_timer_tick(void) {
  sched_rq_t *rq = sched_local_rq();
#if defined(BHARAT_ENABLE_SW_WATCHDOG)
  bh_virtual_watchdog_tick();
#endif

  if (rq->tick_stopped) { /* the end of a long sleep, not a further tick */
    sched_tick_restart(rq);
  }

  /* Replayed at the next reschedule */
  if (sched_interrupted_kernel(rq)) {
    rq->deferred_ticks++;
    sched_set_timer(rq); /* the next tick took its place */
    return;
  }
  bool idle = sched_idle_irq_begin(rq);
  sched_serve_tick();
  sched_idle_irq_end(rq, idle);
}

void sched_on_timer_event(void) {
  sched_rq_t *rq = sched_local_rq();
  rq->timer_event = true;
  if (sched_interrupted_kernel(rq)) {
    rq->current_thread->timer_waits = true;
    return; /* served when the thread leaves the kernel, or gives up the CPU */
  }
  bool idle = sched_idle_irq_begin(rq);
  sched_serve_event_and_choose(rq);
  sched_idle_irq_end(rq, idle);
}

static void sched_serve_tick(void) {
  uint32_t core = sched_current_core_or_panic();
  sched_rq_t *local_rq = &g_cpu_locals[core].runqueue;

  if (!local_rq->irq_from_kernel && local_rq->current_thread &&
      local_rq->current_thread->first_user_entry_valid) {
    __atomic_store_n(&local_rq->user_ticks, local_rq->user_ticks + 1U, __ATOMIC_RELAXED);
  }

  sched_remote_cmd_poll_timeouts();
  /* Before threads wake in this tick: what waits now has waited for some time */
  const uint64_t counted = local_rq->total_ticks;
  uint64_t now = sched_tick_now(local_rq);
  if (now == counted) now++; /* the timer is a little early */
  const uint64_t left = (SCHED_SHARE_LOAD_TICKS - counted % SCHED_SHARE_LOAD_TICKS) %
                        SCHED_SHARE_LOAD_TICKS;
  if (now - counted > left) { /* one of the ticks may have been lost */
    sched_share_load();
  }
  sched_account_tick(core);
  sched_process_pending_ai_suggestions();
  sched_reap_terminated_threads();
  /* A doorbell that rang during a system call is not repeated */
  (void)bh_mk_drain_local(SCHED_FABRIC_DRAIN_BUDGET);
  sched_note_served();

  sched_rq_t* rq = &g_cpu_locals[core].runqueue;
  bh_thread_t *current = rq->current_thread;
  if (!current) {
    sched_reschedule();
    return;
  }

  current->cpu_time_consumed++;
  sched_charge_time(rq);
  if (sched_budget_rests(current) ||
      (SCHED_KEEPS_SYSTEM_TIME && sched_budget_before_work(rq, current))) {
    sched_serve_and_choose(SCHED_TURN_OVER);
    return;
  }
  /* What came while the thread was in the kernel has waited for the end of its turn, and a turn
   * may have no end */
  if ((SCHED_HAS_OTHER_CPUS && !sched_cmd_ring_empty(&rq->remote.cmd_ring)) ||
      rq->deferred_ticks >= SCHED_DEFAULT_SLICE_TICKS) {
    sched_serve_and_choose(SCHED_TURN_INTERRUPTED);
    return;
  }
  sched_budget_set_timer(rq);
  /* Somebody is to be told about a deadline, or an exception of the thread kept an event */
  if ((SCHED_HAS_BUDGETS && rq->irq_work != NULL) || rq->timer_event) {
    sched_serve_and_choose(SCHED_TURN_INTERRUPTED);
    return;
  }
  rq->idle_for_a_tick = current == rq->idle_thread;
  if (rq->idle_for_a_tick) {
    sched_idle_leave_space(core);
  } else {
    __atomic_store_n(&rq->busy_ticks, rq->busy_ticks + 1U, __ATOMIC_RELAXED);
  }

  if (rq->policy == SCHED_POLICY_CLOUD_FAIR && current != rq->idle_thread) {
    sched_cfs_update_vruntime(rq, current, 1);
  }

  sched_update_telemetry(current);

  if (rq->policy == SCHED_POLICY_EDF && current != rq->idle_thread) {
      if (current->cpu_time_consumed >= current->rt_attr.wcet_ticks) {
          // Task exhausted budget for this period, wait for next period
          current->absolute_deadline_ticks += current->rt_attr.period_ticks;
          current->cpu_time_consumed = 0U;

          thread_slot_t *slot = sched_find_thread_slot_by_tid(current->thread_id);
          if (slot) {
              // Suspend the thread until the start of the next period
              current->state = THREAD_STATE_SLEEPING;
              sched_deadline_begin(slot, sched_time_of_tick(rq, current->absolute_deadline_ticks -
                                                                current->rt_attr.deadline_ticks));
          }
          sched_reschedule();
          return;
      }

      bh_thread_t *next = sched_edf_pick_next(rq);
      if (next && next->absolute_deadline_ticks < current->absolute_deadline_ticks) {
          sched_reschedule();
          return;
      }
  } else {
      if (current->cpu_time_consumed >= current->time_slice_ticks) {
        current->cpu_time_consumed = 0U;
        sched_serve_and_choose(SCHED_TURN_OVER);
        return;
      }

      if (rq->policy == SCHED_POLICY_CLOUD_FAIR) {
          bh_thread_t *next = sched_cfs_pick_next(rq);
          if (next && next->vruntime < current->vruntime) {
              sched_reschedule();
              return;
          }
      } else {
          uint32_t higher_mask = (current->priority >= SCHED_MAX_PRIORITY)
                                     ? 0U
                                     : ((~0U) << (current->priority + 1U));
          if ((rq->ready_bitmap & higher_mask) != 0U) {
            sched_serve_and_choose(SCHED_TURN_OVER);
            return;
          }
      }
  }
}

void sched_read_cpu_time(uint32_t core, uint32_t *busy_ticks, uint32_t *tick_hz) {
  /* The CPU itself is the only one that writes these */
  *busy_ticks = __atomic_load_n(&g_cpu_locals[core].runqueue.busy_ticks, __ATOMIC_RELAXED);
  *tick_hz = __atomic_load_n(&g_cpu_locals[core].runqueue.tick_hz, __ATOMIC_RELAXED);
}

sched_rq_t *sched_local_rq(void) {
  uint32_t core = sched_current_core_or_panic();
  return &g_cpu_locals[core].runqueue;
}

void sched_assert_local_rq(sched_rq_t *rq) {
  uint32_t core = sched_current_core_or_panic();
  if (rq != &g_cpu_locals[core].runqueue) {
    kernel_panic("sched_assert_local_rq failed: mutation of remote runqueue");
  }
}

sched_remote_cmd_t *sched_allocate_outbound_cmd(void) {
  uint32_t core = sched_current_core_or_panic();
  sched_rq_t *rq = &g_cpu_locals[core].runqueue;
  uint32_t slot_idx = 0xFFFF;

  for (uint32_t w = 0; w < SCHED_CMD_BITMAP_WORDS; ++w) {
    uint32_t val = __atomic_load_n(&rq->outbound_alloc_bitmap[w], __ATOMIC_ACQUIRE);
    while (val != 0xFFFFFFFFU) {
      uint32_t free_bit = __builtin_ctz(~val);
      uint32_t new_val = val | (1U << free_bit);
      if (__atomic_compare_exchange_n(&rq->outbound_alloc_bitmap[w], &val, new_val, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        slot_idx = w * 32 + free_bit;
        break;
      }
    }
    if (slot_idx != 0xFFFF) {
      break;
    }
  }

  if (slot_idx >= SCHED_REMOTE_CMD_CAPACITY) {
    return NULL;
  }

  sched_remote_cmd_t *cmd = &rq->outbound_cmds[slot_idx];

  // Increment generation (start of RESERVED state)
  cmd->handle.generation++;
  if (cmd->handle.generation == 0) {
    cmd->handle.generation = 1;
  }

  sched_completion_arm(rq, slot_idx, cmd->handle.generation);

  cmd->cmd_id = slot_idx;
  cmd->type = (sched_remote_cmd_type_t)0;
  cmd->source_cpu = core;
  cmd->target_cpu = 0;
  cmd->thread_id = 0;
  cmd->expected_thread_generation = 0;
  cmd->flags = 0;
  cmd->priority = 0;
  cmd->migration_epoch = 0;
  cmd->result = 0;
  cmd->submit_tick = 0;
  cmd->deadline_ns = BH_KDEADLINE_INFINITE;
  cmd->target_entity_slot = 0;
  cmd->target_entity_generation = 0;
  cmd->vruntime = 0;
  cmd->absolute_deadline = 0;
  __builtin_memset(&cmd->context, 0, sizeof(cmd->context));
  __builtin_memset(&cmd->rt_attr, 0, sizeof(cmd->rt_attr));
  list_init(&cmd->list);

  // Set state to RESERVED under memory barrier
  __atomic_store_n(&cmd->state, SCHED_REMOTE_CMD_RESERVED, __ATOMIC_RELEASE);

  return cmd;
}

void sched_remote_cmd_release(sched_remote_cmd_t *cmd) {
  if (!cmd) return;
  uint16_t slot = cmd->handle.slot;
  uint32_t w = slot / 32;
  uint32_t bit = slot % 32;
  uint32_t mask = ~(1U << bit);

  // Set state to EMPTY
  __atomic_store_n(&cmd->state, SCHED_REMOTE_CMD_EMPTY, __ATOMIC_RELEASE);

  // Clear from bitmap
  uint32_t core = cmd->handle.origin_cpu;
  sched_rq_t *rq = &g_cpu_locals[core].runqueue;
  __atomic_fetch_and(&rq->outbound_alloc_bitmap[w], mask, __ATOMIC_ACQ_REL);
}

kstatus_t sched_remote_submit(uint32_t target_cpu, const sched_remote_cmd_t *cmd) {
  if (!SCHED_HAS_OTHER_CPUS || !sched_core_id_valid(target_cpu)) {
    return K_ERR_INVALID_CPU;
  }
  uint32_t current_core = sched_current_core_or_panic();
  if (target_cpu == current_core) {
    return K_ERR_INVALID_ARG;
  }

  sched_rq_t *rq = &g_cpu_locals[current_core].runqueue;
  sched_rq_t *target_rq = &g_cpu_locals[target_cpu].runqueue;
  sched_remote_cmd_t *mutable_cmd = (sched_remote_cmd_t *)cmd;

  mutable_cmd->submit_tick = rq->total_ticks;
  mutable_cmd->deadline_ns = bh_deadline_after_ns(10ULL * BH_KTIME_NS_PER_MS);
  __atomic_store_n(&mutable_cmd->state, SCHED_REMOTE_CMD_PENDING, __ATOMIC_RELEASE);

  sched_remote_cmd_envelope_t envelope;
  envelope.handle = cmd->handle;
  envelope.type = cmd->type;
  envelope.source_cpu = cmd->source_cpu;
  envelope.target_cpu = cmd->target_cpu;
  envelope.thread_id = cmd->thread_id;
  envelope.expected_thread_generation = cmd->expected_thread_generation;
  envelope.migration_epoch = cmd->migration_epoch;
  envelope.flags = cmd->flags;
  envelope.priority = cmd->priority;
  envelope.constraints = cmd->constraints;
  envelope.context = cmd->context;
  envelope.vruntime = cmd->vruntime;
  envelope.absolute_deadline = cmd->absolute_deadline;
  envelope.rt_attr = cmd->rt_attr;
  envelope.target_entity_slot = cmd->target_entity_slot;
  envelope.target_entity_generation = cmd->target_entity_generation;

  kstatus_t status = sched_cmd_ring_push(&target_rq->remote.cmd_ring, &envelope);
  if (status != K_OK) {
    __atomic_store_n(&mutable_cmd->state, SCHED_REMOTE_CMD_RESERVED, __ATOMIC_RELEASE);
    __atomic_fetch_add(&target_rq->remote.full, 1, __ATOMIC_RELAXED);
    return K_ERR_NO_RESOURCES;
  }

  __atomic_fetch_add(&target_rq->remote.submitted, 1, __ATOMIC_RELAXED);

  uint32_t expected = 0;
  if (__atomic_compare_exchange_n(&target_rq->remote.resched_pending, &expected, 1, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
      __atomic_fetch_add(&target_rq->remote.ipi_sent, 1, __ATOMIC_RELAXED);
      uint64_t msg = MK_MSG_THREAD_ENQUEUE_REQ;
      if (cmd->type == SCHED_REMOTE_WAKE) {
          msg = MK_MSG_THREAD_WAKE_REQ;
      } else if (cmd->type == SCHED_REMOTE_MIGRATE || cmd->type == SCHED_REMOTE_MIGRATE_PREPARE) {
          msg = MK_MSG_THREAD_DEQUEUE_REQ;
      }
      hal_send_ipi_payload(target_cpu, msg);
  } else {
      __atomic_fetch_add(&target_rq->remote.ipi_coalesced, 1, __ATOMIC_RELAXED);
  }

  return K_OK;
}

#define SCHED_SNAPSHOT_TRIES 64U

kstatus_t sched_read_load_snapshot(uint32_t cpu, sched_load_snapshot_t *out) {
  if (cpu >= g_active_core_count || !out) return K_ERR_INVALID_ARG;
  sched_rq_t *rq = &g_cpu_locals[cpu].runqueue;
  uint32_t seq;
  uint32_t tries = 0;
  do {
    if (tries++ == SCHED_SNAPSHOT_TRIES) {
      return K_ERR_AGAIN; /* that CPU may have stopped in the middle of an update */
    }
    seq = __atomic_load_n(&rq->load_snapshot.load_seq, __ATOMIC_ACQUIRE);
    out->runnable_count = __atomic_load_n(&rq->load_snapshot.runnable_count, __ATOMIC_ACQUIRE);
  } while ((seq & 1) != 0 || seq != __atomic_load_n(&rq->load_snapshot.load_seq, __ATOMIC_ACQUIRE));
  out->load_seq = seq;
  return K_OK;
}

bool sched_read_isolated_snapshot(uint32_t cpu) {
  if (cpu >= g_active_core_count) return false;
  sched_rq_t *rq = &g_cpu_locals[cpu].runqueue;
  return __atomic_load_n(&rq->sched_isolated, __ATOMIC_ACQUIRE);
}

void sched_remote_cmd_poll_timeouts(void) {
  uint32_t core = sched_current_core_or_panic();
  sched_rq_t *rq = &g_cpu_locals[core].runqueue;

  rq->move_needs_switch = false;
  sched_protocol_drain_completions(rq);
  sched_protocol_process_deadlines(rq, bh_ktime_now());


  // 3. Process actions on finalized/terminal commands
  for (uint32_t i = sched_next_outbound_cmd(rq, 0U); i < SCHED_REMOTE_CMD_CAPACITY;
       i = sched_next_outbound_cmd(rq, i + 1U)) {
    sched_remote_cmd_t *cmd = &rq->outbound_cmds[i];
    uint32_t state = __atomic_load_n(&cmd->state, __ATOMIC_ACQUIRE);

    if (state == SCHED_REMOTE_CMD_ACKED || state == SCHED_REMOTE_CMD_FAILED || state == SCHED_REMOTE_CMD_TIMEOUT) {
      if (sched_migration_advance(rq, cmd, state)) {
        sched_remote_cmd_release(cmd);
      }
    }
  }
}
kstatus_t sched_cmd_ring_init(sched_cmd_ring_t *q, sched_cmd_slot_t *slots, uint32_t capacity) {
    if (!q || !slots || capacity < 2 || capacity >= (1U << 31) ||
        (capacity & (capacity - 1U)) != 0U) {
        return K_ERR_INVALID_ARG;
    }
    q->slots = slots;
    q->capacity = capacity;
    q->mask = capacity - 1;
    q->head = 0;
    q->tail = 0;

    for (uint32_t i = 0; i < capacity; i++) {
        q->slots[i].seq = i;
        __builtin_memset(&q->slots[i].value, 0, sizeof(sched_remote_cmd_envelope_t));
    }
    return K_OK;
}

kstatus_t sched_cmd_ring_push(sched_cmd_ring_t *q, const sched_remote_cmd_envelope_t *value) {
    if (!q || !value) return K_ERR_INVALID_ARG;
    sched_cmd_slot_t *slot;
    uint32_t pos = q->head;

    while (true) {
        slot = &q->slots[pos & q->mask];
        uint32_t seq = __atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE);
        int32_t diff = (int32_t)(seq - pos);

        if (diff == 0) {
            if (__atomic_compare_exchange_n(&q->head, &pos, pos + 1, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
                break;
            }
        } else if (diff < 0) {
            return K_ERR_AGAIN;
        } else {
            pos = __atomic_load_n(&q->head, __ATOMIC_RELAXED);
        }
    }

    slot->value = *value;
    __atomic_store_n(&slot->seq, pos + 1, __ATOMIC_RELEASE);
    return K_OK;
}

kstatus_t sched_cmd_ring_pop(sched_cmd_ring_t *q, sched_remote_cmd_envelope_t *out_value) {
    if (!q) return K_ERR_INVALID_ARG;
    sched_cmd_slot_t *slot;
    uint32_t pos = q->tail;

    slot = &q->slots[pos & q->mask];
    uint32_t seq = __atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE);
    int32_t diff = (int32_t)(seq - (pos + 1U));

    if (diff == 0) {
        q->tail = pos + 1;
        if (out_value) {
            *out_value = slot->value;
        }
        __atomic_store_n(&slot->seq, pos + q->mask + 1, __ATOMIC_RELEASE);
        return K_OK;
    }
    return K_ERR_AGAIN;
}

bool sched_cmd_ring_empty(const sched_cmd_ring_t *q) {
    if (!q) return true;
    uint32_t head = __atomic_load_n(&q->head, __ATOMIC_RELAXED);
    return q->tail == head;
}
