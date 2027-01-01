#include "sched/sched.h"
#include "sched_internal.h"
#include "sched_completion_protocol.h"
#include "arch/cpu_relax.h"
#include "panic.h"
#include "time/ktime.h"

/*
 * Moving a thread, as described in ADR-016. The CPU that owns the thread drives:
 *
 *   RESERVE   target allocates an entity
 *   freeze    source takes the thread off its ready queue
 *   STAGE     target receives the saved context by value
 *   COMMIT    home CPU makes the target the owner
 *   ACTIVATE  target queues the thread; source frees its entity
 *
 * Each step starts from the answer to the previous one. A step that cannot run yet
 * keeps that answer and is tried again on the next scheduler pass, so a full ring or
 * command pool only delays a move. The state of a move is kept in the entity.
 * thread->migration_state only says whether one is under way.
 *
 * The answer to a step cannot get lost, but it may never come. A timeout therefore says
 * nothing about the step. If the target has gone silent the source gives up before
 * COMMIT, which is safe because the target runs nothing before ACTIVATE. The epoch rises,
 * and a late answer only makes the target free its entity. After COMMIT the thread
 * belongs to the target, and the source keeps the command until the answer comes.
 */

sched_entity_t *sched_find_entity_by_tid_local(sched_rq_t *rq, uint64_t tid) {
  for (size_t i = 0; i < SCHED_MAX_LOCAL_ENTITIES; ++i) {
    if (rq->entities[i].in_use && rq->entities[i].entity.tid == tid) {
      return &rq->entities[i].entity;
    }
  }
  return NULL;
}

/* Between freeze and activation the entity must not be queued or run. */
bool sched_entity_is_moving(const sched_entity_t *entity) {
  return entity && entity->migration_state != SCHED_MIG_NONE &&
         entity->migration_state != SCHED_MIG_RESERVE_SENT;
}

#define SCHED_CPU_START_TICKS 1000U

/* A CPU without a tick never drains its commands, so nothing may be sent there. */
static bool sched_cpu_has_started(uint32_t cpu) {
  return sched_core_id_valid(cpu) &&
         __atomic_load_n(&g_cpu_locals[cpu].runqueue.tick_running, __ATOMIC_ACQUIRE);
}

static bool sched_cpu_accepts_threads(uint32_t cpu) {
  return sched_cpu_has_started(cpu) && !sched_cpu_is_silent(cpu);
}

static bool sched_is_program(const bh_thread_t *thread) {
  return thread->first_user_entry_valid != 0U;
}

/* Only the CPU that created a program's CSpace may change it, so a program's thread
 * leaves home only while it was interrupted outside the kernel, or to visit a CPU.
 * Ask on the owner. */
static bool sched_thread_is_movable(const bh_thread_t *thread, uint32_t target) {
  if (sched_is_program(thread)) {
    return !thread->kernel_work || target == thread->kernel_cpu;
  }
  return !thread->process || !thread->process->addr_space;
}

/* A thread that waits here and may run on the other CPU, or NULL */
static bh_thread_t *sched_find_waiting_for(uint32_t target_cpu) {
  sched_rq_t *rq = sched_local_rq();

  for (uint32_t p = 0; p < MAX_PRIORITY_LEVELS; ++p) {
    list_head_t *head = &rq->ready_queue[p];
    for (list_head_t *curr = head->next; curr != head; curr = curr->next) {
      sched_entity_t *entity =
          (sched_entity_t *)(void *)((char *)curr - offsetof(sched_entity_t, run_node));
      bh_thread_t *t = sched_find_thread_by_id(entity->tid);

      if (!t || t == rq->current_thread || t == rq->idle_thread) continue;
      if (t->state != THREAD_STATE_READY) continue;
      if (t->migration_state != SCHED_MIG_NONE) continue;
      if (t->owner_state == THREAD_OWNER_QUARANTINED) continue;
      if (!sched_thread_is_movable(t, target_cpu)) continue;
      if (!sched_is_core_admissible(t, (int)target_cpu)) continue;
      if (t->rt_attr.period_ticks > 0 || t->rt_attr.deadline_ticks > 0) continue;

      return t;
    }
  }
  return NULL;
}

static bool sched_is_move_step(const sched_remote_cmd_t *cmd) {
  return cmd->type == SCHED_REMOTE_MIGRATE_RESERVE || cmd->type == SCHED_REMOTE_MIGRATE_STAGE ||
         cmd->type == SCHED_REMOTE_MIGRATE_COMMIT_IDENTITY ||
         cmd->type == SCHED_REMOTE_MIGRATE_ACTIVATE;
}

/* How many threads want the CPU, with those that this CPU is sending there. UINT32_MAX if it
 * does not say. */
static uint32_t sched_load_with_arrivals(const sched_rq_t *rq, uint32_t cpu) {
  sched_load_snapshot_t snap;
  if (sched_read_load_snapshot(cpu, &snap) != K_OK) {
    return UINT32_MAX;
  }
  uint32_t load = snap.runnable_count;
  for (uint32_t i = sched_next_outbound_cmd(rq, 0U); i < SCHED_REMOTE_CMD_CAPACITY;
       i = sched_next_outbound_cmd(rq, i + 1U)) {
    const sched_remote_cmd_t *cmd = &rq->outbound_cmds[i];
    load += sched_is_move_step(cmd) && cmd->target_cpu == cpu ? 1U : 0U;
  }
  return load;
}

/* Moves a thread that waits here and does not run. It leaves the queue at once: if it ran here
 * until the other CPU answers, those that stay would wait for nothing. */
static bool sched_send_away(bh_thread_t *thread, uint32_t cpu) {
  if (sched_migrate_task(thread, cpu) != K_ERR_IN_PROGRESS) {
    return false;
  }
  sched_rq_remove(thread);
  return true;
}

