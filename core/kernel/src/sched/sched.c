#include "sched/sched.h"
#include "arch/thread_pointer.h"
#include <bharat/cpu_local.h>
#include "sched/sched_deg.h"

#include "sched/algo_matrix.h"
#include "../../staging/formal/formal_verif.h"
#include "capability.h"
#include "core/multikernel.h"
#include "hal/hal.h"
#include "kernel_safety.h"
#include "list.h"
#include "panic.h"
#include "arch/context_switch.h"
#include "console/console_core.h"
#include "arch/arch_ext_state.h"
#include "arch/arch_cpu_caps.h"
#include "slab.h"
#include "ipc_async.h"
#include "ipc_endpoint.h"
#include "mm/mm_aspace_switch.h"
#include "mm/rt_pool.h"
#include "personality/personality_hooks.h"

#include <stddef.h>
#include <stdint.h>
#include "lib/base/string.h"

#include "sched_internal.h"

#define SCHED_DEFAULT_SLICE_MS 10U

// Removed core_runqueue_t definition from here as it's now in sched.h as sched_rq_t
// Removed static core_runqueue_t g_runqueues

static volatile uint64_t g_next_thread_id = 1U;
static volatile uint64_t g_next_process_id = 1U;

uint64_t sched_processes_created(void) {
  return atomic64_load_ptr(&g_next_process_id) - 1U;
}




uint8_t g_sched_initialized = 0U;
uint8_t g_sched_runtime_protected = 0U;
uint32_t g_active_core_count = 1U;

#if defined(BHARAT_ENABLE_KERNEL_SELFTESTS)
uint32_t g_sched_test_core_count = 1U;
#endif

void fv_secure_context_switch(void *next_thread_frame) __attribute__((weak));
void sched_ready_bitmap_set(sched_rq_t *rq, uint32_t prio);
void sched_ready_bitmap_clear_if_empty(sched_rq_t *rq, uint32_t prio);
int sched_pick_priority_from_bitmap(const sched_rq_t *rq, int highest);

// CFS Functions
void sched_cfs_enqueue(sched_rq_t *rq, bh_thread_t *thread);
void sched_cfs_dequeue(sched_rq_t *rq, bh_thread_t *thread);
bh_thread_t *sched_cfs_pick_next(sched_rq_t *rq);
void sched_cfs_update_vruntime(sched_rq_t *rq, bh_thread_t *thread, uint64_t delta_exec);

// EDF Functions
void sched_edf_enqueue(sched_rq_t *rq, bh_thread_t *thread);
void sched_edf_dequeue(sched_rq_t *rq, bh_thread_t *thread);
bh_thread_t *sched_edf_pick_next(sched_rq_t *rq);

void sched_validate_rq(sched_rq_t *rq);

#include "hal/hal_discovery.h"
#include "hal/hal_timer.h"

static uint32_t sched_configured_core_count(void) {
#if defined(TESTING)
  uint32_t test_cores = g_sched_test_core_count;
  if (test_cores == 0U) {
    test_cores = 1U;
  }
  if (test_cores > MAX_SUPPORTED_CORES) {
    test_cores = MAX_SUPPORTED_CORES;
  }
  return test_cores;
#else
  system_discovery_t* discovery = hal_get_system_discovery();
  if (discovery && discovery->topology.cpu_count > 0) {
    uint32_t count = discovery->topology.cpu_count;
    if (count > MAX_SUPPORTED_CORES) {
        count = MAX_SUPPORTED_CORES;
    }
    return count;
  }
  return 1U;
#endif
}

int sched_mark_thread_terminated(bh_thread_t *thread) {
  if (!thread) {
    return -1;
  }
  /* Checked before the owner, which the home CPU changes in the middle of a move. */
  if (thread->visiting ||
      sched_entity_is_moving(sched_find_entity_by_tid_local(sched_local_rq(), thread->thread_id))) {
    /* It ends when its kernel work is complete, or on arrival at the target CPU. */
    __atomic_store_n(&thread->terminate_pending, true, __ATOMIC_RELEASE);
    return 0;
  }
  uint32_t current_core = sched_current_core_or_panic();
  if (__atomic_load_n(&thread->owner_cpu, __ATOMIC_ACQUIRE) != current_core) {
      kernel_panic("sched_mark_thread_terminated: executing on non-owner CPU");
  }
  thread_slot_t *slot = sched_find_thread_slot_by_tid(thread->thread_id);
  if (!slot) {
    return -1;
  }
  if (slot->is_bootstrap != 0U) {
    return -1;
  }
  if (thread->state == THREAD_STATE_TERMINATED) {
    return 0;
  }

  hal_irq_state_t irq_state = hal_irq_save_disable();
  thread->state = THREAD_STATE_TERMINATED;
  /* This CPU is still on the running thread's stack; sched_switch_to() retires it. */
  sched_detach_thread_from_queues(slot);
  if (thread != sched_current_thread()) {
    sched_retire_thread(slot);
    sched_flush_retired_threads();
  }
  hal_irq_restore(irq_state);
  return 0;
}

extern bool sched_is_core_admissible(bh_thread_t *t, int cpu_id);



static void sched_idle_task(void) {
  sched_idle_loop();
}

#if defined(BHARAT_KERNEL_PROFILE_RT)
/* This thread slept, and only a timer interrupt can have woken it. */
static void sched_report_rt_ready(void) {
  static const char ready[] =
      "RT_TIMER: ACTIVE\nRT_IRQ: ACTIVE\nRT_SCHEDULER: ACTIVE\n";
  uint64_t before = sched_get_ticks();
  sched_sleep(1U);
  if (sched_get_ticks() > before) {
    console_write_raw(ready, sizeof(ready) - 1U);
  }
}
#endif

static void sched_monitor_task(void) {
  uint32_t core_id = hal_cpu_get_id();
  uint64_t last_check = 0;
#if defined(BHARAT_KERNEL_PROFILE_RT)
  bool reported = false;
#endif
  while (1) {
    uint64_t now = sched_get_ticks();
    if (now - last_check >= 1000) {
      last_check = now;
      // Monitor logic placeholder
      if (core_id == 0) {
        // BSP monitor might do system-wide coordination
      }
    }
    if (g_cpu_locals[core_id].runqueue.tick_running) {
#if defined(BHARAT_KERNEL_PROFILE_RT)
      if (core_id == 0U && !reported) {
        reported = true;
        sched_report_rt_ready();
      }
#endif
      sched_smp_check_run(core_id);
#if defined(BHARAT_SMP_FAULT_TEST)
      sched_fault_check_start(core_id);
#endif
#if defined(BHARAT_SMP_BENCHMARK)
      smp_bench_start(core_id);
#endif
      sched_finish_ended_processes();
      cap_remote_retry();
      sched_report_silence();
      kmem_return_stock();
      if (core_id == 0U) {
        (void)kmem_return_pages();
        rt_pool_report();
      }
      sched_sleep(1000U);
    } else {
      bh_thread_yield(); /* nothing would end a sleep */
    }
  }
}

