/*
 * Thread movement (ADR-016) through the real scheduler sources. One host thread
 * plays three CPUs in turn: context switches return at once, and commands travel
 * through the real rings and completion cells.
 *
 * host_test_sched_one_cpu is the same file and the same sources, built for a kernel that
 * supports one CPU. It has no room for commands, and runs the tests that need none.
 */
#include "console/console_core.h"
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hal/hal_ipi.h"
#include "hal/hal_timer.h"
#include "ipc_async.h"
#include "ipc_endpoint.h"
#include "sched_internal.h"

void sched_handle_ipi(hal_ipi_reason_t reason);
#include "sched/cpu_partition.h"
#include "sched/sched_test_support.h"
#include "personality/personality_hooks.h"
#include "time/ktime.h"
#include "sched/wait_source.h"

#define CPUS (MAX_SUPPORTED_CORES > 1 ? 3U : 1U)

cpu_local_t g_cpu_locals[MAX_CPUS];
static uint32_t g_cpu;
static bh_ktime_t g_now;

uint32_t hal_cpu_get_id(void) { return g_cpu; }
hal_irq_state_t hal_irq_save_disable(void) { return 0; }
void prot_domain_serve_reload(void) {}
void hal_irq_restore(hal_irq_state_t state) { (void)state; }
void hal_cpu_enable_interrupts(void) {}
static jmp_buf g_halted;
static bool g_expect_halt;
void hal_cpu_halt(void) {
  if (g_expect_halt) {
    g_expect_halt = false;
    longjmp(g_halted, 1);
  }
}
static uint32_t g_rung; /* CPUs with an interrupt that they did not take yet */
void hal_send_ipi_payload(uint32_t cpu, uint64_t payload) { (void)payload; g_rung |= 1U << cpu; }
int hal_timer_tick_start(uint32_t hz) { (void)hz; return 0; }
uint64_t hal_timer_read_counter(void) { return g_now; }
uint64_t hal_timer_read_freq(void) { return BH_KTIME_NS_PER_SEC; }
void hal_cpu_wait_for_interrupt(void) { hal_cpu_halt(); }
static uint64_t g_timer_ns[MAX_CPUS]; /* the one-shot time of each CPU's timer, or 0 for the tick */
static uint32_t g_timer_programmed;
void hal_timer_program_oneshot(uint64_t ns) { g_timer_ns[g_cpu] = ns; g_timer_programmed++; }
void hal_timer_program_periodic(uint64_t ns) {
  assert(ns == 1000000U);
  g_timer_ns[g_cpu] = 0U;
  g_timer_programmed++;
}
void arch_cpu_relax(void) {}
void kernel_panic(const char *msg) {
  fprintf(stderr, "panic: %s\n", msg);
  abort();
}
bh_ktime_t bh_ktime_now(void) { return g_now; }
bh_kdeadline_t bh_deadline_after_ns(uint64_t ns) { return g_now + ns; }

void *kmalloc(size_t size) { return calloc(1, size); }
void kfree(void *ptr) { free(ptr); }
static void (*g_after_switch)(void); /* runs once, in the thread that was switched to */
void arch_context_switch(cpu_context_t *prev, cpu_context_t *next) {
  (void)prev;
  (void)next;
  void (*hook)(void) = g_after_switch;
  g_after_switch = NULL;
  if (hook) {
    hook();
  }
}
void arch_prepare_initial_context(cpu_context_t *ctx, void (*entry)(void), uint64_t top) {
  (void)entry; (void)top;
  memset(ctx, 0, sizeof(*ctx));
}
void arch_prepare_initial_context_arg(cpu_context_t *ctx, void (*entry)(void *), void *arg, uint64_t top) {
  (void)entry; (void)arg; (void)top;
  memset(ctx, 0, sizeof(*ctx));
}
int arch_ext_state_thread_init(struct bh_thread *t) { (void)t; return 0; }
void arch_ext_state_thread_destroy(struct bh_thread *t) { (void)t; }
void arch_ext_state_save(struct bh_thread *t) { (void)t; }
void arch_ext_state_restore(struct bh_thread *t) { (void)t; }

static address_space_t g_aspace;
static address_space_t *g_next_space = &g_aspace; /* the space of the next program */
address_space_t *mm_create_address_space(void) { return g_next_space; }
static uint32_t g_fail_in; /* the clean-up step that another CPU does not confirm, or 0 */
static uint32_t g_cleanups;
static int cleanup_step(void) {
  if (g_fail_in != 0U && --g_fail_in == 0U) {
    return K_ERR_TIMEOUT;
  }
  g_cleanups++;
  return K_OK;
}
size_t mem_account_default_limit(void) { return 1U << 20; }
kstatus_t aspace_set_account(address_space_t *as, struct mem_account *account) {
    (void)as; (void)account;
    return K_OK;
}
static bool g_idle_may_stay;
static uint32_t g_space_loads;
int aspace_destroy(address_space_t *as) {
  for (uint32_t cpu = 0; g_idle_may_stay && cpu < CPUS; ++cpu) {
    assert(g_cpu_locals[cpu].current_as != as);
  }
  return cleanup_step();
}
kstatus_t cap_access_end_object(const void *object) { (void)object; return K_OK; }
void mm_switch_active_aspace(uint32_t cpu, address_space_t *prev, address_space_t *next) {
  if (g_idle_may_stay) {
    assert(cpu == g_cpu && g_cpu_locals[cpu].current_as == prev);
  }
  g_space_loads += prev != next;
  g_cpu_locals[cpu].current_as = next;
}
bool mm_idle_may_stay_in(const address_space_t *as) { return as && g_idle_may_stay; }
void vm_debug_validate_active_tracking(void) {}
void vmm_process_local_urpc_messages(uint32_t cpu) { (void)cpu; }
static capability_table_t g_table;
void cap_remote_retry(void) {}
void console_log(console_log_level_t level, const char *fmt, ...) { (void)level; (void)fmt; }
int cap_table_init_for_process(bh_process_t *p) { p->security_sandbox_ctx = &g_table; return 0; }
kstatus_t cap_table_destroy(capability_table_t *t) { (void)t; return cleanup_step(); }
int cap_table_revoke(capability_table_t *t, uint32_t id) {
  int status = cleanup_step();
  if (status == K_OK) t->entries[id - 1U].in_use = 0U;
  return status;
}
static uint32_t g_waits_cancelled;
void ipc_endpoint_notify(uint64_t endpoint) { (void)endpoint; }
void ipc_endpoint_cancel_all_for_thread(bh_thread_t *thread, int reason) {
  assert(thread->state == THREAD_STATE_BLOCKED && reason == IPC_ERR_CANCELLED);
  g_waits_cancelled++;
  sched_wakeup(thread);
}
const personality_ops_t *personality_get_current_ops(void) { return NULL; }
void ipc_async_check_timeouts(uint64_t now) { (void)now; }
static ipc_async_request_t *g_async_request;
ipc_async_request_t *ipc_async_timeout_peek(void) { return g_async_request; }
static bool g_messages_left;
bool bh_mk_local_work_pending(void) { return g_messages_left; }
kstatus_t bh_mk_drain_local(uint32_t budget) { (void)budget; return K_OK; }
void sched_process_pending_ai_suggestions(void) {}
void deg_block_member(struct bh_thread *t, uint32_t reason) { (void)t; (void)reason; }
static uint32_t g_best_effort_cpu = UINT32_MAX;
bool cpu_partition_allows_class(uint32_t cpu, bharat_sched_class_mask_t mask) {
  return cpu != g_best_effort_cpu || (mask & BHARAT_SCHED_CLASS_FAIR) != 0;
}
uint64_t hal_timer_monotonic_ticks(void) { return g_now / BH_KTIME_NS_PER_MS; }
void sched_smp_check_ping(void) {}
void sched_smp_check_run(uint32_t cpu) { (void)cpu; }
void bh_sched_diag_init(void) {}
int mk_get_channel(uint32_t from, uint32_t to, mk_channel_t *ch) { (void)from; (void)to; (void)ch; return -1; }
int mk_send_message(mk_channel_t *ch, uint32_t type, void *data, uint32_t size) {
  (void)ch; (void)type; (void)data; (void)size;
  return -1;
}

static void entry(void) {}

static sched_rq_t *rq_of(uint32_t cpu) { return &g_cpu_locals[cpu].runqueue; }

static void tick(uint32_t cpu) {
  g_cpu = cpu;
  sched_on_timer_tick();
  sched_reschedule();
}

static void run_all(uint32_t rounds) {
  for (uint32_t i = 0; i < rounds; ++i) {
    g_now += BH_KTIME_NS_PER_MS;
    for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
      tick(cpu);
    }
  }
}

static uint32_t entities_of(uint64_t tid) {
  uint32_t count = 0;
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
    for (size_t i = 0; i < SCHED_MAX_LOCAL_ENTITIES; ++i) {
      count += rq_of(cpu)->entities[i].in_use && rq_of(cpu)->entities[i].entity.tid == tid;
    }
  }
  return count;
}

static void reset(void) {
  g_cpu = 0U;
  sched_test_reset();
  assert(sched_global_init(CPUS) == 0);
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
    g_cpu = cpu;
    assert(sched_start_local(1000U) == 0);
    g_cpu_locals[cpu].current_as = NULL;
  }
  g_cpu = 0U;
}

static bh_thread_t *ready_thread(void) {
  bh_thread_t *t = thread_create(NULL, entry);
  assert(t && t->owner_cpu == g_cpu);
  memset(t->cpu_context, 0x5A, 16);
  return t;
}

static void assert_settled_on(bh_thread_t *t, uint32_t cpu) {
  assert(t->owner_cpu == cpu && t->bound_core_id == cpu);
  assert(t->migration_state == SCHED_MIG_NONE);
  assert(entities_of(t->thread_id) == 1U);
  sched_entity_t *entity = sched_find_entity_by_tid_local(rq_of(cpu), t->thread_id);
  assert(entity && t->cpu_context == &entity->context);
  assert(((unsigned char *)&entity->context)[0] == 0x5A);
  assert(entity->is_on_runqueue || rq_of(cpu)->current_thread == t);
}

static void test_moves_between_all_cpus(void) {
  reset();
  bh_thread_t *t = ready_thread();
  /* The home CPU is the source, then neither side, then the target. */
  const uint32_t path[] = {1U, 2U, 0U, 2U, 1U, 0U};
  for (size_t i = 0; i < sizeof(path) / sizeof(path[0]); ++i) {
    g_cpu = t->owner_cpu;
    assert(sched_set_affinity(t->thread_id, 1U << path[i]) == 0);
    run_all(10U);
    assert_settled_on(t, path[i]);
  }
  /* Asked from a CPU that does not own the thread */
  g_cpu = 2U;
  assert(sched_set_affinity(t->thread_id, 1U << 1U) == 0);
  run_all(10U);
  assert_settled_on(t, 1U);
}

/* Interrupts are all that happens: no tick, and no time passes. */
static uint32_t run_on_interrupts_only(void) {
  uint32_t taken = 0;
  while (g_rung != 0U) {
    g_cpu = (uint32_t)__builtin_ctz(g_rung);
    g_rung &= ~(1U << g_cpu);
    sched_rq_t *rq = rq_of(g_cpu);
    sched_note_irq_origin(rq->current_thread == rq->idle_thread);
    sched_handle_ipi(HAL_IPI_RESCHEDULE);
    assert(++taken < 100U);
  }
  return taken;
}

static void test_moves_do_not_wait_for_ticks(void) {
  /* Whether the target answers before or after the thread leaves the CPU */
  for (uint32_t early = 0; early < 2U; ++early) {
    reset();
    bh_thread_t *t = ready_thread();
    sched_reschedule();
    assert(rq_of(0U)->current_thread == t);
    /* The home CPU is the source, then neither side, then the target. */
    const uint32_t path[] = {1U, 2U, 0U, 2U, 1U, 0U};
    for (size_t i = 0; i < sizeof(path) / sizeof(path[0]); ++i) {
      uint32_t from = t->owner_cpu;
      g_rung = 0U;
      g_cpu = from;
      assert(sched_set_affinity(t->thread_id, 1U << path[i]) == 0);
      if (early != 0U) {
        g_cpu = path[i];
        g_rung = 0U;
        sched_reschedule();
        assert(g_rung == 1U << from);
        g_rung = 0U; /* it is in the kernel, and sees the answer when it yields */
        g_cpu = from;
      }
      sched_reschedule();
      (void)run_on_interrupts_only();
      /* A CPU that t left frees its entity when it next looks, at the latest if t returns */
      assert(t->owner_cpu == path[i] && rq_of(path[i])->current_thread == t);
      assert(t->migration_state == SCHED_MIG_NONE);
    }
    run_all(1U);
    assert_settled_on(t, 0U);
  }
}

static void ring(uint32_t cpu) {
  g_cpu = cpu;
  sched_note_irq_origin(false);
  sched_handle_ipi(HAL_IPI_RESCHEDULE);
}

/* An interrupt from another CPU ends a turn only if somebody else may have to run. */
static void test_interrupts_without_work_keep_the_turn(void) {
  reset();
  sched_rq_t *rq = rq_of(0U);
  bh_thread_t *t = ready_thread();
  bh_thread_t *other = ready_thread();
  sched_reschedule();
  bh_thread_t *running = rq->current_thread;
  bh_thread_t *waiting = running == t ? other : t;
  assert(running == t || running == other);
  for (uint32_t i = 0; i < 10U; ++i) {
    ring(0U);
    assert(rq->current_thread == running && waiting->state == THREAD_STATE_READY);
  }

  /* A tick that came while the thread was in the kernel may have ended its slice */
  rq->deferred_ticks = 1U;
  ring(0U);
  assert(rq->current_thread == waiting && running->state == THREAD_STATE_READY);

  /* One that sleeps, and that another CPU wakes, runs at once */
  sched_sleep(1000000U);
  assert(rq->current_thread == running && waiting->state == THREAD_STATE_SLEEPING);
  ring(0U);
  assert(rq->current_thread == running);
  g_cpu = 1U;
  assert(sched_wake_tid(waiting->thread_id) == 0);
  assert(waiting->state == THREAD_STATE_SLEEPING);
  ring(0U);
  assert(rq->current_thread == waiting);
  ring(0U);
  assert(rq->current_thread == waiting); /* and is not interrupted by the next one */

  /* One woken on this CPU gets its turn at the next interrupt */
  sched_sleep(1000000U);
  assert(rq->current_thread == running && sched_wake_tid(waiting->thread_id) == 0);
  ring(0U);
  assert(rq->current_thread == waiting);

  /* The slice still ends. The other CPUs have nothing to do, so both have to stay. */
  assert(sched_set_affinity(running->thread_id, 1U) == 0 &&
         sched_set_affinity(waiting->thread_id, 1U) == 0);
  run_all(100U);
  assert(running->context_switch_count > 0U && waiting->context_switch_count > 0U);
  uint64_t switches = rq->context_switches;
  run_all(100U);
  assert(rq->context_switches > switches);

  /* One that has to move away leaves */
  g_cpu = 0U;
  running = rq->current_thread;
  g_cpu = 1U;
  assert(sched_set_affinity(running->thread_id, 1U << 1U) == 0);
  ring(0U);
  assert(rq->current_thread != running);
  run_all(10U);
  assert_settled_on(running, 1U);
}