/* A thread that sched_send_away() took off the queue stays after all. */
static void sched_stay_queued(sched_rq_t *rq, bh_thread_t *thread, const sched_entity_t *entity) {
  if (thread->state == THREAD_STATE_READY && thread != rq->current_thread &&
      entity->is_on_runqueue == 0U) {
    (void)sched_enqueue(thread, sched_current_core_or_panic());
  }
}

/* What programs did before is the only sign of how long a new thread will run. A longer time
 * counts at once and a shorter one little by little, because a long thread that has to wait
 * loses more than a short one that travels. */
static uint32_t sched_longer_or_smoothed(uint32_t old, uint64_t now) {
  const uint32_t value = now >= UINT32_MAX ? UINT32_MAX : now == 0U ? 1U : (uint32_t)now;
  return value >= old ? value : old - (old - value + 3U) / 4U;
}

void sched_note_thread_start(void) {
  sched_current_thread()->first_run.started = bh_ktime_now();
}

void sched_note_thread_end(void) {
  const bh_thread_t *thread = sched_current_thread();
  bh_process_t *process = thread->process;
  if (!process || thread->first_run.started == 0U) {
    return;
  }
  /* The way home to end is not a reason to have been elsewhere */
  const uint64_t end = thread->first_run.left != 0U ? thread->first_run.left : bh_ktime_now();
  const uint64_t started = thread->first_run.started;
  process->thread_run_ns =
      sched_longer_or_smoothed(process->thread_run_ns, end > started ? end - started : 0U);
  if (thread->first_run.sent && started > thread->first_run.released) {
    /* The shortest way counts: a longer one had to wait for something else */
    const uint64_t way = started - thread->first_run.released;
    const uint32_t old = process->thread_send_ns;
    process->thread_send_ns = old == 0U || way < old ? (uint32_t)(way < UINT32_MAX ? way : UINT32_MAX)
                                                     : old + (old >> 6U);
  }
}

/* Whether a new thread would be through here before it could start elsewhere */
static bool sched_ends_before_it_arrives(const sched_rq_t *rq, const bh_thread_t *thread) {
  const bh_process_t *process = thread->process;
  return process && process->thread_run_ns != 0U &&
         process->thread_run_ns < process->thread_send_ns &&
         rq->runnable_count <= 1U && /* only this one waits */
         sched_placement_allows(thread, (int)sched_current_core_or_panic());
}

/* A thread that has not run yet holds nothing in the kernel and has nothing in the caches of
 * this CPU, and its creator still runs here. So it goes where fewer threads are before it
 * starts, instead of waiting for the balancer. */
void sched_spread_new_thread(bh_thread_t *thread) {
  hal_irq_state_t irq_state = hal_irq_save_disable();
  sched_rq_t *rq = sched_local_rq();
  const uint32_t here = sched_current_core_or_panic();
  uint32_t target = here;
  thread->first_run.released = bh_ktime_now();
  if (sched_ends_before_it_arrives(rq, thread)) {
    hal_irq_restore(irq_state);
    return;
  }
  sched_protocol_drain_completions(rq); /* threads that have arrived are in the load there */
  /* The thread itself waits here, so that a move gains if there is less elsewhere */
  uint32_t least = sched_placement_allows(thread, (int)here) ? rq->runnable_count : UINT32_MAX;

  for (uint32_t i = 1U; i < g_active_core_count; ++i) {
    const uint32_t cpu = (here + i) % g_active_core_count;
    if (!sched_cpu_accepts_threads(cpu) || !sched_placement_allows(thread, (int)cpu)) {
      continue;
    }
    const uint32_t load = sched_load_with_arrivals(rq, cpu);
    if (load < least) {
      least = load;
      target = cpu;
    }
  }
  if (target != here) {
    thread->kernel_work = false;
    thread->first_run.sent = true; /* before another CPU has it */
    if (!sched_send_away(thread, target)) {
      thread->first_run.sent = false;
      thread->kernel_work = true; /* it starts here, and leaves then if it has to */
    }
  }
  hal_irq_restore(irq_state);
}

/* If threads wait here while another CPU has less to do, one of them goes there. Each CPU does
 * this for itself, and one with waiting threads never stops its tick. */
void sched_share_load(void) {
  sched_rq_t *rq = sched_local_rq();
  const uint32_t here = sched_current_core_or_panic();
  uint32_t least = rq->runnable_count; /* without the one that runs */
  uint32_t target = here;
  bh_thread_t *thread = NULL;

  if (rq->current_thread == rq->idle_thread && rq->throttled == 0U) {
    return; /* what is ready runs here next */
  }
  for (uint32_t i = 1U; i < g_active_core_count && least != 0U; ++i) {
    const uint32_t cpu = (here + i) % g_active_core_count;
    if (!sched_cpu_accepts_threads(cpu)) {
      continue;
    }
    const uint32_t load = sched_load_with_arrivals(rq, cpu);
    bh_thread_t *candidate = load < least ? sched_find_waiting_for(cpu) : NULL;
    if (candidate) {
      least = load;
      target = cpu;
      thread = candidate;
    }
  }
  if (thread) {
    (void)sched_send_away(thread, target);
  }
}

/* Two threads that only wake each other in turn gain nothing from two CPUs, and pay for a message
 * to the other one each time. That is so if the CPU that woke this thread has nothing to do now,
 * many times in a short time. Then one of the two joins the other: the one that is not at home,
 * or else the one on the higher CPU, so that they do not swap places. */
#define SCHED_TURNS_TO_JOIN 16U
#define SCHED_TURNS_TICKS 2U