void sched_thread_exit_trampoline(void) {
  bh_thread_t *current = sched_current_thread();
  if (current) {
    (void)sched_mark_thread_terminated(current);
    sched_reschedule();
  }
  while (1) {
    hal_cpu_halt();
  }
}

void sched_reset_core_runqueues(void) {
  for (uint32_t core = 0; core < g_active_core_count; ++core) {
    sched_rq_t *rq = &g_cpu_locals[core].runqueue;
    rq->policy = SCHED_POLICY_PRIORITY;
    rq->current_thread = NULL;
    rq->idle_thread = NULL;
    g_cpu_locals[core].runqueue.total_ticks = 0U;
    rq->irq_work = NULL;
    rq->deferred_ticks = 0U;
    rq->irq_from_kernel = false;
    rq->idle_in_irq = false;
    rq->idle_irq_pending = false;
    rq->move_needs_switch = false;
    rq->ready_added = false;
    rq->tick_running = false;
    rq->tick_stopped = false;
    rq->tick_counted = false;
    rq->idle_for_a_tick = false;
    rq->tick_time = 0U;
    rq->tick_length = 0U;
    rq->served = 0U;
    memset(rq->watched, 0, sizeof(rq->watched));
    rq->user_ticks = 0U;
    rq->busy_ticks = 0U;
    rq->context_switches = 0U;
    rq->runnable_count = 0U;
    rq->throttled = 0U;
    rq->resched_pending = 0U;
    rq->remote_enqueues = 0U;
    rq->ipi_sent = 0U;
    rq->ipi_coalesced = 0U;
    rq->inbox_drains = 0U;
    rq->remote_preemptions = 0U;
    spin_lock_init(&rq->lock);
    list_init(&rq->sleeping_list);
    list_init(&rq->blocked_list);
    list_init(&rq->retired_list);

    if (SCHED_HAS_OTHER_CPUS) {
        sched_cmd_ring_init(&rq->remote.cmd_ring, rq->remote.cmd_slots, SCHED_REMOTE_CMD_CAPACITY);
    }
    rq->remote.resched_pending = 0U;
    rq->remote.submitted = 0U;
    rq->remote.consumed = 0U;
    rq->remote.full = 0U;
    rq->remote.ipi_sent = 0U;
    rq->remote.ipi_coalesced = 0U;

    for (uint32_t w = 0; w < SCHED_CMD_BITMAP_WORDS; ++w) {
        rq->outbound_alloc_bitmap[w] = 0U;
    }

    for (uint32_t i = 0; i < SCHED_REMOTE_CMD_CAPACITY; ++i) {
        rq->outbound_cmds[i].handle.slot = i;
        rq->outbound_cmds[i].handle.origin_cpu = core;
        rq->outbound_cmds[i].handle.generation = 1;
        rq->outbound_cmds[i].state = SCHED_REMOTE_CMD_EMPTY;
    }

    rq->load_snapshot.runnable_count = 0;
    rq->load_snapshot.load_seq = 0;
    for (uint32_t p = 0; p < MAX_PRIORITY_LEVELS; ++p) {
      list_init(&rq->ready_queue[p]);
    }
    rq->ready_bitmap = 0U;
    rq->edf_runqueue.rb_node = NULL;
    rq->rt_budget_used = 0U;
    rq->rt_budget_total = 0U;

    rq->reap_head = UINT32_MAX;
    rq->reap_tail = UINT32_MAX;

    if (!rq->threads) rq->threads = (struct thread_slot*)kmalloc(sizeof(thread_slot_t) * SCHED_MAX_THREADS);
    if (!rq->processes) rq->processes = (struct process_slot*)kmalloc(sizeof(process_slot_t) * SCHED_MAX_PROCESSES);
    if (!rq->bootstrap_threads) rq->bootstrap_threads = (struct thread_slot*)kmalloc(sizeof(thread_slot_t) * SCHED_BOOTSTRAP_THREAD_TYPES);
    if (!rq->bootstrap_stacks) rq->bootstrap_stacks = (uint8_t*)kmalloc(KERNEL_STACK_SIZE * SCHED_BOOTSTRAP_THREAD_TYPES);
    if (!rq->mutex_owners) rq->mutex_owners = kmalloc(sizeof(mutex_owner_entry_t) * SCHED_MAX_THREADS);
    if (!rq->pending_suggestions) rq->pending_suggestions = kmalloc(sizeof(suggestion_queue_t));

    if (!rq->threads || !rq->processes || !rq->bootstrap_threads || !rq->bootstrap_stacks || !rq->mutex_owners || !rq->pending_suggestions) {
        kernel_panic("sched_reset_core_runqueues kmalloc failed");
    }

    rq->free_thread_head = 0U;
    for (size_t i = 0; i < SCHED_MAX_THREADS; ++i) {
        ((thread_slot_t*)rq->threads)[i].in_use = 0U;
        ((thread_slot_t*)rq->threads)[i].is_bootstrap = 0U;
        ((thread_slot_t*)rq->threads)[i].generation = 0U;
        ((thread_slot_t*)rq->threads)[i].next_free = (i + 1U < SCHED_MAX_THREADS) ? (uint32_t)(i + 1U) : UINT32_MAX;
        ((thread_slot_t*)rq->threads)[i].reap_next = UINT32_MAX;
        ((thread_slot_t*)rq->threads)[i].reap_pending = 0U;
    }

    rq->free_process_head = 0U;
    for (size_t i = 0; i < SCHED_MAX_PROCESSES; ++i) {
        ((process_slot_t*)rq->processes)[i].in_use = 0U;
        ((process_slot_t*)rq->processes)[i].next_free = (i + 1U < SCHED_MAX_PROCESSES) ? (uint32_t)(i + 1U) : UINT32_MAX;
    }

    memset(rq->bootstrap_threads, 0, sizeof(thread_slot_t) * SCHED_BOOTSTRAP_THREAD_TYPES);
    memset(rq->mutex_owners, 0, sizeof(mutex_owner_entry_t) * SCHED_MAX_THREADS);
    memset(rq->pending_suggestions, 0, sizeof(suggestion_queue_t));

    rq->free_entity_head = 0U;
    for (size_t i = 0; i < SCHED_MAX_LOCAL_ENTITIES; ++i) {
        rq->entities[i].in_use = 0U;
        rq->entities[i].generation = 0U;
        rq->entities[i].next_free = (i + 1U < SCHED_MAX_LOCAL_ENTITIES) ? (uint32_t)(i + 1U) : UINT32_MAX;
    }

    for (size_t i = 0; i < SCHED_REMOTE_CMD_CAPACITY; ++i) {
        rq->completions[i].state = SCHED_REMOTE_CMD_EMPTY;
        rq->completions[i].generation = 0U;
    }

    rq->recent_txn_head = 0U;
    for (size_t i = 0; i < SCHED_RECENT_TXN_COUNT; ++i) {
        rq->recent_txns[i].handle.slot = 0xFFFF;
        rq->recent_txns[i].handle.origin_cpu = 0xFFFF;
        rq->recent_txns[i].handle.generation = 0;
    }
  }
}