static uint32_t g_work_done;
static bh_thread_t *g_work_wakes;
static void do_irq_work(sched_irq_work_t *work) {
  ++g_work_done;
  if (g_work_done == 1U) sched_irq_work_add(work); /* it can be added again by then */
  if (g_work_wakes) assert(sched_wake_tid(g_work_wakes->thread_id) == 0);
}

/* What a handler left to do runs once, on its CPU, and keeps an idle CPU from sleeping */
static void test_work_of_an_interrupt(void) {
  reset();
  sched_rq_t *rq = rq_of(0U);
  bh_thread_t *t = ready_thread();
  sched_reschedule();
  assert(rq->current_thread == t);
  sched_sleep(1000000U);
  assert(t->state == THREAD_STATE_SLEEPING && rq->current_thread != t);

  sched_irq_work_t first = {.run = do_irq_work}, second = {.run = do_irq_work};
  g_work_done = 0U;
  g_work_wakes = t;
  sched_irq_work_add(&first);
  sched_irq_work_add(&second);
  sched_irq_work_add(&first);
  assert(g_work_done == 0U && first.queued && second.queued);
  ring(1U);
  assert(g_work_done == 0U);
  ring(0U);
  assert(g_work_done == 3U && !first.queued && !second.queued && rq->irq_work == NULL);
  assert(rq->current_thread == t);
  g_work_wakes = NULL;
}

static void test_refused_move(void) {
  reset();
  bh_thread_t *t = ready_thread();
  uint32_t head = rq_of(1U)->free_entity_head;
  rq_of(1U)->free_entity_head = UINT32_MAX;

  assert(sched_migrate_tid(t->thread_id, 1U) == K_ERR_IN_PROGRESS);
  run_all(10U);
  assert_settled_on(t, 0U);

  /* Affinity is binding: with no room on CPU 1 the thread waits, but not lost. */
  g_cpu = 0U;
  assert(sched_allowed_cpus(t) == (1U << CPUS) - 1U);
  assert(sched_set_affinity(t->thread_id, 1U << 1U) == 0);
  assert(sched_allowed_cpus(t) == 1U << 1U);
  run_all(10U);
  assert(t->owner_cpu == 0U && rq_of(0U)->current_thread != t);
  rq_of(1U)->free_entity_head = head;
  run_all(10U);
  assert_settled_on(t, 1U);
}

static void test_command_pool_runs_dry(void) {
  reset();
  bh_thread_t *t = ready_thread();
  sched_rq_t *rq = rq_of(0U);
  assert(sched_set_affinity(t->thread_id, 1U << 1U) == 0);
  tick(1U); /* reservation is made */

  uint32_t saved[SCHED_CMD_BITMAP_WORDS];
  for (size_t i = 0; i < SCHED_CMD_BITMAP_WORDS; ++i) {
    saved[i] = rq->outbound_alloc_bitmap[i];
    rq->outbound_alloc_bitmap[i] = UINT32_MAX;
  }
  run_all(5U);
  assert(t->owner_cpu == 0U && rq->current_thread != t);
  for (size_t i = 0; i < SCHED_CMD_BITMAP_WORDS; ++i) {
    rq->outbound_alloc_bitmap[i] = saved[i];
  }
  run_all(10U);
  assert_settled_on(t, 1U);
}

static void test_slow_target(void) {
  reset();
  bh_thread_t *t = ready_thread();
  assert(sched_set_affinity(t->thread_id, 1U << 1U) == 0);
  for (uint32_t i = 0; i < 5U; ++i) {
    g_now += BH_KTIME_NS_PER_SEC; /* far beyond the command deadline */
    tick(0U);
  }
  assert(entities_of(t->thread_id) == 1U && t->owner_cpu == 0U);
  run_all(10U);
  assert_settled_on(t, 1U);
}

/* Terminate after each possible number of protocol passes. */
static void test_terminate_during_move(void) {
  for (uint32_t home = 0; home < CPUS; ++home) {
    for (uint32_t passes = 0; passes < 24U; ++passes) {
      reset();
      g_cpu = home;
      bh_thread_t *t = ready_thread();
      uint64_t tid = t->thread_id;
      if (home == 2U) { /* so that home, source and target all differ */
        assert(sched_set_affinity(tid, 1U << 0U) == 0);
        run_all(10U);
      }
      g_cpu = t->owner_cpu;
      assert(sched_set_affinity(tid, 1U << ((t->owner_cpu + 1U) % CPUS)) == 0);
      for (uint32_t i = 0; i < passes; ++i) {
        tick(i % CPUS);
      }
      g_cpu = passes % CPUS;
      assert(sched_terminate_tid(tid) == K_OK);
      run_all(20U);
      assert(!sched_thread_exists(tid));
      assert(entities_of(tid) == 0U);
    }
  }
}

/* A program's thread in the kernel, as thread_create_detached_arg() leaves it. */
static bh_thread_t *program_thread(void) {
  bh_thread_t *t = ready_thread();
  t->first_user_entry_valid = 1U;
  t->kernel_work = true;
  return t;
}

static void test_program_in_kernel_stays_home(void) {
  reset();
  bh_thread_t *t = program_thread();
  uint32_t mask = t->affinity_mask;
  assert(sched_migrate_tid(t->thread_id, 1U) == K_ERR_UNSUPPORTED);
  assert(sched_place_thread(t, 0U, 0U) == K_ERR_INVALID_ARG);
  assert(sched_place_thread(t, 1U << 5U, 0U) == K_ERR_NOT_FOUND); /* not online */
  assert(t->affinity_mask == mask);

  /* The placement is accepted now and obeyed when the kernel's work is done. */
  assert(sched_place_thread(t, 1U << 1U, 7U) == K_OK);
  assert(t->affinity_mask == 1U << 1U && t->priority == 7U);
  run_all(10U);
  assert_settled_on(t, 0U);
}

/* A program at home on a CPU that is reserved for others would travel for every call. */
static void test_home_is_where_the_program_may_run(void) {
  reset();
  assert(sched_choose_home(0U, 10U) == 0U);
  assert(sched_choose_home(1U << 2U, 10U) == 2U);  /* the launcher's own limit */
  assert(sched_choose_home(1U << 5U, 10U) == 0U);  /* none, so it stays */
  g_best_effort_cpu = 0U;
  assert(sched_choose_home(0U, 10U) == 1U);
  assert(sched_choose_home(~(1U << 1U), 10U) == 2U);
  assert(sched_choose_home(0U, SCHED_PRIORITY_BACKGROUND_MAX) == 0U); /* it may run there */
  assert(sched_cpu_runs(0U, SCHED_PRIORITY_BACKGROUND_MAX) && !sched_cpu_runs(0U, 10U));
  assert(sched_cpu_runs(1U, 10U) && !sched_cpu_runs(32U, 10U));
  g_cpu = 2U;
  assert(sched_choose_home(0U, 10U) == 2U);
  g_best_effort_cpu = UINT32_MAX;
}

static void test_program_leaves_and_returns(void) {
  reset();
  bh_thread_t *t = program_thread();
  assert(sched_place_thread(t, 1U << 1U, 0U) == K_OK);
  run_all(2U);
  g_cpu = 0U;
  assert(sched_current_thread() == t);
  /* Its return to user mode, which on real hardware continues on CPU 1 */
  t->kernel_work = false;
  assert(sched_place_thread(t, 1U << 1U, 0U) == K_OK);
  run_all(10U);
  assert_settled_on(t, 1U);

  /* A trap there: only the way home is open. */
  g_cpu = 1U;
  assert(sched_current_thread() == t);
  t->kernel_work = true;
  t->affinity_mask = SCHED_AFFINITY_ANY;
  assert(sched_migrate_tid(t->thread_id, 2U) == K_ERR_UNSUPPORTED);
  assert(sched_migrate_tid(t->thread_id, 0U) == K_ERR_IN_PROGRESS);
  run_all(10U);
  assert_settled_on(t, 0U);
}

/* A new placement reaches the program after it entered the kernel away from home. */
static void test_placement_during_trap_is_kept(void) {
  reset();
  bh_thread_t *t = program_thread();
  t->kernel_work = false;
  assert(sched_place_thread(t, 1U << 1U, 0U) == K_OK);
  run_all(10U);
  assert_settled_on(t, 1U);

  t->kernel_work = true;
  g_cpu = 0U;
  assert(sched_place_thread(t, 1U << 2U, 0U) == K_OK);
  run_all(10U);
  assert_settled_on(t, 0U);
  assert(t->affinity_mask == 1U << 2U);
}

/* The program enters the kernel after CPU 1 reserved a place for it. */
static void test_program_trap_cancels_move(void) {
  reset();
  bh_thread_t *t = program_thread();
  t->kernel_work = false;
  assert(sched_migrate_tid(t->thread_id, 1U) == K_ERR_IN_PROGRESS);
  tick(1U);
  assert(entities_of(t->thread_id) == 2U);
  t->kernel_work = true;
  run_all(10U);
  assert_settled_on(t, 0U);
}

/* What sched_visit_cpu() does. It loops until the CPU changes, which needs real stacks. */
static void begin_visit(bh_thread_t *t, uint32_t cpu) {
  g_cpu = t->owner_cpu;
  t->visiting = true;
  t->kernel_cpu = cpu;
  assert(sched_migrate_tid(t->thread_id, cpu) == K_ERR_IN_PROGRESS);
  run_all(10U);
  assert_settled_on(t, cpu);
}

static void test_program_visits_a_cpu(void) {
  reset();
  bh_thread_t *t = program_thread();
  t->affinity_mask = 1U << 0U; /* restricts the program, not the kernel's work for it */
  run_all(2U);
  g_cpu = 0U;
  assert(sched_visit_cpu(CPUS) == K_ERR_INVALID_CPU);
  begin_visit(t, 1U);
  g_cpu = 1U;
  assert(sched_current_thread() == t);
  assert(sched_migrate_tid(t->thread_id, 2U) != K_ERR_IN_PROGRESS);
  begin_visit(t, 0U);

  /* Not during a program's own time */
  g_cpu = 0U;
  assert(sched_current_thread() == t);
  t->kernel_work = false;
  assert(sched_visit_cpu(1U) == K_ERR_BAD_STATE);
}

/* A launcher that is ended while it works on another CPU must not leave half a program
 * there. */
static void test_visit_is_completed_before_the_end(void) {
  reset();
  bh_thread_t *t = program_thread();
  uint64_t tid = t->thread_id;
  run_all(2U);
  begin_visit(t, 1U);
  g_cpu = 2U;
  assert(sched_terminate_tid(tid) == K_OK);
  run_all(10U);
  assert(t->terminate_pending);
  assert_settled_on(t, 1U);
  begin_visit(t, 0U); /* arriving does not end it either */

  g_cpu = 0U;
  assert(sched_current_thread() == t);
  g_expect_halt = true;
  if (setjmp(g_halted) == 0) {
    sched_end_kernel_work();
    assert(!"returned to a program that was terminated");
  }
  run_all(20U);
  assert(!sched_thread_exists(tid) && entities_of(tid) == 0U);
}

/* The priority is changed at each step of a move. Afterwards the thread has to leave the
 * queue it was put in, or its CPU would find an empty queue and pick nothing any more. */
static void test_priority_change_during_move(void) {
  for (uint32_t steps = 0; steps < 3U * 6U; ++steps) {
    reset();
    g_cpu = 1U;
    bh_thread_t *other = ready_thread();
    assert(sched_set_affinity(other->thread_id, 1U << 1U) == 0);
    g_cpu = 0U;
    bh_thread_t *t = ready_thread();
    assert(sched_set_priority(t->thread_id, 24U) == 0);
    assert(sched_set_affinity(t->thread_id, 1U << 1U) == 0);
    for (uint32_t i = 0; i < steps; ++i) {
      tick(i % CPUS);
    }
    g_cpu = 0U;
    assert(sched_set_priority(t->thread_id, 10U) == 0);
    run_all(20U);
    assert_settled_on(t, 1U);

    /* It gives way to the other thread, and is ended while it is queued. */
    for (uint32_t i = 0; i < 4U && rq_of(1U)->current_thread != other; ++i) {
      tick(1U);
    }
    assert(rq_of(1U)->current_thread == other);
    g_cpu = 1U;
    assert(sched_terminate_tid(t->thread_id) == K_OK);
    assert(sched_set_affinity(other->thread_id, 1U << 2U) == 0);
    run_all(20U);
    assert_settled_on(other, 2U);
    g_cpu = 1U;
    other = ready_thread(); /* CPU 1 still picks what is ready */
    assert(sched_set_affinity(other->thread_id, 1U << 1U) == 0);
    run_all(20U);
    assert(rq_of(1U)->current_thread == other);
  }
}

static void test_placement_needs_a_cpu_for_the_priority(void) {
  reset();
  bh_thread_t *t = program_thread();
  g_best_effort_cpu = 2U;
  assert(sched_place_thread(t, 1U << 2U, 24U) == K_ERR_NOT_FOUND);
  assert(sched_place_thread(t, 1U << 2U, 10U) == K_ERR_NOT_FOUND);
  assert(sched_place_thread(t, 1U << 2U, 4U) == K_OK);
  /* A CPU that is still starting may be chosen */
  rq_of(1U)->tick_running = false;
  assert(sched_place_thread(t, 1U << 1U, 0U) == K_OK);
  rq_of(1U)->tick_running = true;
  g_best_effort_cpu = UINT32_MAX;
}

static void test_balancing(uint32_t busy) {
  reset();
  bh_thread_t *threads[6];
  g_cpu = busy;
  for (size_t i = 0; i < 6U; ++i) {
    threads[i] = ready_thread();
  }
  run_all(200U);
  uint32_t per_cpu[CPUS] = {0};
  for (size_t i = 0; i < 6U; ++i) {
    assert_settled_on(threads[i], threads[i]->owner_cpu);
    per_cpu[threads[i]->owner_cpu]++;
  }
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
    assert(per_cpu[cpu] >= 1U);
  }
}

static void test_priority_and_wake_follow_the_owner(void) {
  reset();
  bh_thread_t *t = ready_thread();
  assert(sched_set_affinity(t->thread_id, 1U << 1U) == 0);
  run_all(10U);

  g_cpu = 0U;
  assert(sched_set_priority(t->thread_id, 7U) == 0);
  run_all(2U);
  sched_entity_t *entity = sched_find_entity_by_tid_local(rq_of(1U), t->thread_id);
  assert(t->priority == 7U && entity->priority == 7U);
  assert_settled_on(t, 1U);

  g_cpu = 1U;
  assert(rq_of(1U)->current_thread == t);

  /* A tick that arrived in the system call ends the sleep before it began. The thread
   * keeps the CPU and must be RUNNING, or its next preemption would not queue it. */
  rq_of(1U)->deferred_ticks = 2U;
  sched_sleep(1U);
  assert(rq_of(1U)->current_thread == t && t->state == THREAD_STATE_RUNNING);
  run_all(20U);
  assert_settled_on(t, 1U);

  g_cpu = 1U;
  assert(rq_of(1U)->current_thread == t);
  sched_sleep(1000000U);
  assert(rq_of(1U)->current_thread != t && t->state == THREAD_STATE_SLEEPING);
  g_cpu = 0U;
  assert(sched_wake_tid(t->thread_id) == 0);
  run_all(2U);
  assert_settled_on(t, 1U);
}