void sched_note_wakeup(void) {
  bh_thread_t *thread = sched_current_thread();
  const uint64_t now = sched_local_rq()->total_ticks;
  const uint32_t here = sched_current_core_or_panic();
  const uint32_t woken_by = thread->turns.woken_by;
  thread->turns.woken_by = 0U;
  if (woken_by == 0U || woken_by - 1U == here || here == thread->home_core_id) {
    thread->turns.count = 0U;
    return;
  }
  const uint32_t cpu = woken_by - 1U;
  sched_load_snapshot_t load;
  if (sched_read_load_snapshot(cpu, &load) != K_OK || load.runnable_count != 0U) {
    thread->turns.count = 0U;
    return;
  }
  if (thread->turns.count == 0U || thread->turns.cpu != cpu ||
      now - thread->turns.since > SCHED_TURNS_TICKS) {
    thread->turns.cpu = cpu;
    thread->turns.count = 0U;
    thread->turns.since = now;
  }
  if (++thread->turns.count >= SCHED_TURNS_TO_JOIN) {
    thread->turns.count = 0U;
    if (cpu == thread->home_core_id || cpu < here) {
      thread->turns.join = cpu + 1U;
    }
  }
}

static void sched_join_waker(bh_thread_t *thread) {
  const uint32_t cpu = thread->turns.join - 1U;
  thread->turns.join = 0U;
  if (sched_cpu_accepts_threads(cpu) && sched_placement_allows(thread, (int)cpu) &&
      sched_migrate_task(thread, cpu) == K_ERR_IN_PROGRESS) {
    sched_reschedule();
  }
}

/* Sends one protocol step. source is the entity whose state travels, or NULL. */
static bool sched_send_step(sched_remote_cmd_type_t type, uint32_t cpu,
                            const sched_remote_cmd_t *prev, const sched_entity_t *source,
                            uint32_t flags) {
  sched_remote_cmd_t *cmd = sched_allocate_outbound_cmd();
  if (!cmd) {
    return false;
  }
  cmd->type = type;
  cmd->source_cpu = sched_current_core_or_panic();
  cmd->target_cpu = cpu;
  cmd->thread_id = prev->thread_id;
  cmd->expected_thread_generation = prev->expected_thread_generation;
  cmd->migration_epoch = prev->migration_epoch;
  cmd->target_entity_slot = prev->target_entity_slot;
  cmd->target_entity_generation = prev->target_entity_generation;
  cmd->flags = flags;
  if (source) {
    cmd->priority = source->priority;
    cmd->vruntime = source->vruntime;
    cmd->absolute_deadline = source->absolute_deadline;
    cmd->rt_attr = source->rt_attr;
    cmd->context = source->context;
  }
  if (sched_remote_submit(cpu, cmd) != K_OK) {
    sched_remote_cmd_release(cmd);
    return false;
  }
  return true;
}

int sched_migrate_task(bh_thread_t *thread, uint32_t new_node) {
  if (!thread || !sched_core_id_valid(new_node)) {
    return -1;
  }
  if (!sched_is_core_admissible(thread, (int)new_node)) {
    return -2;
  }
  if (thread->state == THREAD_STATE_QUARANTINED || thread->owner_state == THREAD_OWNER_QUARANTINED ||
      thread->state == THREAD_STATE_TERMINATED) {
    return K_ERR_BAD_STATE;
  }

  uint32_t current_core = sched_current_core_or_panic();
  uint32_t owner = __atomic_load_n(&thread->owner_cpu, __ATOMIC_ACQUIRE);

  if (owner == new_node) {
      return 0;
  }
  if (sched_cpu_is_silent(new_node)) {
      return K_ERR_DEV_OFFLINE;
  }
  if (!sched_cpu_accepts_threads(new_node) ||
      (owner == current_core && !sched_thread_is_movable(thread, new_node))) {
      return K_ERR_UNSUPPORTED;
  }

  sched_remote_cmd_t request = {
      .thread_id = thread->thread_id,
      .expected_thread_generation = thread->sched_generation,
  };

  if (owner != current_core) {
      /* Only the owner may start a move, so ask it to. */
      return sched_send_step(SCHED_REMOTE_MIGRATE_PREPARE, owner, &request, NULL, new_node)
                 ? K_ERR_IN_PROGRESS
                 : K_ERR_NO_RESOURCES;
  }

  if (__atomic_load_n(&thread->migration_state, __ATOMIC_ACQUIRE) != SCHED_MIG_NONE) {
      return K_ERR_IN_PROGRESS;
  }
  sched_entity_t *entity = sched_find_entity_by_tid_local(sched_local_rq(), thread->thread_id);
  if (!entity) {
      return -1;
  }

  request.migration_epoch = thread->migration_epoch + 1U;
  if (!sched_send_step(SCHED_REMOTE_MIGRATE_RESERVE, new_node, &request, entity, 0U)) {
      return K_ERR_NO_RESOURCES;
  }
  thread->migration_epoch = request.migration_epoch;
  thread->migration_target_cpu = new_node;
  entity->migration_epoch = request.migration_epoch;
  entity->migration_state = SCHED_MIG_RESERVE_SENT;
  __atomic_store_n(&thread->migration_state, SCHED_MIG_RESERVE_SENT, __ATOMIC_RELEASE);
  return K_ERR_IN_PROGRESS;
}

/* Compare-and-swap of the owner, done only by the thread's home CPU. */
kstatus_t sched_commit_owner(bh_thread_t *thread, uint32_t old_owner, uint32_t new_owner,
                             uint16_t slot, uint32_t entity_generation, uint32_t epoch) {
  if (!thread || !sched_core_id_valid(new_owner) || thread->migration_epoch != epoch) {
    return K_ERR_BAD_STATE;
  }
  uint32_t owner = __atomic_load_n(&thread->owner_cpu, __ATOMIC_ACQUIRE);
  if (owner == new_owner) {
    return K_OK; /* repeated commit */
  }
  if (owner != old_owner) {
    return K_ERR_BAD_STATE;
  }
  thread->owner_locator.cpu = (uint16_t)new_owner;
  thread->owner_locator.slot = slot;
  thread->owner_locator.entity_generation = entity_generation;
  thread->owner_locator.migration_epoch = epoch;
  __atomic_store_n(&thread->owner_cpu, new_owner, __ATOMIC_RELEASE);
  return K_OK;
}