static bh_thread_t *sched_create_bootstrap_thread(bh_process_t *parent,
                                                uint32_t core,
                                                uint32_t kind,
                                                void (*entry_point)(void),
                                                uint32_t priority,
                                                uint8_t enqueue) {
  sched_rq_t *rq = &g_cpu_locals[core].runqueue;
  thread_slot_t *slot = &((thread_slot_t*)rq->bootstrap_threads)[kind];
  memset(slot, 0, sizeof(*slot));
  slot->in_use = 1U;
  slot->is_bootstrap = 1U;
  slot->generation = 1U;

  uint32_t slot_idx = SCHED_MAX_THREADS + kind;
  slot->thread.thread_id =
      ((uint64_t)slot->generation << 32)
    | ((uint64_t)core << 16)
    | slot_idx;

  slot->thread.process_id = parent ? parent->process_id : 0U;
  slot->thread.process = parent;
  slot->thread.constraints.cpu_mask = 0xFFFFFFFF; // Admissible everywhere by default
  slot->thread.home_core_id = core;
  slot->thread.kernel_cpu = core;
  slot->thread.generation = 1U;
  slot->thread.sched_generation = 1U;
  slot->thread.personality = BH_PERSONALITY_NATIVE;
  slot->thread.state = THREAD_STATE_READY;
  slot->thread.priority = priority;
  slot->thread.base_priority = priority;
  slot->thread.time_slice_ms = SCHED_DEFAULT_SLICE_MS;
  slot->thread.bound_core_id = core;
  slot->thread.affinity_mask = (1U << core);
  slot->thread.cpu_context = &slot->context;

  uint8_t *stacks = (uint8_t*)rq->bootstrap_stacks;
  slot->thread.kernel_stack = (virt_addr_t)(uintptr_t)&stacks[kind * KERNEL_STACK_SIZE];

  arch_prepare_initial_context(
      &slot->context, entry_point,
      (uint64_t)(uintptr_t)&stacks[kind * KERNEL_STACK_SIZE] + KERNEL_STACK_SIZE);

  ai_sched_init_context(&slot->ai_ctx);
  slot->ai_ctx.thread_id = (uint32_t)slot->thread.thread_id;
  slot->thread.ai_sched_ctx = &slot->ai_ctx;
  list_init(&slot->run_node);
  list_init(&slot->wait_node);

  if (kind == SCHED_BOOTSTRAP_IDLE) {
    slot->thread.flags |= BH_THREAD_FLAG_IDLE;
  } else {
    slot->thread.flags |= BH_THREAD_FLAG_KERNEL_PERCPU;
  }

  if (enqueue != 0U && sched_enqueue(&slot->thread, core) != 0) {
    return NULL;
  }
  return &slot->thread;
}

void sched_init(void) {
  (void)sched_global_init(sched_configured_core_count());
}

int sched_global_init(uint32_t core_count) {
  /*
   * Ownership: global scheduler bootstrap is BSP-owned.  This call reserves
   * and initializes every bounded per-core runqueue before AP launch; later
   * sched_cpu_online() calls may only publish the caller's own runqueue.
   */
  if (g_sched_initialized != 0U) {
    return (core_count <= g_active_core_count) ? 0 : -1;
  }
  if (core_count == 0U) {
    return -1;
  }
  if (core_count > MAX_SUPPORTED_CORES) {
    core_count = MAX_SUPPORTED_CORES;
  }

  g_active_core_count = core_count;

  g_next_thread_id = 1U;
  g_next_process_id = 1U;

  bh_sched_diag_init();
  sched_reset_core_runqueues();

  bh_process_t *idle_process = process_create("idle_process");
  if (!idle_process) {
    return -1;
  }
  for (uint32_t core = 0; core < g_active_core_count; ++core) {
    bh_thread_t *idle = sched_create_bootstrap_thread(
        idle_process, core, SCHED_BOOTSTRAP_IDLE, sched_idle_task, 0U, 0U);
    if (!idle) {
      return -1;
    }
    g_cpu_locals[core].runqueue.idle_thread = idle;
    g_cpu_locals[core].runqueue.current_thread = idle;
#if !defined(TESTING)
    if (!sched_create_bootstrap_thread(idle_process, core, SCHED_BOOTSTRAP_MONITOR,
                                       sched_monitor_task, 2U, 1U)) {
      return -1;
    }
#endif
  }
  g_sched_initialized = 1U;
  return (g_sched_initialized != 0U) ? 0 : -1;
}

int sched_cpu_prepare(uint32_t cpu_id) {
  if (g_sched_initialized == 0U || cpu_id >= g_active_core_count) {
    return -1;
  }
  return 0;
}

int sched_cpu_online(uint32_t cpu_id) {
  /*
   * Per-core online is core-local: do not reset or allocate foreign runqueues
   * from an AP.  Global runqueue storage was reserved by sched_global_init().
   */
  if (sched_cpu_prepare(cpu_id) != 0) {
    return -1;
  }
  return 0;
}

int sched_system_enable(void) {
  if (g_sched_initialized == 0U) {
    return -1;
  }
  /*
   * After boot publishes the scheduler, destructive selftest resets are
   * forbidden: runtime tests may exercise scheduler APIs, but cannot clear
   * live idle/init threads or process address spaces.
   */
  g_sched_runtime_protected = 1U;
  return 0;
}

int sched_start_local(uint32_t tick_hz) {
  rt_pool_reserve();
  sched_rq_t *rq = sched_local_rq();
  hal_irq_state_t irq_state = hal_irq_save_disable();
  int rc = hal_timer_tick_start(tick_hz);
  rq->tick_hz = tick_hz;
  sched_tick_init(rq);
  rq->tick_running = (rc == 0);
  hal_irq_restore(irq_state);
  return rc;
}

