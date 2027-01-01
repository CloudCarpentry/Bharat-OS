/* The real scheduler sources on one host thread, which plays CPUS CPUs in turn: context
 * switches return at once, and commands travel through the real rings and completion cells.
 * Included by one source file of a test. */
#ifndef SCHED_HOST_CPUS_H
#define SCHED_HOST_CPUS_H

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

#ifndef CPUS
#define CPUS (MAX_SUPPORTED_CORES > 1 ? 3U : 1U)
#endif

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
bool hal_timer_ns_to_ticks_ceil(uint64_t ns, uint64_t hz, uint64_t *out) { (void)hz; *out = ns; return true; }
static hal_timer_caps_t g_timer_caps = {.rate = HAL_TIMER_RATE_STATED};
const hal_timer_caps_t *hal_timer_get_capabilities(void) { return &g_timer_caps; }
void hal_cpu_wait_for_interrupt(void) { hal_cpu_halt(); }
static uint64_t g_timer_ns[MAX_CPUS]; /* the one-shot time of each CPU's timer, or 0 for the tick */
static uint32_t g_timer_programmed;
static uint64_t g_tick_at[MAX_CPUS]; /* for run_with_timer(). 0: one tick after the last */
static uint64_t g_timer_due[MAX_CPUS];
void hal_timer_set_next_tick(uint64_t when) {
  const bool stopped = g_cpu_locals[g_cpu].runqueue.tick_stopped;
  assert(when > g_now && (stopped || when - g_now <= 1000000U));
  g_timer_ns[g_cpu] = stopped ? when - g_now : 0U;
  g_timer_due[g_cpu] = when;
  g_tick_at[g_cpu] = when;
  g_timer_programmed++;
}
static uint64_t g_event_at[MAX_CPUS]; /* before the next tick. 0: none */
static uint32_t g_events;
static uint64_t next_tick_of(uint32_t cpu) {
  const sched_rq_t *rq = &g_cpu_locals[cpu].runqueue;
  return g_tick_at[cpu] != 0U ? g_tick_at[cpu] : rq->tick_time + rq->tick_length;
}
void hal_timer_set_event(uint64_t when) {
  if (when < next_tick_of(g_cpu)) g_event_at[g_cpu] = when != 0U ? when : 1U;
}
/* Lets the timer of this CPU interrupt whatever runs, also some thread in the kernel, until end */
static inline void run_with_timer(uint64_t end, bool in_kernel) {
  const sched_rq_t *rq = &g_cpu_locals[g_cpu].runqueue;
  for (;;) {
    const uint64_t due = next_tick_of(g_cpu), event = g_event_at[g_cpu];
    const bool is_event = event != 0U && event < due;
    const uint64_t when = is_event ? event : due;
    if (when > end) break;
    if (when > g_now) g_now = when;
    sched_note_irq_origin(in_kernel || rq->current_thread == rq->idle_thread);
    g_event_at[g_cpu] = 0U;
    if (is_event) {
      g_events++;
      sched_on_timer_event();
    } else {
      g_tick_at[g_cpu] = due + rq->tick_length;
      sched_on_timer_tick();
    }
    sched_note_irq_origin(false);
    if (rq->current_thread == rq->idle_thread) sched_tick_prepare_idle();
  }
  g_now = end;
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
static void (*g_in_cleanup)(void); /* what another thread does during a step */
static int cleanup_step(void) {
  if (g_in_cleanup) g_in_cleanup();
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
static uint64_t g_notified; /* the last one */
static uint32_t g_notifications;
void ipc_endpoint_notify(uint64_t endpoint) {
  g_notified = endpoint;
  ++g_notifications;
}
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
static uint32_t g_real_time_cpu = UINT32_MAX;
bool cpu_partition_allows_class(uint32_t cpu, bharat_sched_class_mask_t mask) {
  if (cpu == g_real_time_cpu) {
    return (mask & (BHARAT_SCHED_CLASS_FIFO_RT | BHARAT_SCHED_CLASS_DEADLINE_RT)) != 0;
  }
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

static inline void entry(void) {}

static inline sched_rq_t *rq_of(uint32_t cpu) { return &g_cpu_locals[cpu].runqueue; }

static inline void tick(uint32_t cpu) {
  g_cpu = cpu;
  sched_on_timer_tick();
  sched_reschedule();
}

/* On this CPU, without the choice that follows a tick in tick() */
static inline void next_tick(void) {
  g_now += BH_KTIME_NS_PER_MS;
  sched_on_timer_tick();
}

static inline void run_all(uint32_t rounds) {
  for (uint32_t i = 0; i < rounds; ++i) {
    g_now += BH_KTIME_NS_PER_MS;
    for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
      tick(cpu);
    }
  }
}

static inline uint32_t entities_of(uint64_t tid) {
  uint32_t count = 0;
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
    for (size_t i = 0; i < SCHED_MAX_LOCAL_ENTITIES; ++i) {
      count += rq_of(cpu)->entities[i].in_use && rq_of(cpu)->entities[i].entity.tid == tid;
    }
  }
  return count;
}

static inline void reset(void) {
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

static inline bh_thread_t *ready_thread(void) {
  bh_thread_t *t = thread_create(NULL, entry);
  assert(t && t->owner_cpu == g_cpu);
  memset(t->cpu_context, 0x5A, 16);
  return t;
}

static inline void assert_settled_on(bh_thread_t *t, uint32_t cpu) {
  assert(t->owner_cpu == cpu && t->bound_core_id == cpu);
  assert(t->migration_state == SCHED_MIG_NONE);
  assert(entities_of(t->thread_id) == 1U);
  sched_entity_t *entity = sched_find_entity_by_tid_local(rq_of(cpu), t->thread_id);
  assert(entity && t->cpu_context == &entity->context);
  assert(((unsigned char *)&entity->context)[0] == 0x5A);
  assert(entity->is_on_runqueue || rq_of(cpu)->current_thread == t);
}

/* A program's thread in the kernel, as thread_create_detached_arg() leaves it. */
static inline bh_thread_t *program_thread(void) {
  bh_thread_t *t = ready_thread();
  t->first_user_entry_valid = 1U;
  t->kernel_work = true;
  return t;
}

static inline bh_thread_t *thread_of(bh_process_t *program) {
  bh_thread_t *t = thread_create(program, entry);
  assert(t && t->process == program && t->owner_cpu == 0U);
  t->first_user_entry_valid = 1U;
  t->kernel_work = true; /* which keeps it at home */
  memset(t->cpu_context, 0x5A, 16);
  return t;
}

static inline uint32_t threads_of(const bh_process_t *program) {
  uint32_t count = 0U, cursor = 0U;
  g_cpu = program->owner_core_id;
  while (process_next_thread(program->process_id, &cursor)) ++count;
  assert(count == program->account->objects[MEM_ACCOUNT_THREADS]);
  return count;
}

#endif