uint32_t sched_allowed_cpus(const bh_thread_t *thread) {
  uint32_t cpus = 0U;
  for (uint32_t cpu = 0; cpu < g_active_core_count; ++cpu) {
    if (sched_cpu_accepts_threads(cpu) && sched_placement_allows(thread, (int)cpu)) {
      cpus |= 1U << cpu;
    }
  }
  return cpus;
}

/* A CPU that may run the thread, or UINT32_MAX. */
static uint32_t sched_find_allowed_cpu(const bh_thread_t *thread) {
  const uint32_t cpus = sched_allowed_cpus(thread);
  return cpus != 0U ? (uint32_t)__builtin_ctz(cpus) : UINT32_MAX;
}

/* If the thread may no longer run on this CPU, start a move to one where it may. */
static int sched_follow_affinity(bh_thread_t *thread) {
  uint32_t core = sched_current_core_or_panic();
  /* A program in the kernel leaves when it returns */
  if (sched_is_program(thread) ? sched_is_core_admissible(thread, (int)core)
                               : (thread->affinity_mask & (1U << core)) != 0U) {
    return 0;
  }
  /* A program in the kernel can only go where its kernel work belongs. */
  uint32_t cpu = sched_is_program(thread) && thread->kernel_work
                     ? thread->kernel_cpu
                     : sched_find_allowed_cpu(thread);
  if (cpu == UINT32_MAX) {
    return -1;
  }
  int rc = sched_migrate_task(thread, cpu);
  return (rc == K_ERR_IN_PROGRESS) ? 0 : rc;
}

/* The way home at the end of a visit has no alternative. */
static bool sched_must_go_to(const bh_thread_t *thread, uint32_t cpu) {
  return thread->visiting && cpu == thread->home_core_id;
}

static kstatus_t sched_go_to_kernel_cpu(bh_thread_t *thread) {
  uint32_t target = thread->kernel_cpu;
  /* kernel_cpu changes back if the move is given up */
  while (sched_current_core_or_panic() != thread->kernel_cpu) {
    /* Repeated until the move has started: a move elsewhere may have to end first. */
    if (sched_migrate_task(thread, target) != K_ERR_DEV_OFFLINE) {
      sched_reschedule();
      continue;
    }
    thread->kernel_cpu = sched_current_core_or_panic();
    if (sched_must_go_to(thread, target)) {
      sched_sleep(1U);
      thread->kernel_cpu = target;
    }
  }
  return thread->kernel_cpu == target ? K_OK : K_ERR_DEV_OFFLINE;
}

kstatus_t sched_begin_kernel_work(void) {
  bh_thread_t *thread = sched_current_thread();
  if (!thread || !sched_is_program(thread)) {
    return K_OK;
  }
  thread->kernel_work = true;
  thread->kernel_cpu = thread->home_core_id;
  if (sched_current_core_or_panic() == thread->home_core_id) {
    if (thread->first_run.left != 0U) {
      thread->first_run.left = 0U;
    }
    return K_OK;
  }
  thread->first_run.left = bh_ktime_now();
  return sched_go_to_kernel_cpu(thread);
}

void sched_begin_kernel_work_here(void) {
  bh_thread_t *thread = sched_current_thread();
  if (!thread || !sched_is_program(thread)) {
    return;
  }
  /* A switch in between would find it bound to the CPU of its last kernel work. */
  hal_irq_state_t irq_state = hal_irq_save_disable();
  thread->kernel_cpu = sched_current_core_or_panic();
  thread->kernel_work = true;
  hal_irq_restore(irq_state);
}

bool sched_kernel_work_is_away(void) {
  const bh_thread_t *thread = sched_current_thread();
  return thread && sched_is_program(thread) && thread->kernel_work && !thread->visiting &&
         sched_current_core_or_panic() != thread->home_core_id;
}

kstatus_t sched_visit_cpu(uint32_t cpu) {
  bh_thread_t *thread = sched_current_thread();
  if (!thread || !sched_is_program(thread) || !thread->kernel_work) {
    return K_ERR_BAD_STATE;
  }
  if (!sched_core_id_valid(cpu)) {
    return K_ERR_INVALID_CPU;
  }
  /* The first programs are launched while the other CPUs may still be starting. */
  for (uint32_t i = 0; !sched_cpu_has_started(cpu); ++i) {
    if (i == SCHED_CPU_START_TICKS) {
      return K_ERR_DEV_OFFLINE;
    }
    sched_sleep(1U);
  }
  thread->visiting = true;
  thread->kernel_cpu = cpu;
  return sched_go_to_kernel_cpu(thread);
}

void sched_finish_kernel_work_first(void) {
  bh_thread_t *thread = sched_current_thread();
  if (thread && sched_is_program(thread)) {
    thread->visiting = true;
  }
}

#define BEGAN 1U        /* it was no part of other long work */
#define MAY_END_AGAIN 2U /* before, the thread could end in the middle of its kernel work */

uint32_t sched_begin_long_work(void) {
  bh_thread_t *thread = sched_current_thread();
  if (!thread || thread->long_work) {
    return 0U;
  }
  uint32_t begun = BEGAN;
  if (sched_is_program(thread) && !thread->visiting) {
    thread->visiting = true;
    begun |= MAY_END_AGAIN;
  }
  thread->long_work = true;
  return begun;
}