/* Takes the reference to the account, also if it fails */
static bh_process_t *process_create_with(const char *name, struct mem_account *account) {
  (void)name;
  process_slot_t *slot = account ? sched_find_free_process_slot() : NULL;
  if (!slot) {
    mem_account_put(account);
    return NULL;
  }

  uint32_t current_core = sched_current_core_or_panic();
  sched_rq_t *rq = &g_cpu_locals[current_core].runqueue;

  slot->in_use = 1U;
  slot->ended = false;
  slot->process.process_id = atomic64_fetch_and_add_ptr(&g_next_process_id, 1);
  slot->process.addr_space = mm_create_address_space();
  slot->process.old_space = NULL;
  slot->process.main_thread = NULL;
  slot->process.launch_event_cap = 0U;
  slot->process.cpu_limit = 0U;
  slot->process.priority_limit = 0U;
#if defined(BHARAT_KMEM_ALLOCATOR_RT_POOL)
  memset(slot->process.rt_part, 0, sizeof(slot->process.rt_part));
#endif
#if SCHED_HAS_BUDGETS
  memset(slot->process.budget_on, 0, sizeof(slot->process.budget_on));
#endif
  slot->process.launching = false;
  slot->process.ending = false;
  slot->process.threads = 0U;
  slot->process.entry_point = 0U;
  slot->process.first_thread_id = 0U;
  slot->process.first_thread_status = 0;
  slot->process.end_reason = PROCESS_RUNS;
  slot->process.end_status = 0;
  slot->process.end_recorded = 0U;
  slot->process.exit_endpoint = 0U;
  slot->process.security_sandbox_ctx = NULL;
  slot->process.exit_source = NULL;
  slot->process.thread_run_ns = 0U;
  slot->process.thread_send_ns = 0U;
  slot->process.unattended = false;
  slot->process.ended_usage = (sched_usage_t){0};
  slot->process.account = account;
  slot->process.starter = NULL;
  slot->process.personality_data = NULL;
  slot->process.brk_start = 0;
  slot->process.brk_current = 0;
  slot->process.personality.kind = BH_PERSONALITY_NATIVE;
  slot->process.personality.error_domain = BH_ERROR_DOMAIN_NATIVE;
  slot->process.personality.handle_space = BH_HANDLE_SPACE_NATIVE;
  slot->process.personality.abi_flags = 0U;
  slot->process.personality_ops = personality_get_current_ops();

  // Explicit multikernel ownership metadata
  slot->process.owner_core_id = current_core;
  slot->process.object_id = slot->process.process_id;

  if (!slot->process.addr_space ||
      aspace_set_account(slot->process.addr_space, slot->process.account) != K_OK ||
      cap_table_init_for_process(&slot->process) != 0) {
    if (slot->process.addr_space) (void)aspace_destroy(slot->process.addr_space);
    slot->process.addr_space = NULL;
    mem_account_put(slot->process.account);
    slot->process.account = NULL;
    slot->in_use = 0U;
    uint32_t idx = (uint32_t)(slot - (process_slot_t*)rq->processes);
    slot->next_free = rq->free_process_head;
    rq->free_process_head = idx;
    return NULL;
  }

  return &slot->process;
}

bh_process_t *process_create(const char *name) {
  return process_create_with(name, mem_account_create(mem_account_default_limit()));
}

/* What a program may have of a table that all programs share */
static uint32_t object_limit(const struct mem_account *starter, mem_account_object_t kind,
                             uint32_t table_size) {
  const uint32_t limit = __atomic_load_n(&starter->object_limit[kind], __ATOMIC_RELAXED);
  return limit < table_size / 4U ? limit : table_size / 4U;
}

kstatus_t process_create_for(const char *name, struct mem_account *starter, bh_process_t **out) {
  kstatus_t status = mem_account_take_object(starter, MEM_ACCOUNT_PROCESSES);
  if (status != K_OK) return status;
  const size_t limit = __atomic_load_n(&starter->limit, __ATOMIC_RELAXED);
  const size_t default_limit = mem_account_default_limit();
  bh_process_t *process =
      process_create_with(name, mem_account_create(limit < default_limit ? limit : default_limit));
  if (!process) {
    mem_account_give_object(starter, MEM_ACCOUNT_PROCESSES);
    return K_ERR_NO_RESOURCES;
  }
  process->starter = mem_account_get(starter);
  process->account->object_limit[MEM_ACCOUNT_ENDPOINTS] =
      object_limit(starter, MEM_ACCOUNT_ENDPOINTS, BHARAT_IPC_ENDPOINTS_PER_CORE);
  process->account->object_limit[MEM_ACCOUNT_PROCESSES] =
      object_limit(starter, MEM_ACCOUNT_PROCESSES, SCHED_MAX_PROCESSES);
  process->account->object_limit[MEM_ACCOUNT_THREADS] =
      object_limit(starter, MEM_ACCOUNT_THREADS, SCHED_MAX_THREADS);
  *out = process;
  return K_OK;
}

kstatus_t process_create_copy(const bh_process_t *original, bh_process_t **out) {
  struct mem_account *account = original->account;
  kstatus_t status = mem_account_take_object(account, MEM_ACCOUNT_PROCESSES);
  if (status != K_OK) return status;
  bh_process_t *process = process_create_with(NULL, mem_account_get(account));
  if (!process) {
    mem_account_give_object(account, MEM_ACCOUNT_PROCESSES);
    return K_ERR_NO_RESOURCES;
  }
  process->starter = mem_account_get(account);
  process->cpu_limit = original->cpu_limit;
  process->priority_limit = original->priority_limit;
  process->entry_point = original->entry_point;
  process->brk_start = original->brk_start;
  process->brk_current = original->brk_current;
  process->personality = original->personality;
  process->personality_ops = original->personality_ops;
  *out = process;
  return K_OK;
}