static bh_thread_t *g_woken;

/* Interrupts are open again while the idle thread is still inside the first one */
static void interrupt_idle_again(void) {
  sched_rq_t *rq = rq_of(1U);
  assert(rq->current_thread == rq->idle_thread);
  assert(sched_enqueue(g_woken, 1U) == 0);
  uint64_t switches = rq->context_switches;
  for (uint32_t i = 0; i < 100U; ++i) {
    sched_note_irq_origin(true);
    sched_handle_ipi(HAL_IPI_RESCHEDULE);
    sched_note_irq_origin(true);
    sched_on_timer_tick();
  }
  assert(rq->context_switches == switches && rq->current_thread == rq->idle_thread);
}

static void sleep_and_return_to_idle(void) {
  assert(sched_current_thread() != rq_of(1U)->idle_thread);
  g_after_switch = interrupt_idle_again;
  sched_sleep(1000000U);
}

/* Each switch inside a nested interrupt would stay on the idle thread's stack. */
static void test_interrupts_do_not_pile_up_on_idle(bool by_tick) {
  reset();
  g_cpu = 1U;
  bh_thread_t *first = thread_create_detached(NULL, entry);
  g_woken = thread_create_detached(NULL, entry);
  assert(first && g_woken && sched_enqueue(first, 1U) == 0);
  sched_rq_t *rq = rq_of(1U);
  assert(rq->current_thread == rq->idle_thread);

  g_after_switch = sleep_and_return_to_idle;
  sched_note_irq_origin(true);
  if (by_tick) {
    sched_on_timer_tick();
  } else {
    sched_handle_ipi(HAL_IPI_RESCHEDULE);
  }
  /* What arrived meanwhile is served at the end of the first interrupt */
  assert(g_after_switch == NULL && first->state == THREAD_STATE_SLEEPING);
  assert(rq->current_thread == g_woken && rq->deferred_ticks == 0U && !rq->idle_in_irq);
}

static void run_without(uint32_t stopped, uint32_t rounds) {
  for (uint32_t i = 0; i < rounds; ++i) {
    g_now += BH_KTIME_NS_PER_MS;
    for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
      if (cpu != stopped) {
        tick(cpu);
      }
    }
  }
}

/* As assert_settled_on(), while a stopped CPU may still hold a place reserved for it. */
static void assert_taken_back(bh_thread_t *t, uint32_t cpu) {
  assert(t->owner_cpu == cpu && t->migration_state == SCHED_MIG_NONE);
  for (uint32_t i = 0; i < CPUS; ++i) {
    sched_entity_t *entity = sched_find_entity_by_tid_local(rq_of(i), t->thread_id);
    if (i == cpu) {
      assert(entity && t->cpu_context == &entity->context);
      assert(entity->is_on_runqueue || rq_of(i)->current_thread == t);
      assert(((unsigned char *)&entity->context)[0] == 0x5A);
    } else {
      assert(!entity || (!entity->runnable && !entity->is_on_runqueue));
      assert(rq_of(i)->current_thread != t);
    }
  }
}

/* Long enough for the others to notice, whose tick is 1 ms */
#define NOTICE_ROUNDS 6000U

static uint32_t commands_in_use(uint32_t cpu) {
  uint32_t count = 0;
  for (size_t i = 0; i < SCHED_CMD_BITMAP_WORDS; ++i) {
    count += (uint32_t)__builtin_popcount(rq_of(cpu)->outbound_alloc_bitmap[i]);
  }
  return count;
}

static void test_silence_is_noticed_and_ends(void) {
  reset();
  run_without(1U, NOTICE_ROUNDS);
  g_cpu = 0U;
  assert(sched_cpu_is_silent(1U) && !sched_cpu_is_silent(2U) && !sched_cpu_is_silent(0U));
  bh_thread_t *t = ready_thread();
  assert(sched_migrate_tid(t->thread_id, 1U) == K_ERR_DEV_OFFLINE);
  bh_thread_t *fresh = thread_create_detached(NULL, entry);
  assert(fresh && sched_enqueue(fresh, 1U) == K_ERR_DEV_OFFLINE && fresh->owner_cpu == 0U);
  assert(commands_in_use(0U) == 0U);

  /* A CPU that was itself stopped must not suspect the others when it continues */
  tick(1U);
  assert(!sched_cpu_is_silent(0U) && !sched_cpu_is_silent(2U));
  tick(0U);
  assert(!sched_cpu_is_silent(1U));
}

/* The target stops after each possible number of protocol passes, with the home CPU as
 * the source or as a third CPU, and continues later. */
static void test_target_stops_during_move(void) {
  uint32_t given_up = 0;
  uint32_t held = 0;
  for (uint32_t home = 0; home < CPUS; home += 2U) {
    for (uint32_t passes = 0; passes < 24U; ++passes) {
      reset();
      g_cpu = home;
      bh_thread_t *t = ready_thread();
      uint64_t tid = t->thread_id;
      if (home != 0U) {
        assert(sched_set_affinity(tid, 1U << 0U) == 0);
        run_all(10U);
      }
      g_cpu = 0U;
      assert(sched_set_affinity(tid, SCHED_AFFINITY_ANY) == 0);
      assert(sched_migrate_tid(tid, 1U) == K_ERR_IN_PROGRESS);
      for (uint32_t i = 0; i < passes; ++i) {
        tick(i % CPUS);
      }
      run_without(1U, NOTICE_ROUNDS);
      assert(sched_allowed_cpus(t) == ((1U << CPUS) - 1U & ~(1U << 1U)));
      if (t->owner_cpu != 1U) {
        /* Before the commit: it runs on, and nobody else has it. */
        given_up++;
        assert_taken_back(t, t->owner_cpu);
      } else {
        /* After it: only the target may ever run it. */
        held++;
        for (uint32_t cpu = 0; cpu < CPUS; cpu += 2U) {
          assert(rq_of(cpu)->current_thread != t);
          sched_entity_t *left = sched_find_entity_by_tid_local(rq_of(cpu), tid);
          assert(!left || (!left->runnable && !left->is_on_runqueue));
        }
      }
      run_all(50U); /* late answers */
      assert_settled_on(t, t->owner_cpu);
      assert(commands_in_use(0U) + commands_in_use(1U) + commands_in_use(2U) == 0U);
      g_cpu = t->owner_cpu;
      assert(sched_set_affinity(tid, 1U << 1U) == 0); /* and CPU 1 is usable again */
      run_all(20U);
      assert_settled_on(t, 1U);
    }
  }
  assert(given_up != 0U && held != 0U);
}

/* The home CPU decides about ownership. It stops while two others exchange the thread. */
static void test_home_stops_during_move(void) {
  for (uint32_t passes = 0; passes < 24U; ++passes) {
    reset();
    g_cpu = 2U;
    bh_thread_t *t = ready_thread();
    assert(sched_set_affinity(t->thread_id, 1U << 0U) == 0);
    run_all(10U);
    g_cpu = 0U;
    assert(sched_set_affinity(t->thread_id, 3U) == 0);
    assert(sched_migrate_tid(t->thread_id, 1U) == K_ERR_IN_PROGRESS);
    for (uint32_t i = 0; i < passes; ++i) {
      tick(i % CPUS);
    }
    run_without(2U, NOTICE_ROUNDS);
    uint32_t runnable = 0;
    for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
      sched_entity_t *entity = sched_find_entity_by_tid_local(rq_of(cpu), t->thread_id);
      runnable += entity && (entity->is_on_runqueue || rq_of(cpu)->current_thread == t);
    }
    assert(runnable <= 1U);
    run_all(50U);
    assert_settled_on(t, t->owner_cpu);
    assert(commands_in_use(0U) == 0U);
  }
}

/* Each clean-up step of an ended process fails in turn. The slot must not be reused, and
 * its address space not be forgotten, until all steps are confirmed. */
static void test_process_cleanup_is_retried(void) {
  for (uint32_t failing = 0; failing <= 5U; ++failing) {
    reset();
    memset(&g_table, 0, sizeof(g_table));
    g_table.id_allocator.capacity = BH_CAP_FIRST_SLOTS;
    bh_process_t *p = process_create("ended");
    assert(p);
    g_table.entries[0] = (capability_entry_t){.id = 1U, .in_use = 1U, .type = CAP_TYPE_PROCESS,
                                              .object_ref = (uint64_t)(uintptr_t)p};
    g_table.entries[1] = (capability_entry_t){.id = 2U, .in_use = 1U, .type = CAP_TYPE_VM_SPACE,
                                              .object_ref = (uint64_t)(uintptr_t)&g_aspace};
    process_slot_t *slot = (process_slot_t *)(void *)((char *)p - offsetof(process_slot_t, process));
    g_cleanups = 0U;
    g_fail_in = failing;
    assert(process_destroy(p) == K_OK);
    assert(slot->in_use == (failing != 0U));
    assert(process_destroy(p) == K_ERR_NOT_FOUND); /* it has ended for everybody */
    sched_finish_ended_processes();
    assert(!slot->in_use);
    /* two revokes, two address spaces and the table, each confirmed once */
    assert(g_cleanups == 5U);
    sched_finish_ended_processes();
    assert(g_cleanups == 5U);
  }
}

/* The program that starts others pays for them until each is gone for good. */
static void test_started_processes_are_limited(void) {
  reset();
  memset(&g_table, 0, sizeof(g_table));
  bh_process_t *root = process_create("root");
  mem_account_t *account = root->account;
  assert(account->object_limit[MEM_ACCOUNT_PROCESSES] == MEM_ACCOUNT_NO_LIMIT);
  bh_process_t *child = NULL, *second = NULL, *third = NULL;

  /* A child has a part of each table, and what it starts no more than itself */
  assert(process_create_for("child", account, &child) == K_OK);
  assert(child->account->object_limit[MEM_ACCOUNT_PROCESSES] == SCHED_MAX_PROCESSES / 4U);
  assert(child->account->object_limit[MEM_ACCOUNT_ENDPOINTS] ==
         BHARAT_IPC_ENDPOINTS_PER_CORE / 4U);
  assert(account->objects[MEM_ACCOUNT_PROCESSES] == 1U);
  mem_account_t *starter = child->account;
  starter->object_limit[MEM_ACCOUNT_PROCESSES] = 1U;
  starter->object_limit[MEM_ACCOUNT_ENDPOINTS] = 2U;
  starter->limit = 12345U;
  assert(process_create_for("second", starter, &second) == K_OK);
  assert(second->account->object_limit[MEM_ACCOUNT_PROCESSES] == 1U);
  assert(second->account->object_limit[MEM_ACCOUNT_ENDPOINTS] == 2U);
  assert(second->account->limit == 12345U);
  assert(process_create_for("third", starter, &third) == K_ERR_QUOTA_EXCEEDED && third == NULL);
  assert(process_create_for("third", account, &third) == K_OK);

  /* It counts until its slot is free, also if its starter has gone */
  g_fail_in = 1U;
  assert(process_destroy(second) == K_OK);
  assert(starter->objects[MEM_ACCOUNT_PROCESSES] == 1U);
  assert(process_create_for("again", starter, &second) == K_ERR_QUOTA_EXCEEDED);
  mem_account_get(starter);
  assert(process_destroy(child) == K_OK && starter->objects[MEM_ACCOUNT_PROCESSES] == 1U);
  sched_finish_ended_processes();
  assert(starter->objects[MEM_ACCOUNT_PROCESSES] == 0U && starter->refs == 1U);
  mem_account_put(starter);
  assert(process_destroy(third) == K_OK && account->objects[MEM_ACCOUNT_PROCESSES] == 0U);

  /* The table is full: what is refused does not count */
  uint32_t started = 0U;
  while (process_create_for("many", account, &child) == K_OK) ++started;
  assert(started > 20U && account->objects[MEM_ACCOUNT_PROCESSES] == started);
}

static bh_thread_t *thread_of(bh_process_t *program) {
  bh_thread_t *t = thread_create(program, entry);
  assert(t && t->process == program && t->owner_cpu == 0U);
  t->first_user_entry_valid = 1U;
  t->kernel_work = true; /* which keeps it at home */
  memset(t->cpu_context, 0x5A, 16);
  return t;
}

static uint32_t g_ended_calls;
static void on_threads_ended(bh_process_t *process) {
  assert(process->threads == 0U);
  ++g_ended_calls;
}

/* A copy of a program has a part in the limits of the original, and may have nobody who asks
 * how it ended */
static void test_copies_of_a_program(void) {
  static const personality_ops_t ops = {.threads_ended = on_threads_ended};
  reset();
  memset(&g_table, 0, sizeof(g_table));
  bh_process_t *root = process_create("root");
  bh_process_t *program = NULL, *copy = NULL, *second = NULL;
  assert(process_create_for("child", root->account, &program) == K_OK);
  mem_account_t *account = program->account;
  account->object_limit[MEM_ACCOUNT_PROCESSES] = 2U;
  program->personality_ops = &ops;
  program->brk_start = 0x5000U;
  program->priority_limit = 7U;
  assert(process_create_copy(program, &copy) == K_OK);
  assert(copy->account == account && copy->process_id != program->process_id);
  assert(copy->personality_ops == &ops && copy->brk_start == 0x5000U && copy->priority_limit == 7U);
  assert(process_create_copy(program, &second) == K_OK);
  bh_process_t *third = NULL;
  assert(process_create_copy(program, &third) == K_ERR_QUOTA_EXCEEDED && !third);
  assert(account->objects[MEM_ACCOUNT_PROCESSES] == 2U);

  uint32_t cursor = 0U, seen = 0U;
  const bh_process_t *next;
  while ((next = process_next(&cursor)) != NULL)
    seen += next == root || next == program || next == copy || next == second;
  assert(seen == 4U);

  /* Its end tells the personality, then whoever waits. It stays until it is asked for. */
  wait_source_t ended = {0};
  copy->exit_source = &ended;
  g_ended_calls = 0U;
  bh_thread_t *thread = thread_create(copy, entry);
  assert(thread && thread_destroy(thread) == K_OK && g_ended_calls == 1U);
  sched_finish_ended_processes();
  assert(account->objects[MEM_ACCOUNT_PROCESSES] == 2U);
  assert(process_destroy(copy) == K_OK && account->objects[MEM_ACCOUNT_PROCESSES] == 1U);

  second->unattended = true;
  thread = thread_create(second, entry);
  sched_finish_ended_processes();
  assert(thread && account->objects[MEM_ACCOUNT_PROCESSES] == 1U);
  assert(thread_destroy(thread) == K_OK);
  sched_finish_ended_processes();
  assert(account->objects[MEM_ACCOUNT_PROCESSES] == 0U);
}

static uint32_t threads_of(const bh_process_t *program) {
  uint32_t count = 0U, cursor = 0U;
  g_cpu = program->owner_core_id;
  while (process_next_thread(program->process_id, &cursor)) ++count;
  assert(count == program->account->objects[MEM_ACCOUNT_THREADS]);
  return count;
}