void sched_end_long_work(uint32_t begun) {
  bh_thread_t *thread = sched_current_thread();
  if ((begun & BEGAN) == 0U) {
    return;
  }
  thread->long_work = false;
  /* If somebody ended the thread meanwhile, that waits for the end of its kernel work */
  if ((begun & MAY_END_AGAIN) != 0U &&
      !__atomic_load_n(&thread->terminate_pending, __ATOMIC_ACQUIRE)) {
    thread->visiting = false;
  }
}

void sched_leave_kernel_work_and_end(void) {
  sched_current_thread()->visiting = false;
  sched_thread_exit_trampoline();
  __builtin_unreachable();
}

void sched_end_kernel_work(void) {
  bh_thread_t *thread = sched_current_thread();
  if (!thread || !sched_is_program(thread) || thread->state == THREAD_STATE_TERMINATED) {
    return;
  }
  if (thread->visiting) {
    thread->visiting = false;
    if (__atomic_load_n(&thread->terminate_pending, __ATOMIC_ACQUIRE)) {
      sched_thread_exit_trampoline();
    }
  }
  sched_budget_leave_kernel(thread);
  if (thread->timer_waits) {
    thread->timer_waits = false;
    sched_serve_timer_event();
  }
  thread->kernel_work = false;
  if (thread->turns.join != 0U) {
    sched_join_waker(thread);
  }
  while (!sched_is_core_admissible(thread, (int)sched_current_core_or_panic())) {
    if (sched_follow_affinity(thread) == 0) {
      sched_reschedule();
    } else {
      thread->kernel_work = true; /* no CPU for it now, so wait here */
      sched_sleep(1U);
      thread->kernel_work = false;
    }
  }
}

static bool sched_mask_runs(uint32_t mask, uint32_t cpu, uint32_t priority) {
  const bh_thread_t wanted = {
      .first_user_entry_valid = true,
      .priority = priority,
      .base_priority = priority,
      .affinity_mask = mask,
      .constraints = {.cpu_mask = UINT32_MAX},
  };
  return sched_placement_allows(&wanted, (int)cpu);
}

bool sched_cpu_runs(uint32_t cpu, uint32_t priority) {
  return sched_mask_runs(UINT32_MAX, cpu, priority);
}

uint32_t sched_choose_home(uint32_t mask, uint32_t priority) {
  const uint32_t here = sched_current_core_or_panic();
  const uint32_t allowed = mask != 0U ? mask : UINT32_MAX;
  for (uint32_t i = 0U; i < g_active_core_count; ++i) {
    const uint32_t cpu = (here + i) % g_active_core_count;
    if (sched_mask_runs(allowed, cpu, priority) && (cpu == here || sched_cpu_accepts_threads(cpu))) {
      return cpu;
    }
  }
  return here;
}

kstatus_t sched_place_thread(bh_thread_t *thread, uint32_t mask, uint32_t priority) {
  if (!thread || mask == 0U || priority > SCHED_MAX_PRIORITY) {
    return K_ERR_INVALID_ARG;
  }
  /* The owner applies the change later, so refuse here what it could not do. */
  bh_thread_t wanted = {
      .first_user_entry_valid = thread->first_user_entry_valid,
      .base_priority = (priority != 0U) ? priority : thread->base_priority,
      .affinity_mask = mask,
      .constraints = thread->constraints,
  };
  uint32_t cpu = 0;
  while (cpu < g_active_core_count && !sched_placement_allows(&wanted, (int)cpu)) {
    ++cpu; /* a CPU may still be starting, and the thread then waits for it */
  }
  if (cpu == g_active_core_count) {
    return K_ERR_NOT_FOUND;
  }
  if (!sched_budget_permits(thread->process, mask, wanted.base_priority)) {
    return K_ERR_DENIED;
  }
  /* With budgets on some CPUs only, the priority needs the new CPUs, and each CPU of these takes
   * background work. What the thread has now is not known here if its owner is another CPU. */
  if (!sched_budget_permits(thread->process, UINT32_MAX, wanted.base_priority)) {
    return sched_set_priority(thread->thread_id, SCHED_PRIORITY_WITHOUT_BUDGET) == 0 &&
                   sched_set_affinity(thread->thread_id, mask) == 0 &&
                   sched_set_priority(thread->thread_id, wanted.base_priority) == 0
               ? K_OK : K_ERR_NO_RESOURCES;
  }
  if (priority != 0U && sched_set_priority(thread->thread_id, priority) != 0) {
    return K_ERR_NO_RESOURCES;
  }
  return sched_set_affinity(thread->thread_id, mask) == 0 ? K_OK : K_ERR_NO_RESOURCES;
}

/* The thread runs on this CPU from now on. */
void sched_activate_migrated(bh_thread_t *thread, sched_entity_t *entity) {
  uint32_t core = sched_current_core_or_panic();
  entity->migration_state = SCHED_MIG_NONE;
  entity->base_priority = thread->base_priority;
  entity->affinity_mask = thread->affinity_mask;
  thread->cpu_context = &entity->context;
  if (thread->bound_core_id != core) {
    thread->usage.moves++; /* and not given back by a CPU that did not answer */
  }
  thread->bound_core_id = core;
  __atomic_store_n(&thread->migration_state, SCHED_MIG_NONE, __ATOMIC_RELEASE);

  if (!thread->visiting && __atomic_load_n(&thread->terminate_pending, __ATOMIC_ACQUIRE)) {
    (void)sched_mark_thread_terminated(thread);
  } else if (thread->state != THREAD_STATE_QUARANTINED && sched_enqueue(thread, core) != 0) {
    (void)sched_follow_affinity(thread); /* the affinity changed during the move */
  }
}

/* The source gave this move up, so the target has to free its entity. */
static bool sched_migration_is_stale(const sched_entity_t *entity, const bh_thread_t *thread,
                                     const sched_remote_cmd_t *cmd) {
  return !entity || !thread || entity->migration_epoch != cmd->migration_epoch;
}