static bh_thread_t *create_thread(bh_process_t *parent, void (*entry_point)(void)) {
  struct mem_account *account = parent ? parent->account : NULL;
  if (mem_account_take_object(account, MEM_ACCOUNT_THREADS) != K_OK) {
    return NULL;
  }
  thread_slot_t *slot = sched_find_free_thread_slot();
  if (!slot) {
    mem_account_give_object(account, MEM_ACCOUNT_THREADS);
    return NULL;
  }

  uint32_t current_core = sched_current_core_or_panic();
  sched_rq_t *rq = &g_cpu_locals[current_core].runqueue;

  uint32_t slot_idx = (uint32_t)(slot - (thread_slot_t*)rq->threads);
  uint32_t prev_gen = slot->generation;
  memset(slot, 0, sizeof(*slot));
  slot->generation = prev_gen + 1U;
  if (slot->generation == 0U) {
    slot->generation++;
  }
  slot->in_use = 1U;

  slot->thread.thread_id =
      ((uint64_t)slot->generation << 32)
    | ((uint64_t)current_core << 16)
    | slot_idx;

  slot->thread.process_id = parent ? parent->process_id : 0U;
  slot->thread.process = parent;
  slot->thread.home_core_id = current_core;
  slot->thread.kernel_cpu = current_core;
  slot->thread.owner_cpu = current_core;
  slot->thread.generation = slot->generation;
  slot->thread.sched_generation = slot->generation;
  slot->thread.personality = BH_PERSONALITY_NATIVE;
  slot->thread.state = THREAD_STATE_READY;
  slot->thread.priority = 1U;
  slot->thread.base_priority = 1U;
  slot->thread.cpu_time_consumed = 0U;
  slot->thread.time_slice_ms = SCHED_DEFAULT_SLICE_MS;
  slot->thread.numa_affinity.policy = NUMA_POLICY_LOCAL_PREFERRED;
  slot->thread.numa_affinity.target_node = NUMA_NODE_LOCAL;
  slot->thread.numa_affinity.interleave_mask = 0U;
  slot->thread.bound_core_id = current_core;
  slot->thread.affinity_mask = SCHED_AFFINITY_ANY;

  // Initialize constraints with sane defaults
  slot->thread.constraints.cpu_mask = SCHED_AFFINITY_ANY;
  slot->thread.constraints.flags = 0;
  slot->thread.constraints.latency_target_us = 0;
  slot->thread.constraints.energy_budget_uw = 0;

  slot->thread.priority = 1U; // Default priority
  slot->thread.base_priority = 1U;
  slot->thread.absolute_deadline_ms = 0; // 0 indicates no absolute deadline set yet

  // RT attributes defaults
  slot->thread.rt_attr.wcet_ms = 0;
  slot->thread.rt_attr.period_ms = 0;
  slot->thread.rt_attr.deadline_ms = 0;

  slot->thread.wake_deadline_ms = 0U;
  slot->thread.context_switch_count = 0U;
  slot->creation_core_id = current_core;

  void *stack = NULL;
  if (mem_account_charge(account, KERNEL_STACK_SIZE) == K_OK) {
    stack = kmalloc(KERNEL_STACK_SIZE);
    if (!stack) mem_account_uncharge(account, KERNEL_STACK_SIZE);
  }
  if (!stack) {
    mem_account_give_object(account, MEM_ACCOUNT_THREADS);
    slot->in_use = 0U;
    uint32_t idx = (uint32_t)(slot - (thread_slot_t*)rq->threads);
    slot->next_free = rq->free_thread_head;
    rq->free_thread_head = idx;
    return NULL;
  }

  slot->thread.kernel_stack = (virt_addr_t)(uintptr_t)stack;
  uint64_t stack_top = (uint64_t)(uintptr_t)stack + KERNEL_STACK_SIZE;

  slot->thread.cpu_context = &slot->context;
  arch_prepare_initial_context(&slot->context, entry_point, stack_top);

  // Initialize architecture-specific extended CPU state (e.g. FPU/Vector)
  if (arch_ext_state_thread_init(&slot->thread) != 0) {
    kfree(stack);
    mem_account_uncharge(account, KERNEL_STACK_SIZE);
    mem_account_give_object(account, MEM_ACCOUNT_THREADS);
    slot->in_use = 0U;
    uint32_t idx = (uint32_t)(slot - (thread_slot_t*)rq->threads);
    slot->next_free = rq->free_thread_head;
    rq->free_thread_head = idx;
    return NULL;
  }

  slot->thread.stack_account = mem_account_get(account);

  ai_sched_init_context(&slot->ai_ctx);
  slot->ai_ctx.thread_id = (uint32_t)slot->thread.thread_id;
  slot->thread.ai_sched_ctx = &slot->ai_ctx;

  list_init(&slot->run_node);
  list_init(&slot->wait_node);

  if (parent) {
    ++parent->threads;
    if (parent->first_thread_id == 0U) {
      parent->first_thread_id = slot->thread.thread_id;
      parent->main_thread = &slot->thread;
    }
  }

  return &slot->thread;
}

/* The stack alone is larger than any reserved object. */
bh_thread_t *thread_create_detached(bh_process_t *parent, void (*entry_point)(void)) {
  rt_pool_setup_begin();
  bh_thread_t *thread = create_thread(parent, entry_point);
  rt_pool_setup_end();
  return thread;
}

bh_thread_t *thread_create(bh_process_t *parent, void (*entry_point)(void)) {
  bh_thread_t *thread = thread_create_detached(parent, entry_point);
  if (thread && entry_point != (void (*)(void))sched_idle_task &&
      sched_enqueue(thread, thread->bound_core_id) != 0) {
    (void)thread_destroy(thread); /* it could never run */
    return NULL;
  }
  return thread;
}



bh_thread_t *sched_find_mutex_owner(void *mutex) {
  if (!mutex) {
    return NULL;
  }
  uint32_t current_core = sched_current_core_or_panic();
  sched_rq_t *rq = &g_cpu_locals[current_core].runqueue;
  mutex_owner_entry_t *owners = (mutex_owner_entry_t *)rq->mutex_owners;

  for (size_t i = 0; i < SCHED_MAX_THREADS; ++i) {
    if (owners[i].mutex == mutex) {
      return owners[i].owner;
    }
  }

  return NULL;
}

void sched_register_mutex_owner(void *mutex, bh_thread_t *owner) {
  if (!mutex) {
    return;
  }
  uint32_t current_core = sched_current_core_or_panic();
  sched_rq_t *rq = &g_cpu_locals[current_core].runqueue;
  mutex_owner_entry_t *owners = (mutex_owner_entry_t *)rq->mutex_owners;

  for (size_t i = 0; i < SCHED_MAX_THREADS; ++i) {
    if (owners[i].mutex == mutex || owners[i].mutex == NULL) {
      owners[i].mutex = mutex;
      owners[i].owner = owner;
      return;
    }
  }
}