static void make_current(bh_thread_t *t, uint32_t priority) {
  g_cpu = 0U;
  assert(sched_set_priority(t->thread_id, priority) == 0);
  if (sched_current_thread() != t) sched_reschedule();
  assert(sched_current_thread() == t);
}

typedef enum {
  ENDED_BY_LAUNCHER,
  FAULT_AT_HOME,
  FAULT_AWAY,       /* and its home does not answer */
  WAYS_TO_END
} way_to_end_t;

/* One thread waits, one is on another CPU and one on its way to a third. */
static void test_all_threads_end_with_the_program(void) {
  for (uint32_t way = 0; way < WAYS_TO_END; ++way) {
    for (uint32_t passes = 0; passes < 12U; ++passes) {
      reset();
      memset(&g_table, 0, sizeof(g_table));
      g_waits_cancelled = 0U;
      static address_space_t space; /* idle CPUs may be in it when the program ends */
      g_idle_may_stay = true;
      g_next_space = &space;
      bh_process_t *program = process_create("threads");
      g_next_space = &g_aspace;
      bh_process_t *other = process_create("other");
      bh_thread_t *bystander = thread_of(other);
      bh_thread_t *first = thread_of(program);
      assert(program->main_thread == first && !program->ending);

      bh_thread_t *waiting = thread_of(program);
      waiting->priority = waiting->base_priority = 20U;
      assert(sched_set_priority(waiting->thread_id, 20U) == 0);
      sched_reschedule();
      assert(sched_current_thread() == waiting);
      waiting->state = THREAD_STATE_BLOCKED;
      sched_block();
      assert(sched_current_thread() != waiting && waiting->state == THREAD_STATE_BLOCKED);

      bh_thread_t *away = thread_of(program);
      away->kernel_work = false;
      assert(sched_place_thread(away, 1U << 1U, 0U) == K_OK);
      run_all(10U);
      assert_settled_on(away, 1U);
      g_cpu = 0U;
      bh_thread_t *moving = thread_of(program);
      assert(threads_of(program) == 4U);
      moving->kernel_work = false;
      assert(sched_place_thread(moving, 1U << 2U, 0U) == K_OK);
      for (uint32_t i = 0; i < passes; ++i) tick(i % CPUS);

      g_cpu = 0U;
      switch (way) {
      case ENDED_BY_LAUNCHER:
        make_current(bystander, 22U);
        assert(process_end_threads(program) == K_OK);
        break;
      default:
        make_current(first, 21U);
        /* The one that ends the others goes on until it ends itself */
        if (passes % 2U == 1U) assert(process_end_threads(program) == K_OK);
        assert(first->state == THREAD_STATE_RUNNING);
        (void)thread_raise_fault(first, THREAD_FAULT_SEGV);
        break;
      case FAULT_AWAY:
        g_cpu = 1U;
        assert(sched_current_thread() == away);
        (void)thread_raise_fault(away, THREAD_FAULT_SEGV);
        break;
      }
      run_all(20U);
      assert(program->ending);
      int32_t status = 0;
      if (way == FAULT_AWAY) {
        assert(threads_of(program) == 3U);
        assert(process_ended_by(program, &status) == PROCESS_RUNS); /* not yet */
        g_cpu = 0U;
        assert(process_destroy(program) == K_ERR_BUSY);
        make_current(bystander, 22U);
        sched_finish_ended_processes(); /* the home CPU finds out */
        run_all(20U);
      }
      assert(threads_of(program) == 0U && g_waits_cancelled == 1U);
      const process_end_reason_t reason = process_ended_by(program, &status);
      assert(way == ENDED_BY_LAUNCHER ? reason == PROCESS_EXITED && status == 0
                                      : reason == PROCESS_FAULTED && status == THREAD_FAULT_SEGV);
      assert(threads_of(other) == 1U && bystander->state != THREAD_STATE_TERMINATED);
      g_cpu = 0U;
      assert(!other->ending && process_destroy(program) == K_OK);
      assert(process_destroy(program) == K_ERR_NOT_FOUND);
      g_idle_may_stay = false;
    }
  }
}

/* The others go on without the first one, and the program ends with its last thread. */
static void test_program_outlives_its_first_thread(void) {
  for (uint32_t stopped = 0; stopped < 3U; ++stopped) {
    reset();
    memset(&g_table, 0, sizeof(g_table));
    bh_process_t *program = process_create("outlives");
    bh_process_t *other = process_create("other");
    bh_thread_t *bystander = thread_of(other);
    bh_thread_t *first = thread_of(program);
    bh_thread_t *away = thread_of(program);
    const uint64_t first_id = first->thread_id;
    int32_t status = 0;
    assert(program->first_thread_id == first_id && program->threads == 2U);
    away->kernel_work = false;
    assert(sched_place_thread(away, 1U << 1U, 0U) == K_OK);
    run_all(10U);
    assert_settled_on(away, 1U);

    make_current(first, 21U);
    program->first_thread_status = 7;
    assert(sched_mark_thread_terminated(first) == 0);
    sched_reschedule();
    run_all(5U);
    assert(!sched_thread_exists(first_id) && threads_of(program) == 1U);
    assert(!program->ending && !program->main_thread && program->first_thread_id == first_id);
    assert(process_ended_by(program, &status) == PROCESS_RUNS);
    g_cpu = 0U;
    make_current(bystander, 22U);
    assert(process_destroy(program) == K_ERR_BUSY);

    /* A later thread does not become the first one, also in the same place */
    bh_thread_t *later = thread_of(program);
    assert(program->first_thread_id == first_id && !program->main_thread);
    assert(sched_terminate_tid(later->thread_id) == K_OK);
    run_all(5U);
    assert(threads_of(program) == 1U && !program->ending);

    g_cpu = 0U;
    if (stopped == 1U) process_record_end(program, PROCESS_EXITED, -3);
    if (stopped == 2U) process_record_end(program, PROCESS_TERMINATED, 0);
    process_record_end(program, stopped == 0U ? PROCESS_EXITED : PROCESS_FAULTED, 7); /* too late */
    assert(process_ended_by(program, &status) == PROCESS_RUNS);
    assert(sched_terminate_tid(away->thread_id) == K_OK);
    assert(threads_of(program) == 1U); /* its CPU has not answered */
    assert(process_ended_by(program, &status) == PROCESS_RUNS);
    run_all(10U);
    assert(threads_of(program) == 0U && program->ending);
    const process_end_reason_t reason = process_ended_by(program, &status);
    assert(reason == (stopped == 2U ? PROCESS_TERMINATED : PROCESS_EXITED));
    assert(status == (stopped == 0U ? 7 : stopped == 1U ? -3 : 0));
    g_cpu = 0U;
    assert(process_destroy(program) == K_OK);
  }
}

/* Whoever joins a thread waits for this, so it must not take until the next tick. */
static void test_ended_threads_go_without_a_tick(void) {
  for (uint32_t cpu = 0; cpu < 2U; ++cpu) {
    reset();
    memset(&g_table, 0, sizeof(g_table));
    bh_process_t *program = process_create("ends");
    bh_thread_t *joiner = thread_of(program);
    bh_thread_t *t = thread_of(program);
    const uint64_t id = t->thread_id;
    if (cpu != 0U) {
      t->kernel_work = false;
      assert(sched_place_thread(t, 1U << cpu, 0U) == K_OK);
      run_all(10U);
      assert_settled_on(t, cpu);
    } else {
      make_current(t, 20U);
    }
    const uint64_t ticks = rq_of(0U)->total_ticks + rq_of(cpu)->total_ticks;
    g_cpu = cpu;
    assert(sched_current_thread() == t);
    g_rung = 0U;
    assert(sched_mark_thread_terminated(t) == 0);
    sched_reschedule();
    assert(sched_current_thread() != t && (g_rung & (1U << cpu)) != 0U);
    sched_handle_ipi(HAL_IPI_RESCHEDULE);
    if (cpu != 0U) {
      assert(sched_thread_exists(id) || threads_of(program) == 2U);
      g_cpu = 0U;
      sched_handle_ipi(HAL_IPI_RESCHEDULE); /* gets it back and frees it at once */
    }
    assert(threads_of(program) == 1U && joiner->state != THREAD_STATE_TERMINATED);
    assert(rq_of(0U)->total_ticks + rq_of(cpu)->total_ticks == ticks);
  }
}

static bool in_own_space(uint32_t cpu) {
  return g_cpu_locals[cpu].current_as == rq_of(cpu)->idle_thread->process->addr_space;
}

/* CPU 1 idles in the address space of a program whose thread waits there. */
static bh_thread_t *idle_in_space_of(bh_process_t *program) {
  bh_thread_t *t = thread_of(program);
  t->kernel_work = false;
  assert(sched_place_thread(t, 1U << 1U, 0U) == K_OK);
  run_all(10U);
  assert_settled_on(t, 1U);
  g_cpu = 1U;
  assert(sched_current_thread() == t && g_cpu_locals[1].current_as == program->addr_space);
  g_space_loads = 0U;
  t->state = THREAD_STATE_BLOCKED;
  sched_block();
  assert(sched_current_thread() == rq_of(1U)->idle_thread);
  assert(g_space_loads == 0U && g_cpu_locals[1].current_as == program->addr_space);
  return t;
}

static void test_idle_cpu_stays_in_the_space_for_a_moment(void) {
  static address_space_t space, other_space;
  for (uint32_t end = 0; end < 6U; ++end) {
    reset();
    memset(&g_table, 0, sizeof(g_table));
    g_idle_may_stay = true;
    g_next_space = &space;
    bh_process_t *program = process_create("waits");
    g_next_space = &other_space;
    bh_process_t *other = process_create("other");
    g_next_space = &g_aspace;
    bh_thread_t *t = idle_in_space_of(program);
    switch (end) {
    case 0U: /* it goes on: nothing to load */
      sched_wakeup(t);
      sched_reschedule();
      assert(sched_current_thread() == t && g_space_loads == 0U);
      break;
    case 1U: /* the next tick ends it, before the CPU can stop its tick */
      g_now += BH_KTIME_NS_PER_MS;
      sched_note_irq_origin(true);
      sched_on_timer_tick();
      assert(g_space_loads == 1U && in_own_space(1U));
      sched_wakeup(t);
      sched_reschedule();
      assert(sched_current_thread() == t && g_space_loads == 2U);
      break;
    case 2U: /* another program is next */
      g_cpu = 0U;
      bh_thread_t *next = thread_of(other);
      next->kernel_work = false;
      assert(sched_place_thread(next, 1U << 1U, 0U) == K_OK);
      for (uint32_t i = 0; i < 40U && rq_of(1U)->current_thread != next; ++i) {
        tick(0U);
        g_cpu = 1U;
        sched_handle_ipi(HAL_IPI_RESCHEDULE);
      }
      assert(g_space_loads == 1U && g_cpu_locals[1].current_as == other->addr_space);
      break;
    case 3U: /* the thread ends without running again; aspace_destroy() looks at every CPU */
      assert(sched_terminate_tid(t->thread_id) == K_OK);
      sched_reap_terminated_threads();
      assert(sched_current_thread() == rq_of(1U)->idle_thread && in_own_space(1U));
      break;
    case 4U: /* it ends while it runs, so it does not go on */
      sched_wakeup(t);
      sched_reschedule();
      assert(sched_current_thread() == t);
      t->state = THREAD_STATE_TERMINATED;
      sched_reschedule();
      assert(sched_current_thread() == rq_of(1U)->idle_thread && in_own_space(1U));
      break;
    default: /* no tick would ever end it */
      sched_wakeup(t);
      sched_reschedule();
      rq_of(1U)->tick_running = false;
      t->state = THREAD_STATE_BLOCKED;
      sched_block();
      assert(in_own_space(1U));
      break;
    }
    g_idle_may_stay = false;
  }
}

/* The CPU's own thread leaves for another CPU, and its idle thread takes over first. */
static void test_idle_cpu_leaves_with_the_last_thread(void) {
  static address_space_t space;
  reset();
  memset(&g_table, 0, sizeof(g_table));
  g_idle_may_stay = true;
  g_next_space = &space;
  bh_process_t *program = process_create("moves");
  g_next_space = &g_aspace;
  bh_thread_t *t = idle_in_space_of(program);
  sched_wakeup(t);
  assert(sched_set_affinity(t->thread_id, 1U << 2U) == 0);
  while (t->owner_cpu != 2U) { /* on interrupts only: no tick of CPU 1 */
    assert(run_on_interrupts_only() != 0U);
  }
  assert(in_own_space(1U));
  g_idle_may_stay = false;
}

/* Two CPUs wake the same thread, one of them twice. Every command is answered. */
static void test_repeated_wake_is_harmless(void) {
  reset();
  bh_thread_t *t = ready_thread();
  sched_reschedule();
  assert(sched_current_thread() == t);
  t->state = THREAD_STATE_BLOCKED;
  sched_block();
  for (uint32_t i = 0; i < 3U; ++i) {
    g_cpu = 1U + i / 2U;
    assert(sched_wake_tid_with_priority(t->thread_id, UINT32_MAX) == 0);
  }
  assert(t->state == THREAD_STATE_BLOCKED);
  run_all(5U);
  assert(rq_of(0U)->current_thread == t && rq_of(0U)->runnable_count == 0U);
  for (uint32_t cpu = 1; cpu < CPUS; ++cpu) {
    for (uint32_t word = 0; word < SCHED_CMD_BITMAP_WORDS; ++word) {
      assert(rq_of(cpu)->outbound_alloc_bitmap[word] == 0U);
    }
  }
}

/* As thread_wait_finish() does until the switch, which here comes back at once */
static void fall_asleep(bh_thread_t *thread, thread_wait_kind_t kind, uint64_t key, uint32_t bits,
                        uint32_t priority) {
  make_current(thread, priority);
  thread_wait_begin(kind, key, bits);
  thread->wait_asleep = true;
  sched_block();
  assert(sched_current_thread() != thread && thread->state == THREAD_STATE_BLOCKED);
}