/* The target reserved an entity. Continue once this CPU has left the thread. */
static bool sched_migration_reserved(sched_rq_t *rq, sched_remote_cmd_t *cmd) {
  sched_entity_t *entity = sched_find_entity_by_tid_local(rq, cmd->thread_id);
  bh_thread_t *thread = sched_find_thread_by_id(cmd->thread_id);

  if (sched_migration_is_stale(entity, thread, cmd) ||
      thread->state == THREAD_STATE_TERMINATED || thread->state == THREAD_STATE_QUARANTINED) {
    return sched_send_step(SCHED_REMOTE_MIGRATE_ROLLBACK, cmd->target_cpu, cmd, NULL, 0U);
  }
  if (!sched_thread_is_movable(thread, cmd->target_cpu)) {
    /* The program entered the kernel in the meantime. */
    if (!sched_send_step(SCHED_REMOTE_MIGRATE_ROLLBACK, cmd->target_cpu, cmd, NULL, 0U)) {
      return false;
    }
    entity->migration_state = SCHED_MIG_NONE;
    __atomic_store_n(&thread->migration_state, SCHED_MIG_NONE, __ATOMIC_RELEASE);
    return true;
  }
  rq->move_needs_switch |= thread == rq->current_thread;
  if (thread == rq->current_thread || thread->state != THREAD_STATE_READY) {
    return false; /* still running, or asleep on this CPU's queues */
  }

  const sched_owner_locator_t *locator =
      &rq->completions[cmd->handle.slot].payload.locator;
  cmd->target_entity_slot = locator->slot;
  cmd->target_entity_generation = locator->entity_generation;

  sched_rq_remove(thread);
  sched_idle_leave_space(sched_current_core_or_panic());
  entity->runnable = false;
  entity->migration_state = SCHED_MIG_SOURCE_FROZEN;
  return sched_send_step(SCHED_REMOTE_MIGRATE_STAGE, cmd->target_cpu, cmd, entity, 0U);
}

/* The target has the context. Hand over ownership, then let the target run it. */
static bool sched_migration_staged(sched_rq_t *rq, const sched_remote_cmd_t *cmd) {
  sched_entity_t *entity = sched_find_entity_by_tid_local(rq, cmd->thread_id);
  bh_thread_t *thread = sched_find_thread_by_id(cmd->thread_id);
  uint32_t core = sched_current_core_or_panic();
  uint32_t home = bh_tid_identity_home_cpu(cmd->thread_id);
  if (sched_migration_is_stale(entity, thread, cmd)) {
    return sched_send_step(SCHED_REMOTE_MIGRATE_ROLLBACK, cmd->target_cpu, cmd, NULL, 0U);
  }

  if (home != core) {
    if (!sched_send_step(SCHED_REMOTE_MIGRATE_COMMIT_IDENTITY, home, cmd, NULL,
                         thread->migration_target_cpu)) {
      return false;
    }
    entity->migration_state = SCHED_MIG_OWNER_COMMIT_SENT;
    return true;
  }

  if (sched_commit_owner(thread, core, cmd->target_cpu, cmd->target_entity_slot,
                         cmd->target_entity_generation, cmd->migration_epoch) != K_OK) {
    kernel_panic("sched_migration: owner changed during a move");
  }
  if (!sched_send_step(SCHED_REMOTE_MIGRATE_ACTIVATE, cmd->target_cpu, cmd, NULL, 0U)) {
    return false; /* committing again is harmless */
  }
  entity->migration_state = SCHED_MIG_ACTIVATE_SENT;
  return true;
}

static bool sched_migration_committed(sched_rq_t *rq, const sched_remote_cmd_t *cmd) {
  sched_entity_t *entity = sched_find_entity_by_tid_local(rq, cmd->thread_id);
  if (!entity ||
      !sched_send_step(SCHED_REMOTE_MIGRATE_ACTIVATE, cmd->flags, cmd, NULL, 0U)) {
    return false;
  }
  entity->migration_state = SCHED_MIG_ACTIVATE_SENT;
  return true;
}

/* The target had no room, or still holds the entity of an earlier visit. */
static bool sched_migration_refused(sched_rq_t *rq, const sched_remote_cmd_t *cmd) {
  sched_entity_t *entity = sched_find_entity_by_tid_local(rq, cmd->thread_id);
  bh_thread_t *thread = sched_find_thread_by_id(cmd->thread_id);
  if (entity && thread && entity->migration_epoch == cmd->migration_epoch) {
    entity->migration_state = SCHED_MIG_NONE;
    __atomic_store_n(&thread->migration_state, SCHED_MIG_NONE, __ATOMIC_RELEASE);
    if (thread->state == THREAD_STATE_TERMINATED) {
      return true;
    }
    if (sched_follow_affinity(thread) != 0) {
      return false; /* it may not run here, so keep the refusal and try again later */
    }
    sched_stay_queued(rq, thread, entity);
  }
  return true;
}

/* Takes back a thread whose target went silent before COMMIT. The command stays: its
 * answer may still come, and then the target has to free its entity. */