void sched_unregister_mutex_owner(void *mutex, bh_thread_t *owner) {
  if (!mutex) {
    return;
  }
  uint32_t current_core = sched_current_core_or_panic();
  sched_rq_t *rq = &g_cpu_locals[current_core].runqueue;
  mutex_owner_entry_t *owners = (mutex_owner_entry_t *)rq->mutex_owners;

  for (size_t i = 0; i < SCHED_MAX_THREADS; ++i) {
    if (owners[i].mutex == mutex &&
        (owner == NULL || owners[i].owner == owner)) {
      owners[i].mutex = NULL;
      owners[i].owner = NULL;
      return;
    }
  }
}













void sched_update_telemetry(bh_thread_t *thread) {
  if (!thread || !thread->ai_sched_ctx) {
    return;
  }
  uint32_t core = sched_current_core_or_panic();
  ai_sched_collect_sample(thread->ai_sched_ctx, thread->time_slice_ms,
                          thread->cpu_time_consumed,
                          sched_run_queue_depth(core),
                          (uint32_t)thread->context_switch_count);
}



__attribute__((weak)) bool arch_thread_pointer_load(uintptr_t value) {
  (void)value;
  return false;
}

__attribute__((weak)) uintptr_t arch_thread_pointer_save(uintptr_t loaded) { return loaded; }

kstatus_t sched_set_thread_pointer(uintptr_t value) {
  bh_thread_t *thread = sched_current_thread();
  if (!thread) {
    return K_ERR_BAD_STATE;
  }
  hal_irq_state_t irq_state = hal_irq_save_disable();
  bool loaded = arch_thread_pointer_load(value);
  if (loaded) {
    thread->thread_pointer = value;
  }
  hal_irq_restore(irq_state);
  return loaded ? K_OK : K_ERR_UNSUPPORTED;
}

kstatus_t sched_give_thread_pointer(bh_thread_t *thread, uintptr_t value) {
  hal_irq_state_t irq_state = hal_irq_save_disable();
  /* Only the CPU can say whether it takes the value */
  const uintptr_t own = sched_thread_pointer();
  const bool loaded = arch_thread_pointer_load(value);
  if (loaded) {
    thread->thread_pointer = value;
    (void)arch_thread_pointer_load(own);
  }
  hal_irq_restore(irq_state);
  return loaded ? K_OK : K_ERR_UNSUPPORTED;
}

uintptr_t sched_thread_pointer(void) {
  return arch_thread_pointer_save(sched_current_thread()->thread_pointer);
}

static address_space_t *sched_space_of(const bh_thread_t *thread) {
  return thread && thread->process ? thread->process->addr_space : NULL;
}

/* An idle CPU stays in the address space of its last program until its next tick, because a
 * program that waits for an answer from another CPU goes on soon. It leaves earlier if a
 * thread leaves this CPU: the space can be destroyed once the program has no thread left. */
void sched_idle_leave_space(uint32_t core) {
  hal_irq_state_t irq_state = hal_irq_save_disable();
  const sched_rq_t *rq = &g_cpu_locals[core].runqueue;
  address_space_t *own = sched_space_of(rq->idle_thread);
  if (rq->current_thread == rq->idle_thread && g_cpu_locals[core].current_as != own) {
    mm_switch_active_aspace(core, g_cpu_locals[core].current_as, own);
  }
  hal_irq_restore(irq_state);
}

void sched_switch_to(bh_thread_t *next, uint32_t core_id, hal_irq_state_t irq_state) {
  if (!next || !sched_core_id_valid(core_id)) {
    hal_irq_restore(irq_state);
    return;
  }

  bh_thread_t *current = g_cpu_locals[core_id].runqueue.current_thread;
  if (current == next) {
    /* It went to sleep or blocked and was woken before it left the CPU, so it is
     * READY and off the queue. Left so, the next preemption would lose it. */
    next->state = THREAD_STATE_RUNNING;
    hal_irq_restore(irq_state);
    return;
  }

  sched_rq_t* rq = &g_cpu_locals[core_id].runqueue;
  sched_charge_time(rq);

  if (current && current != rq->idle_thread &&
      current->state == THREAD_STATE_RUNNING) {

    sched_entity_t *curr_entity = sched_find_entity_by_thread(current);
    if (curr_entity && curr_entity->is_on_runqueue == 0U) {
        current->state = THREAD_STATE_READY;
        curr_entity->state = THREAD_STATE_READY;
        sched_invariant_on_enqueue(current, core_id);
        bool rests = false;
        if (rq->policy == SCHED_POLICY_CLOUD_FAIR) {
            sched_cfs_enqueue(rq, current);
        } else if (rq->policy == SCHED_POLICY_EDF) {
            sched_edf_enqueue(rq, current);
        } else {
            curr_entity->priority = current->priority;
            rests = sched_budget_makes_wait(current, curr_entity);
            if (!rests) {
                list_add(&curr_entity->run_node, &rq->ready_queue[current->priority]);
                sched_ready_bitmap_set(rq, current->priority);
            }
        }
        if (!rests) {
            curr_entity->is_on_runqueue = SCHED_ON_READY_QUEUE;
            rq->runnable_count++;
        }
        sched_validate_rq(rq);
    }
  }

  if (current && current->state == THREAD_STATE_READY) {
    current->usage.preempts++;
  } else if (current && current->state != THREAD_STATE_TERMINATED) {
    current->usage.waits++;
  }

  if (rq->move_needs_switch) {
    /* Its context is saved only by this switch, so look again right after it. */
    rq->move_needs_switch = false;
    hal_send_ipi_payload(core_id, MK_MSG_THREAD_ENQUEUE_REQ);
  }

  if (current && current->state == THREAD_STATE_TERMINATED) {
    thread_slot_t *slot = sched_find_thread_slot_by_tid(current->thread_id);
    if (slot && slot->is_bootstrap == 0U) {
      sched_retire_thread(slot);
      /* Only a later pass may free its stack. A program may wait for that, so do not leave it
       * to the next tick. */
      if (current->first_user_entry_valid) {
        hal_send_ipi_payload(core_id, MK_MSG_THREAD_ENQUEUE_REQ);
      }
    }
  }

  if (next != rq->idle_thread) {
    rq->idle_for_a_tick = false;
    sched_tick_restart(rq);
  }

  BH_TRACE_SCHED(core_id, BH_SCHED_DIAG_SWITCH_BEGIN);
  sched_invariant_on_switch(current, next, core_id);

  next->state = THREAD_STATE_RUNNING;
  sched_account_context_switch(rq, next);
  g_cpu_locals[core_id].runqueue.current_thread = next;
  sched_publish_load(rq);
  /* Owner-core state: privilege-entry assembly consumes this stack top. */
  g_cpu_locals[core_id].kernel_stack =
      (uintptr_t)next->kernel_stack + KERNEL_STACK_SIZE;

  cpu_context_t *prev_ctx = current ? (cpu_context_t*)current->cpu_context : NULL;
  cpu_context_t *next_ctx = (cpu_context_t*)next->cpu_context;

  /* Before the switch, because a new thread does not come back here */
  if (current) {
    current->thread_pointer = arch_thread_pointer_save(current->thread_pointer);
  }
  if (!current || current->thread_pointer != 0U || next->thread_pointer != 0U) {
    (void)arch_thread_pointer_load(next->thread_pointer);
  }

  if (current) {
    BH_TRACE_SCHED(core_id, BH_SCHED_DIAG_EXT_STATE_SAVE);
    arch_ext_state_save(current);
  }

  address_space_t *prev_as = sched_space_of(current);
  address_space_t *next_as = sched_space_of(next);
  if (current == rq->idle_thread) {
    prev_as = g_cpu_locals[core_id].current_as; /* it may have stayed in the last program's */
  } else if (next == rq->idle_thread && rq->tick_running &&
             current->state != THREAD_STATE_TERMINATED && mm_idle_may_stay_in(prev_as)) {
    next_as = prev_as;
  }
  BH_TRACE_SCHED(core_id, BH_SCHED_DIAG_ASPACE_SWITCH);
  mm_switch_active_aspace(core_id, prev_as, next_as);

  #ifndef NDEBUG
  vm_debug_validate_active_tracking();
  #endif

    // Process incoming URPC messages before doing the switch
    extern void vmm_process_local_urpc_messages(uint32_t core_id);
    BH_TRACE_SCHED(core_id, BH_SCHED_DIAG_URPC_DRAIN);
    vmm_process_local_urpc_messages(core_id);

  if (fv_secure_context_switch) {
    fv_secure_context_switch(next_ctx);
  } else {
    BH_TRACE_SCHED(core_id, BH_SCHED_DIAG_CONTEXT_SWITCH);
    arch_context_switch(prev_ctx, next_ctx);
  }

  /* Another thread, perhaps on another CPU, than the one that entered this function */
  arch_ext_state_restore(sched_current_thread());
  hal_irq_restore(irq_state);
}