static void test_waits_of_a_program(void) {
  reset();
  memset(&g_table, 0, sizeof(g_table));
  bh_process_t *program = process_create("waits");
  bh_process_t *other = process_create("other");
  bh_thread_t *first = thread_of(program);
  bh_thread_t *ends = thread_of(program);
  bh_thread_t *waiting[4];
  for (uint32_t i = 0; i < 4U; ++i) waiting[i] = thread_of(i < 3U ? program : other);
  const uint64_t ends_id = ends->thread_id;

  /* The longest wait first, whatever the order of the slots, and only in the same program */
  fall_asleep(waiting[3], THREAD_WAIT_WORD, 0x1000U, UINT32_MAX, 20U);
  fall_asleep(waiting[2], THREAD_WAIT_WORD, 0x1000U, 1U, 20U);
  fall_asleep(waiting[0], THREAD_WAIT_WORD, 0x1000U, 2U, 20U);
  fall_asleep(waiting[1], THREAD_WAIT_WORD, 0x1000U, 1U, 20U);
  make_current(first, 23U);
  assert(thread_wake(program, THREAD_WAIT_WORD, 0x1004U, UINT32_MAX, 9U) == 0U);
  assert(thread_wake(program, THREAD_WAIT_END, 0x1000U, UINT32_MAX, 9U) == 0U);
  assert(thread_wake(program, THREAD_WAIT_WORD, 0x1000U, UINT32_MAX, 0U) == 0U);
  assert(thread_wake(program, THREAD_WAIT_WORD, 0x1000U, 2U, 9U) == 1U);
  assert(waiting[0]->state == THREAD_STATE_READY);
  assert(thread_wake(program, THREAD_WAIT_WORD, 0x1000U, 1U, 1U) == 1U);
  assert(waiting[2]->state == THREAD_STATE_READY && waiting[1]->state == THREAD_STATE_BLOCKED);
  assert(thread_wake(program, THREAD_WAIT_WORD, 0x1000U, UINT32_MAX, 9U) == 1U);
  assert(waiting[1]->state == THREAD_STATE_READY);
  assert(waiting[3]->state == THREAD_STATE_BLOCKED);

  /* It still looks at the word, and sleeps for another reason: not woken, but not missed */
  make_current(waiting[0], 24U);
  waiting[0]->wait_asleep = false;
  thread_wait_begin(THREAD_WAIT_WORD, 0x2000U, UINT32_MAX);
  sched_block();
  assert(thread_wake(program, THREAD_WAIT_WORD, 0x2000U, UINT32_MAX, 1U) == 1U);
  assert(waiting[0]->state == THREAD_STATE_BLOCKED);
  sched_wakeup(waiting[0]);
  make_current(waiting[0], 25U);
  assert(thread_wait_finish(THREAD_WAIT_FOREVER) == K_OK);
  thread_wait_begin(THREAD_WAIT_WORD, 0x2000U, UINT32_MAX);
  assert(thread_wait_finish(0U) == K_ERR_TIMEOUT);
  assert(thread_wake(program, THREAD_WAIT_WORD, 0x2000U, UINT32_MAX, 1U) == 0U);

  /* The end of a thread, but not before its stack is free */
  waiting[1]->wait_asleep = false;
  fall_asleep(waiting[1], THREAD_WAIT_END, ends_id, UINT32_MAX, 26U);
  assert(sched_terminate_tid(ends_id) == K_OK);
  for (uint32_t i = 0; i < 40U && waiting[1]->wait_kind != THREAD_WAIT_NONE; ++i) tick(0U);
  assert(waiting[1]->wait_kind == THREAD_WAIT_NONE && !sched_thread_exists(ends_id));
  g_cpu = 0U;
  assert(thread_wake(other, THREAD_WAIT_WORD, 0x1000U, UINT32_MAX, 9U) == 1U);
}

/* As wait_set_finish() does until the switch */
static void sleep_for_set(bh_thread_t *thread) {
  thread->wait_asleep = true;
  sched_block();
  assert(sched_current_thread() != thread && thread->state == THREAD_STATE_BLOCKED);
}

static void test_waits_for_sources(void) {
  reset();
  memset(&g_table, 0, sizeof(g_table));
  static wait_source_t sources[3]; /* zero is ready to use */
  wait_entry_t entries[3][2];
  wait_set_t sets[3];
  bh_process_t *program = process_create("sources");
  bh_process_t *other = process_create("others");
  bh_thread_t *first = thread_of(program);
  bh_thread_t *waiting[3];
  for (uint32_t i = 0; i < 3U; ++i) waiting[i] = thread_of(i < 2U ? program : other);

  assert(wait_source_notify(&sources[0]) == 0U);

  /* 0 waits for two sources, 1 for the first, and 2, of another program, for the second */
  make_current(waiting[0], 20U);
  wait_set_begin(&sets[0], entries[0], 2U);
  assert(wait_set_add(&sets[0], &sources[0]) == K_OK);
  assert(wait_set_add(&sets[0], &sources[1]) == K_OK);
  assert(wait_set_add(&sets[0], &sources[2]) == K_ERR_NO_RESOURCES);
  sleep_for_set(waiting[0]);
  for (uint32_t i = 1; i < 3U; ++i) {
    make_current(waiting[i], 20U);
    wait_set_begin(&sets[i], entries[i], 1U);
    assert(wait_set_add(&sets[i], &sources[i - 1U]) == K_OK);
    sleep_for_set(waiting[i]);
  }
  make_current(first, 23U);
  assert(wait_source_notify(&sources[2]) == 0U);
  assert(wait_source_notify(&sources[1]) == 2U);
  assert(waiting[0]->state == THREAD_STATE_READY && waiting[2]->state == THREAD_STATE_READY);
  assert(waiting[1]->state == THREAD_STATE_BLOCKED);

  /* What is left of its wait goes when it runs, and then nobody counts it */
  waiting[0]->wait_asleep = false;
  make_current(waiting[0], 24U);
  assert(sources[0].count == 2U && sources[1].count == 0U);
  assert(wait_set_finish(&sets[0], WAIT_NO_END) == K_OK);
  assert(!waiting[0]->wait_set && sources[0].count == 1U);

  /* A change between the look and the sleep is not missed, a late one does no harm */
  wait_set_begin(&sets[0], entries[0], 2U);
  assert(wait_set_add(&sets[0], &sources[2]) == K_OK);
  assert(wait_source_notify(&sources[2]) == 1U);
  assert(wait_set_finish(&sets[0], WAIT_NO_END) == K_OK);
  wait_set_begin(&sets[0], entries[0], 2U);
  assert(wait_set_add(&sets[0], &sources[2]) == K_OK);
  wait_set_cancel(&sets[0]);
  assert(!waiting[0]->wait_set && waiting[0]->wait_kind == THREAD_WAIT_NONE);
  assert(wait_source_notify(&sources[2]) == 0U);

  /* The time ends the wait, and one that is over does not sleep */
  wait_set_begin(&sets[0], entries[0], 2U);
  assert(wait_set_add(&sets[0], &sources[2]) == K_OK);
  assert(wait_set_finish(&sets[0], 0U) == K_ERR_TIMEOUT);
  assert(sources[2].count == 0U && list_empty(&sources[2].entries));

  /* A thread is ended while it waits. Its stack goes, so nothing may point to it. */
  const uint64_t id = waiting[1]->thread_id;
  assert(sources[0].count == 1U);
  assert(sched_terminate_tid(id) == K_OK);
  for (uint32_t i = 0; i < 40U && sched_thread_exists(id); ++i) tick(0U);
  assert(!sched_thread_exists(id));
  assert(sources[0].count == 0U && list_empty(&sources[0].entries));
  g_cpu = 0U;
  assert(wait_source_notify(&sources[0]) == 0U);
}

/* A thread of the program that waits on that CPU, away from home */
static bh_thread_t *waits_away(bh_process_t *program, uint32_t cpu, uint64_t key) {
  g_cpu = 0U;
  bh_thread_t *t = thread_of(program);
  t->kernel_work = false;
  assert(sched_place_thread(t, 1U << cpu, 20U) == K_OK);
  run_all(10U);
  assert_settled_on(t, cpu);
  g_cpu = cpu;
  sched_reschedule();
  assert(sched_current_thread() == t);
  sched_begin_kernel_work_here();
  thread_wait_begin(THREAD_WAIT_WORD, key, UINT32_MAX);
  t->wait_asleep = true;
  sched_block();
  assert(t->state == THREAD_STATE_BLOCKED && t->owner_cpu == cpu);
  g_cpu = 0U;
  return t;
}

static void test_waits_on_other_cpus(void) {
  reset();
  memset(&g_table, 0, sizeof(g_table));
  bh_process_t *program = process_create("away");
  bh_thread_t *first = thread_of(program);
  bh_thread_t *one = waits_away(program, 1U, 0x3000U);
  bh_thread_t *two = waits_away(program, 2U, 0x3000U);
  make_current(first, 23U);

  /* The CPU that has the thread wakes it, and only as many as asked for */
  assert(thread_wake(program, THREAD_WAIT_WORD, 0x3000U, UINT32_MAX, 1U) == 1U);
  assert(one->wait_kind == THREAD_WAIT_NONE && one->state == THREAD_STATE_BLOCKED);
  assert(one->turns.woken_by == 0U);
  tick(1U);
  assert(one->turns.woken_by == 1U); /* CPU 0 */
  tick(2U);
  assert(one->state != THREAD_STATE_BLOCKED && one->owner_cpu == 1U);
  assert(two->state == THREAD_STATE_BLOCKED);

  /* This wake-up is late: the thread woke by itself, saw it, and waits for something else */
  g_cpu = 0U;
  assert(thread_wake(program, THREAD_WAIT_WORD, 0x3000U, UINT32_MAX, 9U) == 1U);
  two->wait_asleep = false;
  thread_wait_forget(two);
  two->wait_kind = THREAD_WAIT_NONE;
  assert(sched_wake_from_wait(two->thread_id, two->wait_number + 1U) == 0);
  tick(2U);
  assert(two->state == THREAD_STATE_BLOCKED);
  g_cpu = 2U;
  const uint32_t number = two->wait_number;
  sched_wakeup(two);
  sched_reschedule();
  assert(sched_current_thread() == two);
  thread_wait_begin(THREAD_WAIT_WORD, 0x4000U, UINT32_MAX);
  assert(two->wait_number != number);
  two->wait_asleep = true;
  sched_block();
  g_cpu = 0U;
  assert(sched_wake_from_wait(two->thread_id, number) == 0);
  tick(2U);
  assert(two->state == THREAD_STATE_BLOCKED && two->wait_kind == THREAD_WAIT_WORD);

  /* A thread that ends while it waits is not woken, and does not count */
  g_cpu = 0U;
  const uint64_t id = two->thread_id;
  assert(sched_terminate_tid(id) == K_OK);
  run_all(10U);
  g_cpu = 0U;
  assert(!sched_thread_exists(id));
  assert(thread_wake(program, THREAD_WAIT_WORD, 0x4000U, UINT32_MAX, 9U) == 0U);
}

/* Who was woken while it looked at the word has to say so: the other side counts on it */
static void test_wait_that_is_given_up(void) {
  reset();
  memset(&g_table, 0, sizeof(g_table));
  bh_process_t *program = process_create("cancels");
  make_current(thread_of(program), 20U);
  thread_wait_begin(THREAD_WAIT_WORD, 0x1000U, UINT32_MAX);
  assert(!thread_wait_cancel());
  assert(thread_wake(program, THREAD_WAIT_WORD, 0x1000U, UINT32_MAX, 1U) == 0U);
  thread_wait_begin(THREAD_WAIT_WORD, 0x1000U, UINT32_MAX);
  assert(thread_wake(program, THREAD_WAIT_WORD, 0x1000U, UINT32_MAX, 1U) == 1U);
  assert(thread_wait_cancel());
  thread_wait_begin(THREAD_WAIT_WORD, 0x1000U, UINT32_MAX);
  assert(thread_wake(program, THREAD_WAIT_WORD, 0x1000U, UINT32_MAX, 1U) == 1U);
  assert(thread_wait_finish(0U) == K_OK); /* and not a timeout */
}

/* Of two programs, on two CPUs. The table stands for that of the CPU. */
/* A notice ends the waits that a program asked for, and reaches a thread wherever it is */
static void test_notice(void) {
  reset();
  memset(&g_table, 0, sizeof(g_table));
  bh_process_t *program = process_create("notice");
  bh_thread_t *first = thread_of(program);
  bh_thread_t *waits = thread_of(program);
  bh_thread_t *joins = thread_of(program);

  fall_asleep(waits, THREAD_WAIT_WORD, 0x1000U, UINT32_MAX, 20U);
  fall_asleep(joins, THREAD_WAIT_END, first->thread_id, UINT32_MAX, 20U);
  make_current(first, 23U);
  g_rung = 0U;
  thread_notify(waits);
  assert(waits->notice && waits->state == THREAD_STATE_READY &&
         waits->wait_kind == THREAD_WAIT_NONE && waits->wait_interrupted);
  assert(thread_wake(program, THREAD_WAIT_WORD, 0x1000U, UINT32_MAX, 1U) == 0U);
  /* The kernel does something for this one that has to be completed */
  thread_notify(joins);
  assert(joins->notice && joins->state == THREAD_STATE_BLOCKED &&
         joins->wait_kind == THREAD_WAIT_END);
  assert(g_rung == 0U); /* both are on this CPU */

  /* Between its look at the word and its sleep */
  waits->wait_asleep = false;
  waits->notice = false;
  make_current(waits, 25U);
  thread_wait_begin(THREAD_WAIT_WORD, 0x1000U, UINT32_MAX);
  thread_notify(waits);
  assert(thread_wait_finish(THREAD_WAIT_FOREVER) == K_ERR_INTERRUPTED);
  /* It has not looked at the notice yet, so no wait lasts. It was not woken by anybody. */
  thread_wait_begin(THREAD_WAIT_WORD, 0x1000U, UINT32_MAX);
  assert(thread_wait_finish(THREAD_WAIT_FOREVER) == K_ERR_INTERRUPTED);
  thread_wait_begin(THREAD_WAIT_WORD, 0x1000U, UINT32_MAX);
  assert(!thread_wait_cancel());
  /* Who was woken before counts as woken */
  thread_wait_begin(THREAD_WAIT_WORD, 0x1000U, UINT32_MAX);
  assert(thread_wake(program, THREAD_WAIT_WORD, 0x1000U, UINT32_MAX, 1U) == 1U);
  assert(thread_wait_finish(THREAD_WAIT_FOREVER) == K_OK);
  waits->notice = false;

  /* On another CPU: it sleeps there, and then it computes */
  bh_thread_t *away = waits_away(program, 2U, 0x3000U);
  thread_notify(away);
  assert(away->wait_kind == THREAD_WAIT_NONE && away->wait_interrupted);
  tick(2U);
  assert(away->state != THREAD_STATE_BLOCKED && away->owner_cpu == 2U);
  g_cpu = 0U;
  g_rung = 0U;
  thread_notify(away);
  assert(g_rung == 1U << 2U);
  assert(thread_wake(program, THREAD_WAIT_END, first->thread_id, UINT32_MAX, 1U) == 1U);
}

/* A notice reaches a thread in each state of a move, on the CPU where it then is */
static void test_notice_while_moving(void) {
  for (uint32_t steps = 0; steps < 24U; ++steps) {
    reset();
    memset(&g_table, 0, sizeof(g_table));
    bh_process_t *program = process_create("moves");
    bh_thread_t *first = thread_of(program);
    bh_thread_t *away = waits_away(program, 1U, 0x3000U);
    const uint64_t id = away->thread_id;
    make_current(first, 23U);
    assert(sched_set_affinity(id, 1U << 2U) == 0);
    for (uint32_t i = 0; i < steps; ++i) tick(i % CPUS);
    g_cpu = 0U;
    thread_notify(away);
    assert(away->notice && away->wait_kind == THREAD_WAIT_NONE && away->wait_interrupted);
    for (uint32_t i = 0; i < 40U; ++i) tick(i % CPUS);
    assert(away->state != THREAD_STATE_BLOCKED);
  }
}

/* The CPU stops with the thread asleep on it. Nobody waits for that CPU, and the thread is
 * awake when it goes on. */