static void sched_migration_give_up(sched_rq_t *rq, const sched_remote_cmd_t *cmd) {
  uint32_t core = sched_current_core_or_panic();
  sched_entity_t *entity = sched_find_entity_by_tid_local(rq, cmd->thread_id);
  bh_thread_t *thread = sched_find_thread_by_id(cmd->thread_id);
  if (sched_migration_is_stale(entity, thread, cmd) ||
      sched_must_go_to(thread, cmd->target_cpu)) {
    return;
  }
  if (sched_is_program(thread) && thread->kernel_work) {
    if (thread->kernel_cpu == cmd->target_cpu) {
      thread->kernel_cpu = core; /* tells sched_go_to_kernel_cpu() */
    }
  } else if (!sched_placement_allows(thread, (int)core) &&
             sched_find_allowed_cpu(thread) == UINT32_MAX) {
    return; /* no other CPU may run it, so it waits for this one */
  }

  entity->migration_epoch = ++thread->migration_epoch;
  if (sched_entity_is_moving(entity)) {
    sched_activate_migrated(thread, entity);
    return;
  }
  /* Only reserved so far: it still runs, waits or sleeps here. */
  entity->migration_state = SCHED_MIG_NONE;
  __atomic_store_n(&thread->migration_state, SCHED_MIG_NONE, __ATOMIC_RELEASE);
  if (thread->state != THREAD_STATE_TERMINATED) {
    (void)sched_follow_affinity(thread);
    sched_stay_queued(rq, thread, entity);
  }
}

#define SCHED_ANSWER_POLL_NS (10ULL * BH_KTIME_NS_PER_MS)

/* Acts on a finished command. Returns true when its slot can be released. */
bool sched_migration_advance(sched_rq_t *rq, sched_remote_cmd_t *cmd, uint32_t state) {
  if (!sched_is_move_step(cmd)) {
    return true;
  }

  if (state == SCHED_REMOTE_CMD_TIMEOUT) {
    bool committed = cmd->type != SCHED_REMOTE_MIGRATE_RESERVE &&
                     cmd->type != SCHED_REMOTE_MIGRATE_STAGE;
    if (!committed && sched_cpu_is_silent(cmd->target_cpu)) {
      sched_migration_give_up(rq, cmd);
    }
    cmd->deadline_ns = bh_deadline_after_ns(SCHED_ANSWER_POLL_NS);
    __atomic_store_n(&cmd->state, SCHED_REMOTE_CMD_PENDING, __ATOMIC_RELEASE);
    return false;
  }

  if (cmd->type == SCHED_REMOTE_MIGRATE_RESERVE) {
    return (state == SCHED_REMOTE_CMD_ACKED) ? sched_migration_reserved(rq, cmd)
                                             : sched_migration_refused(rq, cmd);
  }
  if (state != SCHED_REMOTE_CMD_ACKED) {
    if (cmd->type == SCHED_REMOTE_MIGRATE_STAGE &&
        sched_migration_is_stale(sched_find_entity_by_tid_local(rq, cmd->thread_id),
                                 sched_find_thread_by_id(cmd->thread_id), cmd)) {
      return true;
    }
    kernel_panic("sched_migration: step refused after the thread was frozen");
  }
  if (cmd->type == SCHED_REMOTE_MIGRATE_STAGE) {
    if (sched_cpu_is_silent(bh_tid_identity_home_cpu(cmd->thread_id))) {
      sched_migration_give_up(rq, cmd); /* nobody could commit */
    }
    return sched_migration_staged(rq, cmd);
  }
  if (cmd->type == SCHED_REMOTE_MIGRATE_COMMIT_IDENTITY) {
    return sched_migration_committed(rq, cmd);
  }

  sched_entity_t *entity = sched_find_entity_by_tid_local(rq, cmd->thread_id);
  if (entity && entity->migration_epoch == cmd->migration_epoch) {
    sched_free_entity(sched_current_core_or_panic(), entity);
  }
  return true;
}

int sched_migrate_tid(uint64_t tid, uint32_t target_cpu) {
  bh_thread_t *thread = sched_find_thread_by_id(tid);
  if (!thread) return -1;
  return sched_migrate_task(thread, target_cpu);
}

int sched_set_thread_preferred_node(uint64_t tid, uint8_t node_id) {
  return sched_migrate_tid(tid, node_id);
}

/* The thread leaves a CPU outside the new mask when it next yields. */
int sched_set_affinity(uint64_t tid, uint32_t mask) {
  bh_thread_t *thread = sched_find_thread_by_id(tid);
  if (!thread || mask == 0U) {
    return -1;
  }

  uint32_t current_core = sched_current_core_or_panic();
  uint32_t owner = __atomic_load_n(&thread->owner_cpu, __ATOMIC_ACQUIRE);

  if (owner != current_core) {
      sched_remote_cmd_t request = {
          .thread_id = thread->thread_id,
          .expected_thread_generation = thread->sched_generation,
      };
      return sched_send_step(SCHED_REMOTE_SET_AFFINITY, owner, &request, NULL, mask)
                 ? 0
                 : K_ERR_NO_RESOURCES;
  }
  /* Only here, because somebody else may have changed the priority in the meantime */
  if (!sched_budget_permits(thread->process, mask, thread->base_priority)) {
    return K_ERR_DENIED;
  }

  uint32_t previous = thread->affinity_mask;
  thread->affinity_mask = mask;
  int rc = sched_follow_affinity(thread);
  if (rc != 0) {
    thread->affinity_mask = previous;
  }
  return rc;
}

int sched_sys_set_affinity(uint64_t tid, uint32_t affinity_mask) {
#if defined(BHARAT_SCHED_BUDGET_REQUIRED)
  const bh_thread_t *thread = sched_find_thread_by_id(tid);
  if (thread && !sched_budget_permits(thread->process, affinity_mask, thread->base_priority)) {
    return K_ERR_DENIED;
  }
#endif
  return sched_set_affinity(tid, affinity_mask);
}



int sched_quarantine_thread(bh_thread_t *thread, uint32_t reason) {
  if (!thread) return -1;

  uint32_t current_core = sched_current_core_or_panic();
  if (__atomic_load_n(&thread->owner_cpu, __ATOMIC_ACQUIRE) != current_core &&
      !sched_entity_is_moving(sched_find_entity_by_tid_local(sched_local_rq(), thread->thread_id))) {
      kernel_panic("sched_quarantine_thread: executing on non-owner CPU");
  }

  thread->state = THREAD_STATE_QUARANTINED;
  thread->owner_state = THREAD_OWNER_QUARANTINED;
  thread->pending_fault = (thread_fault_t)reason;

  sched_rq_remove(thread);

  return 0;
}