void bh_thread_yield(void) { sched_reschedule(); }












bh_thread_t *sched_current_thread(void) {
  return g_cpu_locals[sched_current_core_or_panic()].runqueue.current_thread;
}

bh_thread_t *sched_current(void) { return sched_current_thread(); }

bh_process_t *sched_current_process(void) {
  bh_thread_t *t = sched_current_thread();
  return t ? t->process : NULL;
}

address_space_t *sched_current_aspace(void) {
  bh_process_t *p = sched_current_process();
  return p ? p->addr_space : NULL;
}

struct capability_table *sched_current_cap_table(void) {
  bh_process_t *p = sched_current_process();
  return p ? (struct capability_table *)p->security_sandbox_ctx : NULL;
}

uint64_t sched_get_ticks(void) { return g_cpu_locals[sched_current_core_or_panic()].runqueue.total_ticks; }






int sched_sys_sleep(uint64_t millis) {
  sched_sleep(millis);
  return 0;
}











bh_thread_t *sched_find_thread_by_id(uint64_t tid) {
  thread_slot_t *slot = sched_find_thread_slot_by_tid(tid);
  return slot ? &slot->thread : NULL;
}





















#ifdef Profile_RTOS
void sched_disable_tick_for_core(uint32_t core_id) { (void)core_id; }
#endif









kstatus_t sched_get_thread_snapshot(uint64_t tid, sched_thread_snapshot_t *out) {
  if (!out) return K_ERR_INVALID_ARG;
  bh_thread_t *thread = sched_find_thread_by_id(tid);
  if (!thread) return -1;

  out->thread_id = thread->thread_id;
  out->home_core_id = thread->home_core_id;
  out->bound_core_id = thread->bound_core_id;
  out->owner_cpu = __atomic_load_n(&thread->owner_cpu, __ATOMIC_ACQUIRE);
  out->state = (uint32_t)thread->state;
  out->priority = thread->priority;
  out->affinity_mask = thread->affinity_mask;
  out->migration_state = (uint32_t)__atomic_load_n(&thread->migration_state, __ATOMIC_ACQUIRE);
  out->migration_epoch = __atomic_load_n(&thread->migration_epoch, __ATOMIC_ACQUIRE);
  return K_OK;
}

int sched_set_constraints(uint64_t tid, const bh_exec_constraints_k_t *c) {
  if (!c) return -1;
  bh_thread_t *thread = sched_find_thread_by_id(tid);
  if (!thread) return -1;

  uint32_t current_core = sched_current_core_or_panic();
  uint32_t owner = __atomic_load_n(&thread->owner_cpu, __ATOMIC_ACQUIRE);

  if (owner != current_core) {
      sched_remote_cmd_t *cmd = sched_allocate_outbound_cmd();
      if (!cmd) return K_ERR_NO_RESOURCES;
      cmd->type = SCHED_REMOTE_SET_CONSTRAINTS;
      cmd->source_cpu = current_core;
      cmd->target_cpu = owner;
      cmd->thread_id = thread->thread_id;
      cmd->expected_thread_generation = thread->sched_generation;
      cmd->constraints = *c;
      cmd->state = SCHED_REMOTE_CMD_PENDING;

      kstatus_t status = sched_remote_submit(owner, cmd);
      if (status != K_OK) {
          sched_remote_cmd_release(cmd);
          return status;
      }
      return 0;
  }

  thread->constraints = *c;
  return 0;
}

int sched_get_constraints(uint64_t tid, bh_exec_constraints_k_t *c) {
  if (!c) return -1;
  bh_thread_t *thread = sched_find_thread_by_id(tid);
  if (!thread) return -1;
  *c = thread->constraints;
  return 0;
}

bool sched_thread_exists(uint64_t tid) {
  return (sched_find_thread_by_id(tid) != NULL);
}

sched_entity_t *sched_allocate_entity(uint32_t core) {
  if (!sched_core_id_valid(core)) {
    return NULL;
  }
  sched_rq_t *rq = &g_cpu_locals[core].runqueue;
  if (rq->free_entity_head == UINT32_MAX) {
    return NULL;
  }
  uint32_t idx = rq->free_entity_head;
  sched_entity_slot_t *slot = &rq->entities[idx];
  rq->free_entity_head = slot->next_free;

  slot->in_use = 1;
  slot->generation++;
  if (slot->generation == 0) slot->generation = 1;

  __builtin_memset(&slot->entity, 0, sizeof(sched_entity_t));
  slot->entity.entity_generation = slot->generation;
  slot->entity.owner_cpu = core;
  list_init(&slot->entity.run_node);
  list_init(&slot->entity.wait_node);

  return &slot->entity;
}