static void test_notice_to_a_stopped_cpu(void) {
  for (uint32_t noticed = 0; noticed < 2U; ++noticed) {
    reset();
    memset(&g_table, 0, sizeof(g_table));
    bh_process_t *program = process_create("stopped");
    bh_thread_t *first = thread_of(program);
    bh_thread_t *away = waits_away(program, 1U, 0x3000U);
    make_current(first, 23U);
    if (noticed != 0U) run_without(1U, NOTICE_ROUNDS);
    g_cpu = 0U;
    assert(sched_cpu_is_silent(1U) == (noticed != 0U));
    thread_notify(away);
    assert(away->state == THREAD_STATE_BLOCKED && away->wait_interrupted);
    run_without(1U, noticed != 0U ? 10U : NOTICE_ROUNDS);
    tick(1U);
    assert(away->state != THREAD_STATE_BLOCKED);
    /* A thread that ended leaves nothing to which a late notice could go */
    g_cpu = 0U;
    const uint64_t id = away->thread_id;
    assert(sched_terminate_tid(id) == K_OK);
    run_all(20U);
    g_cpu = 0U;
    assert(!sched_thread_exists(id));
    assert(sched_wake_from_wait(id, away->wait_number) == -1);
  }
}

static void test_waits_for_a_shared_word(void) {
  reset();
  memset(&g_table, 0, sizeof(g_table));
  bh_process_t *programs[2] = {process_create("one"), process_create("two")};
  bh_thread_t *first = thread_of(programs[0]);
  bh_thread_t *waiting[3];
  int tables[2];
  for (uint32_t i = 0; i < 3U; ++i) {
    waiting[i] = thread_of(programs[i % 2U]);
    make_current(waiting[i], 20U);
    thread_wait_begin_shared(0x80001000U, &tables[i / 2U], 7U + i % 2U);
    waiting[i]->wait_asleep = true;
    sched_block();
  }
  make_current(first, 23U);
  /* Neither the same number as an address, nor another word */
  assert(thread_wake(programs[0], THREAD_WAIT_WORD, 0x80001000U, UINT32_MAX, 9U) == 0U);
  assert(thread_wake(NULL, THREAD_WAIT_SHARED_WORD, 0x80001004U, UINT32_MAX, 9U) == 0U);
  assert(thread_wake(NULL, THREAD_WAIT_SHARED_WORD, 0x80001000U, UINT32_MAX, 1U) == 1U);
  assert(waiting[0]->state == THREAD_STATE_READY && waiting[1]->state == THREAD_STATE_BLOCKED);

  /* A capability that ends takes only the waits through itself along */
  assert(thread_waits_through(&tables[0], 8U) && !thread_waits_through(&tables[0], 7U));
  thread_wait_end_through(&tables[1], 8U);
  thread_wait_end_through(&tables[0], 9U);
  assert(waiting[1]->state == THREAD_STATE_BLOCKED && waiting[2]->state == THREAD_STATE_BLOCKED);
  thread_wait_end_through(&tables[0], 8U);
  assert(waiting[1]->state == THREAD_STATE_READY && waiting[2]->state == THREAD_STATE_BLOCKED);
  assert(!thread_waits_through(&tables[0], 8U) && thread_waits_through(&tables[1], 7U));

  /* Nor does a thread that ended count any more */
  assert(sched_terminate_tid(waiting[2]->thread_id) == K_OK);
  run_all(10U);
  g_cpu = 0U;
  assert(!thread_waits_through(&tables[1], 7U));
  assert(thread_wake(NULL, THREAD_WAIT_SHARED_WORD, 0x80001000U, UINT32_MAX, 9U) == 0U);
}

/* From one word to another, as many as asked for, and without waking anyone */
static void test_waits_move_to_another_word(void) {
  reset();
  memset(&g_table, 0, sizeof(g_table));
  bh_process_t *program = process_create("moves");
  bh_process_t *other = process_create("other");
  bh_thread_t *first = thread_of(program);
  bh_thread_t *waiting[5];
  for (uint32_t i = 0; i < 5U; ++i) waiting[i] = thread_of(i < 4U ? program : other);
  fall_asleep(waiting[4], THREAD_WAIT_WORD, 0x1000U, UINT32_MAX, 20U);
  fall_asleep(waiting[3], THREAD_WAIT_END, 0x1000U, UINT32_MAX, 20U);
  for (uint32_t i = 0; i < 3U; ++i) {
    fall_asleep(waiting[i], THREAD_WAIT_WORD, 0x1000U, UINT32_MAX, 20U);
  }
  make_current(first, 23U);
  assert(thread_wait_move(program, 0x1000U, 0x2000U, 0U) == 0U);
  assert(thread_wait_move(program, 0x1004U, 0x2000U, 9U) == 0U);
  assert(thread_wait_move(program, 0x1000U, 0x2000U, 2U) == 2U);
  assert(thread_wait_move(program, 0x1000U, 0x2000U, 9U) == 1U);
  for (uint32_t i = 0; i < 5U; ++i) assert(waiting[i]->state == THREAD_STATE_BLOCKED);
  assert(thread_wake(program, THREAD_WAIT_WORD, 0x1000U, UINT32_MAX, 9U) == 0U);
  assert(thread_wake(program, THREAD_WAIT_WORD, 0x2000U, UINT32_MAX, 9U) == 3U);
  assert(waiting[3]->wait_key == 0x1000U && waiting[4]->wait_key == 0x1000U);
  assert(thread_wake(program, THREAD_WAIT_END, 0x1000U, UINT32_MAX, 9U) == 1U);
  assert(thread_wake(other, THREAD_WAIT_WORD, 0x1000U, UINT32_MAX, 9U) == 1U);
}

/* Never too few: the tick that is running now is not a whole one */
static void test_ticks_for_a_time(void) {
  reset();
  sched_local_rq()->tick_hz = 250U;
  assert(sched_ticks_for_ns(0U) == 1U);
  assert(sched_ticks_for_ns(1U) == 2U);
  assert(sched_ticks_for_ns(4000000U) == 2U);
  assert(sched_ticks_for_ns(4000001U) == 3U);
  assert(sched_ticks_for_ns(UINT64_MAX) == UINT64_MAX / 4000000U + 2U);
  sched_local_rq()->tick_hz = 0U;
  assert(sched_ticks_for_ns(UINT64_MAX) == 1U);
}

/* The register of each CPU. A program may change it, as on ARM64. */
static uintptr_t g_thread_pointer[CPUS];
bool arch_thread_pointer_load(uintptr_t value) {
  if (value == UINTPTR_MAX) return false;
  g_thread_pointer[g_cpu] = value;
  return true;
}
uintptr_t arch_thread_pointer_save(uintptr_t loaded) {
  (void)loaded;
  return g_thread_pointer[g_cpu];
}

static void test_thread_pointers(void) {
  reset();
  memset(g_thread_pointer, 0, sizeof(g_thread_pointer));
  bh_process_t *program = process_create("pointers");
  bh_thread_t *a = thread_of(program);
  bh_thread_t *b = thread_of(program);
  bh_thread_t *none = thread_of(program);
  make_current(a, 20U);
  assert(sched_set_thread_pointer(0xA0U) == K_OK && g_thread_pointer[0] == 0xA0U);
  assert(sched_set_thread_pointer(UINTPTR_MAX) == K_ERR_UNSUPPORTED && a->thread_pointer == 0xA0U);
  make_current(b, 21U);
  assert(g_thread_pointer[0] == 0U);
  g_thread_pointer[0] = 0xB0U; /* without the kernel */
  make_current(none, 22U);
  assert(g_thread_pointer[0] == 0U);
  make_current(a, 23U);
  assert(g_thread_pointer[0] == 0xA0U);
  make_current(b, 24U);
  assert(g_thread_pointer[0] == 0xB0U);

  /* For a thread that has not run yet: the caller keeps its own */
  assert(sched_thread_pointer() == 0xB0U);
  assert(sched_give_thread_pointer(none, UINTPTR_MAX) == K_ERR_UNSUPPORTED);
  assert(none->thread_pointer == 0U && g_thread_pointer[0] == 0xB0U);
  assert(sched_give_thread_pointer(none, 0xC0U) == K_OK && g_thread_pointer[0] == 0xB0U);
  make_current(none, 25U);
  assert(g_thread_pointer[0] == 0xC0U);
}

static void test_threads_are_limited(void) {
  reset();
  memset(&g_table, 0, sizeof(g_table));
  bh_process_t *root = process_create("root");
  bh_process_t *program = NULL;
  assert(root->account->object_limit[MEM_ACCOUNT_THREADS] == MEM_ACCOUNT_NO_LIMIT);
  assert(process_create_for("child", root->account, &program) == K_OK);
  assert(program->account->object_limit[MEM_ACCOUNT_THREADS] == SCHED_MAX_THREADS / 4U);
  program->account->object_limit[MEM_ACCOUNT_THREADS] = 2U;
  (void)thread_of(program);
  bh_thread_t *second = thread_of(program);
  assert(!thread_create(program, entry) && threads_of(program) == 2U);
  assert(sched_terminate_tid(second->thread_id) == K_OK);
  run_all(5U);
  assert(threads_of(program) == 1U);

  /* No memory for its stack */
  const size_t limit = program->account->limit;
  program->account->limit = program->account->used;
  assert(!thread_create(program, entry) && threads_of(program) == 1U);
  program->account->limit = limit;
  (void)thread_of(program);

  /* No free thread: root has no limit */
  root->account->limit = (size_t)-1;
  while (thread_create(root, entry)) {}
  const uint32_t threads = threads_of(root);
  assert(threads > SCHED_MAX_THREADS / 2U);
  assert(!thread_create(root, entry) && threads_of(root) == threads);
}

static void test_affinity_waits_for_a_silent_cpu(void) {
  reset();
  bh_thread_t *t = ready_thread();
  assert(sched_set_affinity(t->thread_id, 1U << 1U) == 0);
  run_without(1U, NOTICE_ROUNDS);
  assert(t->owner_cpu == 0U && rq_of(0U)->current_thread != t);
  run_all(50U);
  assert_settled_on(t, 1U);
}

static void test_terminate_a_thread_that_was_taken_back(void) {
  for (uint32_t passes = 0; passes < 12U; ++passes) {
    reset();
    bh_thread_t *t = ready_thread();
    uint64_t tid = t->thread_id;
    assert(sched_migrate_tid(tid, 1U) == K_ERR_IN_PROGRESS);
    for (uint32_t i = 0; i < passes; ++i) {
      tick(i % CPUS);
    }
    g_cpu = 0U;
    assert(sched_terminate_tid(tid) == K_OK);
    run_without(1U, NOTICE_ROUNDS);
    run_all(50U);
    assert(!sched_thread_exists(tid) && entities_of(tid) == 0U);
    assert(commands_in_use(0U) == 0U);
  }
}

/* The home of a program stops while the program computes elsewhere. */
static void test_program_without_a_home(void) {
  reset();
  bh_thread_t *t = program_thread();
  t->kernel_work = false;
  assert(sched_place_thread(t, 1U << 1U, 0U) == K_OK);
  run_all(10U);
  assert_settled_on(t, 1U);
  run_without(0U, NOTICE_ROUNDS);
  g_cpu = 1U;
  assert(sched_current_thread() == t);
  assert(sched_begin_kernel_work() == K_ERR_DEV_OFFLINE);
  sched_end_kernel_work();
  assert_settled_on(t, 1U);
}

/* The kernel visits a CPU for a program, and that CPU stops before it arrives. */
static void test_visit_to_a_silent_cpu_fails(void) {
  for (uint32_t passes = 0; passes < 6U; ++passes) {
    reset();
    bh_thread_t *t = program_thread();
    run_all(2U);
    g_cpu = 0U;
    t->visiting = true;
    t->kernel_cpu = 1U;
    assert(sched_migrate_tid(t->thread_id, 1U) == K_ERR_IN_PROGRESS);
    for (uint32_t i = 0; i < passes; ++i) {
      tick(i % CPUS);
    }
    run_without(1U, NOTICE_ROUNDS);
    if (t->owner_cpu == 0U) {
      assert(t->kernel_cpu == 0U);
      assert_taken_back(t, 0U);
      g_cpu = 0U;
      assert(sched_current_thread() == t);
      assert(sched_visit_cpu(1U) == K_ERR_DEV_OFFLINE && t->kernel_cpu == 0U);
    }
  }
}

/* On its way home it is never taken back, because only its home may finish the work. */
static void test_way_home_waits(void) {
  reset();
  bh_thread_t *t = program_thread();
  run_all(2U);
  begin_visit(t, 1U);
  g_cpu = 1U;
  t->kernel_cpu = 0U;
  assert(sched_migrate_tid(t->thread_id, 0U) == K_ERR_IN_PROGRESS);
  tick(0U);
  run_without(0U, NOTICE_ROUNDS);
  assert(t->kernel_cpu == 0U && rq_of(1U)->current_thread != t);
  run_all(50U);
  assert_settled_on(t, 0U);
}

/* A system call that uses nothing of the home CPU runs where the program is. */
static void test_kernel_work_away_from_home(void) {
  reset();
  bh_thread_t *t = program_thread();
  t->kernel_work = false;
  assert(sched_place_thread(t, 1U << 1U, 0U) == K_OK);
  run_all(10U);
  assert_settled_on(t, 1U);
  g_cpu = 1U;
  assert(sched_current_thread() == t && !sched_kernel_work_is_away());
  sched_begin_kernel_work_here();
  assert(sched_kernel_work_is_away());

  /* It stays until the call is complete, and then follows a changed placement. */
  assert(sched_migrate_tid(t->thread_id, 0U) != K_ERR_IN_PROGRESS);
  assert(sched_place_thread(t, 1U << 2U, 0U) == K_OK);
  run_all(10U);
  assert_settled_on(t, 1U);
  g_cpu = 1U;
  t->kernel_work = false;
  assert(sched_place_thread(t, 1U << 2U, 0U) == K_OK);
  run_all(10U);
  assert_settled_on(t, 2U);

  /* It may go home in the middle, and does not need its home otherwise. */
  g_cpu = 2U;
  sched_begin_kernel_work_here();
  t->kernel_cpu = t->home_core_id;
  assert(sched_migrate_tid(t->thread_id, 0U) == K_ERR_IN_PROGRESS);
  run_all(10U);
  assert_settled_on(t, 0U);
  g_cpu = 0U;
  assert(sched_current_thread() == t && !sched_kernel_work_is_away());
}

/* Terminated while it sleeps in such a system call. */
static void test_terminate_kernel_work_away_from_home(void) {
  reset();
  bh_thread_t *t = program_thread();
  uint64_t tid = t->thread_id;
  t->kernel_work = false;
  assert(sched_place_thread(t, 1U << 1U, 0U) == K_OK);
  run_all(10U);
  g_cpu = 1U;
  assert(sched_current_thread() == t);
  sched_begin_kernel_work_here();
  g_cpu = 0U;
  assert(sched_terminate_tid(tid) == K_OK);
  run_all(20U);
  assert(!sched_thread_exists(tid) && entities_of(tid) == 0U);
}

#define MS BH_KTIME_NS_PER_MS

static void timer_interrupt(void) {
  sched_note_irq_origin(rq_of(g_cpu)->current_thread == rq_of(g_cpu)->idle_thread);
  sched_on_timer_tick();
}