int sched_quarantine_tid(uint64_t tid, uint32_t reason) {
  bh_thread_t *thread = sched_find_thread_by_id(tid);
  if (!thread) return -1;

  uint32_t current_core = sched_current_core_or_panic();
  uint32_t owner = __atomic_load_n(&thread->owner_cpu, __ATOMIC_ACQUIRE);

  if (owner != current_core) {
      sched_remote_cmd_t *cmd = sched_allocate_outbound_cmd();
      if (!cmd) return K_ERR_NO_RESOURCES;
      cmd->type = SCHED_REMOTE_QUARANTINE;
      cmd->source_cpu = current_core;
      cmd->target_cpu = owner;
      cmd->thread_id = thread->thread_id;
      cmd->expected_thread_generation = thread->sched_generation;
      cmd->flags = reason;
      cmd->state = SCHED_REMOTE_CMD_PENDING;

      kstatus_t status = sched_remote_submit(owner, cmd);
      if (status != K_OK) {
          sched_remote_cmd_release(cmd);
          return status;
      }
      return 0;
  }

  return sched_quarantine_thread(thread, reason);
}

int sched_request_handoff_tid(uint64_t tid, uint32_t target_cpu, uint32_t auth_token) {
  bh_thread_t *thread = sched_find_thread_by_id(tid);
  if (!thread || !sched_core_id_valid(target_cpu)) {
    return -1;
  }

  uint32_t current_core = sched_current_core_or_panic();
  uint32_t owner = __atomic_load_n(&thread->owner_cpu, __ATOMIC_ACQUIRE);

  if (owner != current_core) {
    sched_remote_cmd_t *cmd = sched_allocate_outbound_cmd();
    if (!cmd) return K_ERR_NO_RESOURCES;
    cmd->type = SCHED_REMOTE_HANDOFF;
    cmd->source_cpu = current_core;
    cmd->target_cpu = target_cpu;
    cmd->thread_id = thread->thread_id;
    cmd->expected_thread_generation = thread->sched_generation;
    cmd->flags = auth_token;
    cmd->state = SCHED_REMOTE_CMD_PENDING;

    kstatus_t status = sched_remote_submit(owner, cmd);
    if (status != K_OK) {
        sched_remote_cmd_release(cmd);
        return status;
    }
    return 0;
  }

  if (target_cpu == current_core) {
    return -1;
  }

  thread_slot_t *slot = sched_find_thread_slot_by_tid(thread->thread_id);
  if (!slot) {
    return -1;
  }

  hal_irq_state_t irq_state = hal_irq_save_disable();

  if (thread->state != THREAD_STATE_READY) {
    hal_irq_restore(irq_state);
    return -2;
  }

  sched_rq_t *rq = sched_local_rq();

  if (slot->is_on_runqueue != 0U) {
    if (rq->policy == SCHED_POLICY_CLOUD_FAIR) {
      sched_cfs_dequeue(rq, thread);
    } else if (rq->policy == SCHED_POLICY_EDF) {
      sched_edf_dequeue(rq, thread);
    } else {
      list_del(&slot->run_node);
      list_init(&slot->run_node);
      sched_ready_bitmap_clear_if_empty(rq, thread->priority);
    }
    slot->is_on_runqueue = 0U;
    if (rq->runnable_count > 0U) {
      rq->runnable_count--;
    }
  }

  thread->state = THREAD_STATE_REMOTE_HANDOFF_PENDING;

  hal_irq_restore(irq_state);

  mk_channel_t channel;
  if (mk_get_channel(current_core, target_cpu, &channel) != 0) {
    hal_irq_state_t irq_state = hal_irq_save_disable();
    thread->state = THREAD_STATE_READY;
    if (rq->policy == SCHED_POLICY_CLOUD_FAIR) {
      sched_cfs_enqueue(rq, thread);
    } else if (rq->policy == SCHED_POLICY_EDF) {
      sched_edf_enqueue(rq, thread);
    } else {
      list_add(&slot->run_node, &rq->ready_queue[thread->priority]);
      sched_ready_bitmap_set(rq, thread->priority);
    }
    slot->is_on_runqueue = 1U;
    rq->runnable_count++;
    hal_irq_restore(irq_state);
    return -3;
  }

  mk_msg_thread_handoff_t payload = {
    .thread_id = thread->thread_id,
    .source_core = current_core,
    .target_core = target_cpu,
    .priority = thread->priority,
    .flags = 0
  };

  urpc_msg_t msg = {
    .type = MK_MSG_THREAD_HANDOFF_REQ,
    .payload_size = sizeof(payload),
    .src_core = current_core,
    .dst_core = target_cpu,
    .auth_token = auth_token
  };
  __builtin_memcpy(msg.payload_data, &payload, sizeof(payload));

  int ret = mk_send_message(&channel, msg.type, msg.payload_data, msg.payload_size);
  if (ret != 0) {
      hal_irq_state_t irq_state = hal_irq_save_disable();
      thread->state = THREAD_STATE_READY;
      if (rq->policy == SCHED_POLICY_CLOUD_FAIR) {
        sched_cfs_enqueue(rq, thread);
      } else if (rq->policy == SCHED_POLICY_EDF) {
        sched_edf_enqueue(rq, thread);
      } else {
        list_add(&slot->run_node, &rq->ready_queue[thread->priority]);
        sched_ready_bitmap_set(rq, thread->priority);
      }
      slot->is_on_runqueue = 1U;
      rq->runnable_count++;
      hal_irq_restore(irq_state);
      return -4;
  }

  return 0;
}