void sched_free_entity(uint32_t core, sched_entity_t *entity) {
  if (!entity || !sched_core_id_valid(core)) return;
  sched_rq_t *rq = &g_cpu_locals[core].runqueue;
  sched_entity_slot_t *slots = rq->entities;
  ptrdiff_t diff = (sched_entity_slot_t *)((char *)entity - offsetof(sched_entity_slot_t, entity)) - slots;
  if (diff < 0 || diff >= (ptrdiff_t)SCHED_MAX_LOCAL_ENTITIES) {
    return;
  }
  uint32_t idx = (uint32_t)diff;
  sched_entity_slot_t *slot = &slots[idx];
  if (slot->in_use) {
    slot->in_use = 0;
    slot->next_free = rq->free_entity_head;
    rq->free_entity_head = idx;
  }
}

sched_entity_t *sched_find_entity_by_thread(const bh_thread_t *thread) {
  if (!thread) return NULL;
  uint32_t owner = thread->owner_cpu;
  if (!sched_core_id_valid(owner)) return NULL;
  sched_rq_t *rq = &g_cpu_locals[owner].runqueue;

  uint16_t slot = thread->owner_locator.slot;
  if (slot < SCHED_MAX_LOCAL_ENTITIES) {
    sched_entity_slot_t *eslot = &rq->entities[slot];
    if (eslot->in_use && eslot->entity.tid == thread->thread_id) {
      return &eslot->entity;
    }
  }

  for (size_t i = 0; i < SCHED_MAX_LOCAL_ENTITIES; ++i) {
    if (rq->entities[i].in_use && rq->entities[i].entity.tid == thread->thread_id) {
      return &rq->entities[i].entity;
    }
  }
  return NULL;
}

kstatus_t sched_remote_respond_cell(uint16_t origin_cpu, uint16_t slot, uint32_t generation, uint8_t kind, int32_t result) {
  if (!sched_core_id_valid(origin_cpu)) {
    return K_ERR_INVALID_CPU;
  }
  uint16_t current_cpu = (uint16_t)sched_current_core_or_panic();
  return sched_completion_publish(origin_cpu, slot, generation, current_cpu, kind, result, 0, NULL, 0);
}

void sched_completion_arm(sched_rq_t *rq, uint16_t slot, uint32_t generation) {
  if (!rq || slot >= SCHED_REMOTE_CMD_CAPACITY) return;
  sched_completion_cell_t *cell = &rq->completions[slot];
  cell->generation = generation;
  cell->result = 0;
  cell->responder_cpu = 0;
  cell->kind = 0;
  cell->migration_epoch = 0;
  __builtin_memset(&cell->payload, 0, sizeof(cell->payload));
  __atomic_store_n(&cell->state, COMPLETION_ARMED, __ATOMIC_RELEASE);
}

kstatus_t sched_completion_publish(uint16_t origin_cpu, uint16_t slot, uint32_t generation, uint16_t responder_cpu, uint8_t kind, int32_t result, uint32_t epoch, const void *payload, size_t payload_size) {
  if (!sched_core_id_valid(origin_cpu) || slot >= SCHED_REMOTE_CMD_CAPACITY) {
    return K_ERR_INVALID_CPU;
  }
  sched_rq_t *origin_rq = &g_cpu_locals[origin_cpu].runqueue;
  sched_completion_cell_t *cell = &origin_rq->completions[slot];

  // Protect completion cells against late ACK + slot reuse
  if (__atomic_load_n(&cell->state, __ATOMIC_ACQUIRE) != COMPLETION_ARMED) {
    return K_ERR_BAD_STATE;
  }
  if (cell->generation != generation) {
    return K_ERR_BAD_STATE; // Stale or mismatch
  }

  cell->result = result;
  cell->responder_cpu = responder_cpu;
  cell->kind = kind;
  cell->migration_epoch = epoch;

  if (payload && payload_size > 0) {
    size_t copy_sz = (payload_size > sizeof(cell->payload)) ? sizeof(cell->payload) : payload_size;
    __builtin_memcpy(&cell->payload, payload, copy_sz);
  }

  __atomic_store_n(&cell->state, COMPLETION_PUBLISHED, __ATOMIC_RELEASE);
  return K_OK;
}

void sched_log_txn(sched_rq_t *rq, sched_cmd_handle_t handle, uint64_t tid, uint32_t epoch, uint16_t cmd_type, uint16_t outcome, int32_t result) {
  if (!rq || SCHED_RECENT_TXN_COUNT == 0U) return;
  uint32_t head = rq->recent_txn_head;
  sched_recent_txn_t *txn = &rq->recent_txns[head];

  txn->handle = handle;
  txn->tid = tid;
  txn->migration_epoch = epoch;
  txn->command_type = cmd_type;
  txn->outcome = outcome;
  txn->result = result;
  txn->completed_tick = rq->total_ticks;

  rq->recent_txn_head = (head + 1U < SCHED_RECENT_TXN_COUNT) ? head + 1U : 0U;
}

bool sched_find_txn(sched_rq_t *rq, sched_cmd_handle_t handle, uint16_t *out_outcome, int32_t *out_result) {
  if (!rq) return false;
  for (size_t i = 0; i < SCHED_RECENT_TXN_COUNT; ++i) {
    sched_recent_txn_t *txn = &rq->recent_txns[i];
    if (txn->handle.slot == handle.slot &&
        txn->handle.origin_cpu == handle.origin_cpu &&
        txn->handle.generation == handle.generation) {
      if (out_outcome) *out_outcome = txn->outcome;
      if (out_result) *out_result = txn->result;
      return true;
    }
  }
  return false;
}



bh_thread_t *thread_create_detached_arg(bh_process_t *parent, void (*entry_point)(void *), const arch_user_entry_t *arg_data) {
  bh_thread_t *thread = thread_create_detached(parent, (void (*)(void))entry_point);
  if (thread && arg_data) {
    thread->first_user_entry = *arg_data;
    thread->first_user_entry_valid = 1;
    thread->kernel_work = true; /* until it enters the program */
    uintptr_t stack_top = (uintptr_t)thread->kernel_stack + KERNEL_STACK_SIZE;
    arch_prepare_initial_context_arg(
        (cpu_context_t *)thread->cpu_context, (arch_thread_entry_arg_t)entry_point, &thread->first_user_entry, stack_top);
  }
  return thread;
}