/* CPU 1 is idle and took one tick since then. */
static sched_rq_t *idle_cpu(void) {
  reset();
  g_cpu = 1U;
  g_async_request = NULL;
  g_messages_left = false;
  sched_rq_t *rq = rq_of(1U);
  assert(rq->current_thread == rq->idle_thread);
  sched_tick_prepare_idle();
  assert(!rq->tick_stopped); /* it may have work again at once */
  g_now += MS;
  timer_interrupt();
  return rq;
}

static bh_thread_t *sleeping_thread(uint64_t ticks) {
  bh_thread_t *t = thread_create_detached(NULL, entry);
  assert(t && sched_enqueue(t, g_cpu) == 0);
  sched_reschedule();
  assert(sched_current_thread() == t);
  sched_sleep(ticks);
  assert(sched_current_thread() == rq_of(g_cpu)->idle_thread);
  return t;
}

static void test_idle_cpu_stops_its_tick(void) {
  sched_rq_t *rq = idle_cpu();
  sched_tick_prepare_idle();
  assert(rq->tick_stopped && g_timer_ns[1] == 1000U * MS); /* the longest sleep */

  /* A thread that runs brings the tick back, and its sleep is what the timer waits for */
  uint64_t start = rq->total_ticks;
  bh_thread_t *t = sleeping_thread(50U);
  assert(!rq->tick_stopped && g_timer_ns[1] == 0U);
  sched_tick_prepare_idle();
  assert(!rq->tick_stopped); /* no tick yet since the thread ran */
  g_now += MS;
  timer_interrupt();
  sched_tick_prepare_idle();
  assert(rq->tick_stopped && rq->total_ticks == start + 1U && g_timer_ns[1] == 49U * MS);

  /* Another CPU rings without work for this one: the ticks go on, the timer stays */
  uint32_t programmed = g_timer_programmed;
  g_now += 20U * MS + MS / 2U;
  sched_note_irq_origin(true);
  assert(sched_get_ticks() == start + 21U);
  sched_handle_ipi(HAL_IPI_RESCHEDULE);
  sched_tick_prepare_idle();
  assert(rq->tick_stopped && g_timer_programmed == programmed);

  /* The half tick is not lost, and the timer interrupt is no tick on top */
  g_now += 28U * MS + MS / 2U;
  timer_interrupt();
  assert(rq->total_ticks == start + 50U && !rq->tick_stopped && g_timer_ns[1] == 0U);
  assert(sched_current_thread() == t);
  g_now += MS;
  timer_interrupt();
  assert(rq->total_ticks == start + 51U && !rq->idle_for_a_tick);
}

/* The timer and the clock are never exactly alike */
static void test_timer_and_clock_differ(void) {
  sched_rq_t *rq = idle_cpu();
  bh_thread_t *t = sleeping_thread(50U);
  uint64_t start = rq->total_ticks;
  g_now += MS;
  timer_interrupt();
  sched_tick_prepare_idle();
  g_now += 49U * MS - 1000U; /* the timer was early */
  timer_interrupt();
  assert(rq->total_ticks == start + 49U && t->state == THREAD_STATE_SLEEPING);
  g_now += MS;
  timer_interrupt();
  assert(rq->total_ticks == start + 50U && sched_current_thread() == t);

  /* Ticks that were lost long ago do not come back at once */
  rq = idle_cpu();
  start = rq->total_ticks;
  g_now += 100U * MS;
  timer_interrupt();
  sched_tick_prepare_idle();
  assert(rq->tick_stopped && rq->total_ticks == start + 1U);
}

static void test_deadlines_end_the_idle_sleep(void) {
  /* A wait with a deadline */
  sched_rq_t *rq = idle_cpu();
  bh_thread_t *t = thread_create_detached(NULL, entry);
  assert(t && sched_enqueue(t, 1U) == 0);
  sched_reschedule();
  t->ipc_deadline_ticks = rq->total_ticks + 30U;
  sched_block();
  g_now += MS;
  timer_interrupt();
  sched_tick_prepare_idle();
  assert(rq->tick_stopped && g_timer_ns[1] == 29U * MS);

  /* Requests with a deadline are served by CPU 0 for all */
  ipc_async_request_t request = {.deadline_ticks = 0U};
  for (uint32_t cpu = 0; cpu < 2U; ++cpu) {
    (void)idle_cpu();
    g_cpu = cpu;
    timer_interrupt();
    rq = rq_of(cpu);
    rq->tick_time = g_now;
    request.deadline_ticks = rq->total_ticks + 7U;
    g_async_request = &request;
    sched_tick_prepare_idle();
    assert(rq->tick_stopped && g_timer_ns[cpu] == (cpu == 0U ? 7U : 1000U) * MS);
  }
  g_async_request = NULL;
}

/* Work that only a tick would look at */
static void test_work_keeps_the_tick(void) {
  sched_rq_t *rq = idle_cpu();
  sched_tick_prepare_idle();
  assert(rq->tick_stopped);
  g_messages_left = true;
  sched_tick_prepare_idle();
  assert(!rq->tick_stopped && g_timer_ns[1] == 0U);
  g_messages_left = false;

  bool *const flags[] = {&rq->idle_irq_pending, &rq->ready_added, &rq->move_needs_switch};
  for (size_t i = 0; i < sizeof(flags) / sizeof(flags[0]); ++i) {
    *flags[i] = true;
    sched_tick_prepare_idle();
    assert(!rq->tick_stopped);
    *flags[i] = false;
  }
  uint32_t *const counts[] = {&rq->deferred_ticks, &rq->throttled, &rq->runnable_count};
  for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); ++i) {
    *counts[i] = 1U;
    sched_tick_prepare_idle();
    assert(!rq->tick_stopped);
    *counts[i] = 0U;
  }
  list_head_t retired; /* an ended thread that its home CPU has not taken back */
  list_init(&retired);
  list_add(&retired, &rq->retired_list);
  sched_tick_prepare_idle();
  assert(!rq->tick_stopped);
  list_del(&retired);
  sched_remote_cmd_t *cmd = sched_allocate_outbound_cmd(); /* an answer is awaited */
  assert(cmd);
  sched_tick_prepare_idle();
  assert(!rq->tick_stopped);
  sched_remote_cmd_release(cmd);
  sched_tick_prepare_idle();
  assert(rq->tick_stopped);

  /* Without a tick here nothing would end the sleep */
  rq = idle_cpu();
  rq->tick_running = false;
  sched_tick_prepare_idle();
  assert(!rq->tick_stopped);
}

/* The timer fires while the idle thread is still inside an interrupt */
static void timer_ends_the_sleep_again(void) {
  sched_rq_t *rq = rq_of(1U);
  assert(sched_current_thread() != rq->idle_thread);
  sched_sleep(1000000U);
}
static void timer_in_idle_interrupt(void) {
  sched_rq_t *rq = rq_of(1U);
  uint64_t before = rq->total_ticks;
  g_now += 3U * MS;
  rq->tick_stopped = true;
  sched_note_irq_origin(true);
  sched_on_timer_tick();
  assert(rq->deferred_ticks == 1U && rq->total_ticks == before + 3U && !rq->tick_stopped);
}

static void test_timer_during_an_idle_interrupt(void) {
  sched_rq_t *rq = idle_cpu();
  bh_thread_t *t = thread_create_detached(NULL, entry);
  assert(t && sched_enqueue(t, 1U) == 0);
  uint64_t start = rq->total_ticks;
  rq->tick_time = g_now;
  rq->idle_in_irq = true;
  timer_in_idle_interrupt();
  rq->idle_in_irq = false;
  g_after_switch = timer_ends_the_sleep_again;
  sched_note_irq_origin(true);
  sched_handle_ipi(HAL_IPI_RESCHEDULE);
  assert(rq->total_ticks == start + 3U && rq->deferred_ticks == 0U && !rq->tick_counted);
}

/* All CPUs take their timer interrupts when they are due. */
static void run_with_timers(uint32_t ms) {
  static bh_ktime_t due[CPUS];
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
    due[cpu] = g_now + MS;
  }
  for (uint32_t i = 0; i < ms; ++i) {
    g_now += MS;
    for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
      g_cpu = cpu;
      bool rung = (g_rung & (1U << cpu)) != 0U;
      g_rung &= ~(1U << cpu);
      bool was_stopped = rq_of(cpu)->tick_stopped;
      if (rung) {
        ring(cpu);
      }
      if (was_stopped && !rq_of(cpu)->tick_stopped) {
        due[cpu] = g_now + MS;
      }
      if (g_now >= due[cpu]) {
        timer_interrupt();
        due[cpu] = g_now + MS;
      }
      if (rq_of(cpu)->current_thread == rq_of(cpu)->idle_thread) {
        uint32_t programmed = g_timer_programmed;
        sched_tick_prepare_idle();
        if (programmed != g_timer_programmed) {
          due[cpu] = g_now + (rq_of(cpu)->tick_stopped ? g_timer_ns[cpu] : MS);
        }
      }
      for (uint32_t other = 0; other < CPUS; ++other) {
        assert(!sched_cpu_is_silent(other));
      }
    }
  }
}

static void test_idle_cpus_still_work_together(void) {
  /* Nobody calls a sleeping CPU silent */
  idle_cpu();
  uint32_t programmed = g_timer_programmed;
  run_with_timers(20000U);
  assert(g_timer_programmed - programmed <= CPUS * 2U * 21U);
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
    assert(rq_of(cpu)->tick_stopped && rq_of(cpu)->total_ticks >= 19000U);
  }

  /* CPU 0 sleeps. A busy CPU gives threads away without it. */
  g_cpu = 1U;
  bh_thread_t *threads[6];
  for (size_t i = 0; i < 6U; ++i) {
    threads[i] = ready_thread();
  }
  assert(rq_of(0U)->tick_stopped);
  ring(1U);
  assert(!rq_of(1U)->tick_stopped);
  run_with_timers(300U);
  uint32_t per_cpu[CPUS] = {0};
  for (size_t i = 0; i < 6U; ++i) {
    per_cpu[threads[i]->owner_cpu]++;
  }
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
    assert(per_cpu[cpu] >= 1U);
  }
}

/* A CPU that idles takes a thread from one that has two, but not the only one that waits for
 * a CPU that is no better off */
static void test_waiting_threads_go_where_less_is(void) {
  reset();
  bh_thread_t *a = ready_thread();
  bh_thread_t *b = ready_thread();
  run_all(2U * SCHED_SHARE_LOAD_TICKS + 5U);
  assert(a->owner_cpu != b->owner_cpu && a->context_switch_count + b->context_switch_count >= 2U);

  reset();
  bh_thread_t *threads[CPUS + 1U];
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
    g_cpu = cpu;
    threads[cpu] = ready_thread();
    sched_reschedule();
  }
  g_cpu = 0U;
  threads[CPUS] = ready_thread();
  run_all(100U);
  for (uint32_t i = 0; i <= CPUS; ++i) {
    assert(threads[i]->owner_cpu == (i < CPUS ? i : 0U)); /* a move would gain nothing */
    assert(threads[i]->context_switch_count > 0U);
  }

  /* Only one that may run there */
  reset();
  a = ready_thread();
  b = ready_thread();
  assert(sched_set_affinity(a->thread_id, 1U) == 0);
  assert(sched_set_affinity(b->thread_id, (1U << 0U) | (1U << 2U)) == 0);
  run_all(2U * SCHED_SHARE_LOAD_TICKS + 5U);
  assert(a->owner_cpu == 0U && b->owner_cpu == 2U);
}

/* What user_thread_release() does with the thread that a program starts */
static bh_thread_t *new_program_thread(uint32_t affinity) {
  bh_thread_t *t = thread_create_detached(NULL, entry);
  assert(t);
  t->first_user_entry_valid = 1U;
  t->kernel_work = true;
  t->affinity_mask = affinity;
  memset(t->cpu_context, 0x5A, 16);
  assert(sched_enqueue(t, g_cpu) == 0);
  sched_spread_new_thread(t);
  return t;
}

static void test_new_threads_start_where_less_is(void) {
  const uint32_t all = (1U << CPUS) - 1U;
  reset();
  (void)ready_thread();
  sched_reschedule(); /* the creator runs on CPU 0 */
  bh_thread_t *threads[CPUS];
  /* All at once: no CPU says yet that it has one more */
  for (uint32_t i = 0; i < CPUS; ++i) threads[i] = new_program_thread(all);
  uint32_t used = 0U;
  for (uint32_t i = 0; i < CPUS; ++i) {
    used |= 1U << (i + 1U < CPUS ? threads[i]->migration_target_cpu : 0U);
    assert((threads[i]->migration_state == SCHED_MIG_NONE) == (i + 1U == CPUS));
    assert(threads[i]->kernel_work == (i + 1U == CPUS)); /* the last one stays */
    assert(threads[i]->context_switch_count == 0U);
  }
  assert(used == all);
  run_all(6U);
  for (uint32_t i = 0; i + 1U < CPUS; ++i) {
    assert_settled_on(threads[i], threads[i]->owner_cpu);
    assert(threads[i]->owner_cpu != 0U && rq_of(threads[i]->owner_cpu)->current_thread == threads[i]);
  }

  /* One that must not run here goes, also to a CPU that has more to do */
  g_cpu = 0U;
  bh_thread_t *t = new_program_thread(1U << 1U);
  run_all(6U);
  assert_settled_on(t, 1U);

  /* It starts here if it cannot go */
  reset();
  (void)ready_thread();
  sched_reschedule();
  sched_rq_t *rq = rq_of(0U);
  uint32_t saved[SCHED_CMD_BITMAP_WORDS];
  memcpy(saved, rq->outbound_alloc_bitmap, sizeof(saved));
  memset(rq->outbound_alloc_bitmap, 0xFF, sizeof(saved));
  t = new_program_thread(all);
  memcpy(rq->outbound_alloc_bitmap, saved, sizeof(saved));
  assert(t->kernel_work && t->migration_state == SCHED_MIG_NONE && t->owner_cpu == 0U);
}

/* One thread of the program: it starts after `way`, runs for `ns` and ends */
static void lives_for(bh_process_t *program, uint64_t way, uint64_t ns, bool sent) {
  bh_thread_t *t = sched_current_thread();
  bh_process_t *own = t->process;
  t->process = program;
  t->first_run.released = g_now;
  t->first_run.sent = sent;
  g_now += way;
  sched_note_thread_start();
  g_now += ns;
  if (sent) { /* the way home to end does not count */
    t->first_run.left = g_now;
    g_now += 50U * BH_KTIME_NS_PER_MS;
  }
  sched_note_thread_end();
  memset(&t->first_run, 0, sizeof(t->first_run));
  t->process = own;
}

static bool leaves(bh_process_t *program) {
  bh_thread_t *t = thread_create_detached(program, entry);
  assert(t);
  t->first_user_entry_valid = 1U;
  t->kernel_work = true;
  t->affinity_mask = (1U << CPUS) - 1U;
  memset(t->cpu_context, 0x5A, 16);
  assert(sched_enqueue(t, g_cpu) == 0);
  sched_spread_new_thread(t);
  const bool gone = t->migration_state != SCHED_MIG_NONE;
  assert(gone == t->first_run.sent && gone == !t->kernel_work);
  return gone;
}

static bh_process_t *program_on_cpu_0(void) {
  reset();
  (void)ready_thread();
  sched_reschedule();
  bh_process_t *program = process_create("lives");
  assert(program && program->thread_run_ns == 0U && program->thread_send_ns == 0U);
  return program;
}

static void test_short_threads_stay(void) {
  const uint64_t us = 1000U;
  /* Nothing is known: it goes */
  assert(leaves(program_on_cpu_0()));

  /* They end long before one could start elsewhere */
  bh_process_t *program = program_on_cpu_0();
  lives_for(program, 300U * us, 10U * us, true);
  assert(program->thread_run_ns == 10U * us && program->thread_send_ns == 300U * us);
  assert(!leaves(program));
  /* That one still waits here, so the next has a reason to go */
  assert(leaves(program));

  /* One long thread is enough to let them go again, and it takes several short ones to forget it */
  program = program_on_cpu_0();
  lives_for(program, 300U * us, 10U * us, true);
  lives_for(program, 5U * us, 5000U * us, false);
  assert(program->thread_run_ns == 5000U * us && program->thread_send_ns == 300U * us);
  assert(leaves(program));
  program = program_on_cpu_0();
  lives_for(program, 300U * us, 5000U * us, true);
  lives_for(program, 5U * us, 10U * us, false);
  assert(leaves(program));
  program = program_on_cpu_0();
  lives_for(program, 300U * us, 5000U * us, true);
  for (uint32_t i = 0; i < 20U; ++i) lives_for(program, 5U * us, 10U * us, false);
  assert(!leaves(program));

  /* A way that took long because the other CPU was busy does not hide what it costs */
  program = program_on_cpu_0();
  lives_for(program, 300U * us, 1000U * us, true);
  lives_for(program, 9000U * us, 1000U * us, true);
  assert(program->thread_send_ns < 310U * us);
  assert(leaves(program));

  /* What one program does says nothing about another */
  program = program_on_cpu_0();
  lives_for(program, 300U * us, 10U * us, true);
  assert(leaves(process_create("another")));

  /* One that must not run here goes in any case */
  program = program_on_cpu_0();
  lives_for(program, 300U * us, 10U * us, true);
  bh_thread_t *t = thread_create_detached(program, entry);
  t->first_user_entry_valid = 1U;
  t->kernel_work = true;
  t->affinity_mask = 1U << 1U;
  assert(sched_enqueue(t, g_cpu) == 0);
  sched_spread_new_thread(t);
  assert(t->migration_state != SCHED_MIG_NONE);
}

/* The thread on `cpu` was woken `times` times by `waker`, and leaves the kernel */
static void woken_often(bh_thread_t *t, uint32_t cpu, uint32_t waker, uint32_t times) {
  g_cpu = cpu;
  assert(sched_current_thread() == t);
  for (uint32_t i = 0; i < times; ++i) {
    t->turns.woken_by = waker + 1U;
    sched_note_wakeup();
  }
  t->kernel_work = true;
  sched_end_kernel_work();
}

static bh_thread_t *thread_away(uint32_t cpu) {
  bh_thread_t *t = program_thread();
  t->kernel_work = false;
  t->affinity_mask = (1U << CPUS) - 1U;
  assert(sched_migrate_tid(t->thread_id, cpu) == K_ERR_IN_PROGRESS);
  run_all(10U);
  assert_settled_on(t, cpu);
  return t;
}

static void test_threads_that_take_turns_join(void) {
  /* To the home CPU, which has nothing to do whenever this one runs */
  reset();
  bh_thread_t *t = thread_away(2U);
  woken_often(t, 2U, 0U, 15U);
  assert(t->migration_state == SCHED_MIG_NONE && t->owner_cpu == 2U);
  woken_often(t, 2U, 0U, 1U);
  run_all(10U);
  assert_settled_on(t, 0U);

  /* A thread that is at home stays, else both would go */
  woken_often(t, 0U, 2U, 100U);
  run_all(10U);
  assert_settled_on(t, 0U);

  /* Neither is at home: only the one on the higher CPU goes */
  reset();
  t = thread_away(1U);
  woken_often(t, 1U, 2U, 100U);
  run_all(10U);
  assert_settled_on(t, 1U);
  reset();
  t = thread_away(2U);
  woken_often(t, 2U, 1U, 16U);
  run_all(10U);
  assert_settled_on(t, 1U);

  /* The one that wakes it goes on with its own work: two CPUs do more than one */
  reset();
  t = thread_away(2U);
  g_cpu = 0U;
  (void)ready_thread();
  run_all(1U);
  woken_often(t, 2U, 0U, 100U);
  run_all(10U);
  assert_settled_on(t, 2U);

  /* Now and then is not in turn, and neither is a wake-up from here or from several CPUs */
  reset();
  t = thread_away(2U);
  for (uint32_t i = 0; i < 40U; ++i) {
    woken_often(t, 2U, 0U, 1U);
    run_all(1U);
  }
  assert_settled_on(t, 2U);
  for (uint32_t i = 0; i < 40U; ++i) {
    woken_often(t, 2U, i % 2U, 1U);
  }
  assert(t->migration_state == SCHED_MIG_NONE);
  for (uint32_t i = 0; i < 40U; ++i) {
    t->turns.woken_by = i % 8U == 7U ? 0U : 1U;
    sched_note_wakeup();
  }
  assert(t->turns.join == 0U);

  /* It may not run there */
  t->affinity_mask = 1U << 2U;
  woken_often(t, 2U, 0U, 16U);
  run_all(10U);
  assert_settled_on(t, 2U);
}

static void test_usage_is_counted(void) {
  reset();
  bh_process_t *program = process_create("counted");
  bh_thread_t *a = thread_create(program, entry);
  bh_thread_t *b = thread_create(program, entry);
  assert(a && b);
  memset(a->cpu_context, 0x5A, 16);
  memset(b->cpu_context, 0x5A, 16);
  sched_reschedule();
  bh_thread_t *runs = sched_current_thread();
  bh_thread_t *other = runs == a ? b : a;
  assert(runs == a || runs == b);
  sched_on_timer_tick();
  assert(runs->usage.ticks == 1U && other->usage.ticks == 0U);
  bh_thread_yield();
  assert(sched_current_thread() == other && runs->usage.preempts == 1U && runs->usage.waits == 0U);
  sched_block();
  assert(other->usage.waits == 1U && other->usage.preempts == 0U);

  bh_thread_t *moving = ready_thread();
  assert(sched_set_affinity(moving->thread_id, 1U << 1U) == 0);
  run_all(10U);
  assert_settled_on(moving, 1U);
  assert(moving->usage.moves == 1U && runs->usage.moves == 0U);

  /* The numbers stay when the threads are gone */
  g_cpu = 0U;
  sched_usage_t before, after;
  other->usage.faults = 3U;
  other->usage.flushes = 4U;
  process_usage(program, &before);
  assert(before.faults == 3U && before.flushes == 4U && before.waits == 1U);
  assert(before.ticks == a->usage.ticks + b->usage.ticks);
  assert(thread_destroy(other) == K_OK);
  process_usage(program, &after);
  assert(memcmp(&before, &after, sizeof(before)) == 0);
}

static void test_most_memory_of_an_account(void) {
  mem_account_t *account = mem_account_create(100U);
  assert(account && account->most == 0U);
  assert(mem_account_charge(account, 60U) == K_OK);
  assert(mem_account_charge(account, 60U) == K_ERR_QUOTA_EXCEEDED && account->most == 60U);
  mem_account_uncharge(account, 50U);
  assert(mem_account_charge(account, 20U) == K_OK && account->most == 60U);
  assert(mem_account_charge(account, 40U) == K_OK && account->most == 70U);
  mem_account_put(account);
}

static bh_thread_t *prepared_thread(uint32_t cpu) {
  g_cpu = cpu;
  bh_thread_t *t = thread_create_detached(NULL, entry);
  assert(t && sched_prepare(t) == K_OK);
  memset(t->cpu_context, 0x5A, 16);
  assert(entities_of(t->thread_id) == 1U);
  return t;
}

/* The CPU that starts it is another one than the CPU that has all that it needs */
static void test_start_of_a_prepared_thread(void) {
  reset();
  bh_thread_t *t = prepared_thread(1U);
  run_all(5U);
  assert(t->state == THREAD_STATE_BLOCKED && t->owner_cpu == 1U);

  g_cpu = 0U;
  uint32_t saved[SCHED_CMD_BITMAP_WORDS];
  sched_rq_t *rq = rq_of(0U);
  memcpy(saved, rq->outbound_alloc_bitmap, sizeof(saved));
  memset(rq->outbound_alloc_bitmap, 0xFF, sizeof(saved));
  assert(sched_start_prepared(t) == K_ERR_NO_RESOURCES);
  memcpy(rq->outbound_alloc_bitmap, saved, sizeof(saved));
  run_without(1U, NOTICE_ROUNDS);
  g_cpu = 0U;
  assert(sched_start_prepared(t) == K_ERR_DEV_OFFLINE && t->state == THREAD_STATE_BLOCKED);
  run_all(5U);

  g_cpu = 0U;
  assert(sched_start_prepared(t) == K_OK);
  run_all(2U);
  assert_settled_on(t, 1U);
  assert(rq_of(1U)->current_thread == t);

  bh_thread_t *here = prepared_thread(0U);
  assert(sched_start_prepared(here) == K_OK && here->state == THREAD_STATE_READY);

  /* One that never starts leaves nothing behind */
  bh_thread_t *never = prepared_thread(2U);
  const uint64_t id = never->thread_id;
  assert(thread_destroy(never) == K_OK && entities_of(id) == 0U);
}

/* All thread slots of a CPU in use, with those that the kernel starts itself: each has an entity */
static void test_every_thread_of_a_cpu_can_run(void) {
  reset();
  bh_process_t *root = process_create("root");
  root->account->limit = (size_t)-1;
  bh_thread_t *last = NULL;
  uint32_t threads = 0U;
  for (bh_thread_t *t = NULL; (t = thread_create_detached(root, entry)) != NULL; ++threads) {
    t->affinity_mask = 1U;
    assert(sched_enqueue(t, 0U) == 0);
    last = t;
  }
  assert(threads == SCHED_MAX_THREADS && entities_of(last->thread_id) == 1U);
  for (uint32_t kind = 0; kind < SCHED_BOOTSTRAP_THREAD_TYPES; ++kind) {
    assert(sched_allocate_entity(0U));
  }
  if (CPUS == 1U) {
    assert(!sched_allocate_entity(0U)); /* and no room is left unused */
  }
}

static void test_one_cpu_has_no_one_to_ask(void) {
  _Static_assert(MAX_SUPPORTED_CORES > 1 ||
                     sizeof(cpu_local_t) < sizeof(((sched_rq_t *)0)->entities) + 2048U,
                 "storage for other CPUs in a kernel without them");
  reset();
  assert(!sched_allocate_outbound_cmd());
  const sched_remote_cmd_t cmd = {.type = SCHED_REMOTE_WAKE};
  assert(sched_remote_submit(0U, &cmd) != K_OK && sched_remote_submit(1U, &cmd) != K_OK);
  const sched_cmd_handle_t handle = {.generation = 1U};
  uint16_t outcome;
  int32_t result;
  sched_log_txn(rq_of(0U), handle, 1U, 0U, SCHED_REMOTE_REAP, SCHED_COMPLETION_ACK, 0);
  assert(!sched_find_txn(rq_of(0U), handle, &outcome, &result));
  assert(sched_remote_respond_cell(0U, 0U, 1U, SCHED_COMPLETION_ACK, 0) != K_OK);

  /* What another CPU could be asked for happens here at once */
  bh_thread_t *t = ready_thread();
  run_all(3U);
  assert_settled_on(t, 0U);
  assert(sched_set_priority(t->thread_id, 7U) == 0 && t->priority == 7U);
  assert(sched_set_affinity(t->thread_id, 1U) == 0);
  assert(sched_migrate_tid(t->thread_id, 1U) != 0 && sched_enqueue(t, 1U) != 0);
  assert_settled_on(t, 0U);
  const uint64_t tid = t->thread_id;
  assert(sched_terminate_tid(tid) == K_OK);
  run_all(5U);
  assert(entities_of(tid) == 0U && !sched_find_thread_by_id(tid));
}

static void test_one_cpu(void) {
  test_one_cpu_has_no_one_to_ask();
  test_most_memory_of_an_account();
  test_process_cleanup_is_retried();
  test_started_processes_are_limited();
  test_copies_of_a_program();
  test_ticks_for_a_time();
  test_threads_are_limited();
}

int main(void) {
  test_every_thread_of_a_cpu_can_run();
  if (CPUS == 1U) {
    test_one_cpu();
    printf("test_sched_one_cpu passed\n");
    return 0;
  }
  test_start_of_a_prepared_thread();
  test_home_is_where_the_program_may_run();
  test_waiting_threads_go_where_less_is();
  test_new_threads_start_where_less_is();
  test_short_threads_stay();
  test_threads_that_take_turns_join();
  test_usage_is_counted();
  test_most_memory_of_an_account();
  test_idle_cpu_stops_its_tick();
  test_timer_and_clock_differ();
  test_deadlines_end_the_idle_sleep();
  test_work_keeps_the_tick();
  test_timer_during_an_idle_interrupt();
  test_idle_cpus_still_work_together();
  test_interrupts_do_not_pile_up_on_idle(false);
  test_interrupts_do_not_pile_up_on_idle(true);
  test_silence_is_noticed_and_ends();
  test_target_stops_during_move();
  test_home_stops_during_move();
  test_process_cleanup_is_retried();
  test_started_processes_are_limited();
  test_copies_of_a_program();
  test_all_threads_end_with_the_program();
  test_program_outlives_its_first_thread();
  test_ended_threads_go_without_a_tick();
  test_repeated_wake_is_harmless();
  test_idle_cpu_stays_in_the_space_for_a_moment();
  test_idle_cpu_leaves_with_the_last_thread();
  test_waits_of_a_program();
  test_waits_for_sources();
  test_waits_on_other_cpus();
  test_wait_that_is_given_up();
  test_notice();
  test_notice_while_moving();
  test_notice_to_a_stopped_cpu();
  test_waits_for_a_shared_word();
  test_waits_move_to_another_word();
  test_ticks_for_a_time();
  test_thread_pointers();
  test_threads_are_limited();
  test_affinity_waits_for_a_silent_cpu();
  test_terminate_a_thread_that_was_taken_back();
  test_program_without_a_home();
  test_visit_to_a_silent_cpu_fails();
  test_way_home_waits();
  test_kernel_work_away_from_home();
  test_terminate_kernel_work_away_from_home();
  test_moves_between_all_cpus();
  test_moves_do_not_wait_for_ticks();
  test_interrupts_without_work_keep_the_turn();
  test_work_of_an_interrupt();
  test_refused_move();
  test_command_pool_runs_dry();
  test_slow_target();
  test_terminate_during_move();
  test_program_in_kernel_stays_home();
  test_program_leaves_and_returns();
  test_placement_during_trap_is_kept();
  test_program_trap_cancels_move();
  test_program_visits_a_cpu();
  test_visit_is_completed_before_the_end();
  test_priority_change_during_move();
  test_placement_needs_a_cpu_for_the_priority();
  test_balancing(0U);
  test_balancing(2U);
  test_priority_and_wake_follow_the_owner();
  printf("test_sched_migration passed\n");
  return 0;
}
