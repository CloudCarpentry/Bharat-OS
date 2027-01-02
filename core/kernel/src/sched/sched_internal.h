#ifndef BHARAT_SCHED_INTERNAL_H
#define BHARAT_SCHED_INTERNAL_H

#include "sched/sched.h"
#include "sched/sched_invariants.h"
#include "sched/sched_diag.h"
#include <bharat/cpu_local.h>
#include "list.h"
#include "bharat_config.h"
#include "sched/sched_deg.h"
#include "core/multikernel.h"
#include "hal/hal.h"
#include "slab.h"
#include "mm/mem_account.h"
#include "process/process_limits.h"

/* Of every thread. Nobody has measured how much of it is used, so do not make it smaller. */
#if !defined(BHARAT_COMPACT_RT_PROFILE)
#define KERNEL_STACK_SIZE 16384U
#else
#define KERNEL_STACK_SIZE 2048U
#endif
#include "ipc_async.h"
#include "lib/base/string.h"
#include "arch/arch_ext_state.h"
#include "panic.h"

#define SCHED_MAX_THREADS THREAD_MAX_PER_CPU
_Static_assert(SCHED_MAX_THREADS <= (1U << SCHED_THREAD_SLOT_BITS), "slots fit into thread numbers");
_Static_assert(MAX_SUPPORTED_CORES <= (1U << SCHED_CPU_BITS), "CPUs fit into thread numbers");
#define SCHED_MAX_PROCESSES PROCESS_MAX_PER_CPU
#define SCHED_MAX_PENDING_SUGGESTIONS 64U
#define SCHED_AFFINITY_ANY 0xFFFFFFFFU
#define CFS_NICE_0_WEIGHT 1024U

typedef struct {
  ai_suggestion_t queue[SCHED_MAX_PENDING_SUGGESTIONS];
  uint32_t head;
  uint32_t tail;
} suggestion_queue_t;

typedef struct thread_slot {
  uint8_t in_use;
  uint8_t is_bootstrap;
  uint32_t next_free;
  uint32_t generation;
  bh_thread_t thread;
  cpu_context_t context;
  ai_sched_context_t ai_ctx;
  list_head_t run_node;
  union {
    sched_deadline_t deadline; /* as a value of the counter, while is_timed */
    list_head_t retired_node;
  };
  uint32_t reap_next;
  uint8_t reap_pending;
  uint8_t is_on_runqueue; /* 0, or one of the next two */
  bool is_timed;
  uint32_t creation_core_id;
} thread_slot_t;
#define SCHED_ON_READY_QUEUE 1U
#define SCHED_ON_REST 2U /* could run, but its program has used up its time (sched_budget.c) */

typedef struct process_slot {
  uint8_t in_use;
  bool ended; /* only its clean-up is left */
  bool finishing; /* a thread is at that */
  uint32_t next_free;
  bh_process_t process;
} process_slot_t;

extern uint8_t g_sched_initialized;
extern uint8_t g_sched_runtime_protected;
extern uint32_t g_active_core_count;

#if defined(BHARAT_ENABLE_KERNEL_SELFTESTS)
extern uint32_t g_sched_test_core_count;
#endif

void sched_reset_core_runqueues(void);
thread_slot_t *sched_find_thread_slot_by_tid_local(sched_rq_t *rq, uint64_t tid);
thread_slot_t *sched_find_thread_slot_by_tid(uint64_t tid);
thread_slot_t *sched_find_free_thread_slot(void);
process_slot_t *sched_find_free_process_slot(void);
sched_remote_cmd_t *sched_allocate_outbound_cmd(void);
static inline bool sched_core_id_valid(uint32_t core_id) {
  return core_id < g_active_core_count;
}

static inline uint32_t sched_current_core_or_panic(void) {
  uint32_t core = hal_cpu_get_id();
  if (core >= g_active_core_count) {
    kernel_panic("sched_current_core_or_panic: invalid hardware CPU ID");
  }
  return core;
}

sched_policy_t sched_policy_for_core(uint32_t core_id);
void sched_note_served(void);
/* The first command in use from slot on, or SCHED_REMOTE_CMD_CAPACITY. Every pass of the
 * scheduler looks for answers, and nearly always no command is out. */
static inline uint32_t sched_next_outbound_cmd(const sched_rq_t *rq, uint32_t slot) {
  while (slot < SCHED_REMOTE_CMD_CAPACITY) {
    uint32_t used = __atomic_load_n(&rq->outbound_alloc_bitmap[slot / 32U], __ATOMIC_ACQUIRE) >>
                    (slot % 32U);
    if (used != 0U) {
      return slot + (uint32_t)__builtin_ctz(used);
    }
    slot = (slot / 32U + 1U) * 32U;
  }
  return SCHED_REMOTE_CMD_CAPACITY;
}
/* Gives the running thread the time since the last call. At each tick and each switch, with
 * interrupts disabled. */
void sched_charge_time(sched_rq_t *rq);
/* Time budgets on this CPU. All with interrupts disabled. */
#if SCHED_HAS_BUDGETS
bool sched_budget_rests(const bh_thread_t *thread);
/* Instead of the ready queue. False if the thread may run. */
bool sched_budget_makes_wait(const bh_thread_t *thread, sched_entity_t *entity);
void sched_budget_charge(sched_rq_t *rq, uint64_t steps);
/* Before somebody decides who runs next: does the running program still have time? */
void sched_budget_look(sched_rq_t *rq);
void sched_budget_tick(sched_rq_t *rq); /* starts new periods */
/* When an idle CPU has to look at its budgets again: a resting thread may go on, or a deadline
 * ends. UINT64_MAX is never. */
uint64_t sched_budget_ends_idle(void);
/* When the time of the running thread is used up or a period starts, or UINT64_MAX */
uint64_t sched_budget_next_event(const sched_rq_t *rq);
/* sched_set_timer() if there are budgets. After each change of who runs. */
void sched_budget_set_timer(sched_rq_t *rq);
/* A program goes back to its own code: serves the ticks of its system call for its budget. */
void sched_budget_leave_kernel(const bh_thread_t *thread);
/* Long work that pauses lets real-time programs with a budget run first, whatever its priority.
 * Their time is limited, so the work goes on. One without a budget could stop it forever, and with
 * it a supervisor that is to end that program.
 * Returns the waiting thread that runs before this one, or NULL if priorities decide. */
bh_thread_t *sched_budget_before_work(const sched_rq_t *rq, const bh_thread_t *work);
/* The ready_bitmap without the paused work that the running thread need not make room for */
uint32_t sched_budget_rivals(const sched_rq_t *rq);
void sched_budget_reset(void); /* for tests */
/* May a thread of a program without a budget here have the priority that a waiting thread lends it?
 * And does a caller lend it one? Sets the priority that counts now. For a thread of this CPU that is
 * in no queue. */
#if SCHED_LIMITS_LENT || SCHED_HAS_LOANS
void sched_budget_settle_priority(bh_thread_t *thread);
#else
static inline void sched_budget_settle_priority(bh_thread_t *thread) { (void)thread; }
#endif
#else
static inline void sched_budget_settle_priority(bh_thread_t *thread) { (void)thread; }
static inline bh_thread_t *sched_budget_before_work(const sched_rq_t *rq, const bh_thread_t *work) {
  (void)rq; (void)work;
  return NULL;
}
static inline uint32_t sched_budget_rivals(const sched_rq_t *rq) { return rq->ready_bitmap; }
static inline bool sched_budget_rests(const bh_thread_t *thread) { (void)thread; return false; }
static inline bool sched_budget_makes_wait(const bh_thread_t *thread, sched_entity_t *entity) {
  (void)thread; (void)entity;
  return false;
}
static inline void sched_budget_charge(sched_rq_t *rq, uint64_t steps) { (void)rq; (void)steps; }
static inline void sched_budget_look(sched_rq_t *rq) { (void)rq; }
static inline void sched_budget_tick(sched_rq_t *rq) { (void)rq; }
static inline uint64_t sched_budget_ends_idle(void) { return UINT64_MAX; }
static inline uint64_t sched_budget_next_event(const sched_rq_t *rq) { (void)rq; return UINT64_MAX; }
static inline void sched_budget_set_timer(sched_rq_t *rq) { (void)rq; }
static inline void sched_budget_leave_kernel(const bh_thread_t *thread) { (void)thread; }
static inline void sched_budget_reset(void) {}
#endif
/* The tick of an idle CPU (sched_idle.c). All of these act on the current CPU. */
void sched_tick_init(sched_rq_t *rq);
void sched_tick_catch_up(sched_rq_t *rq);
void sched_tick_count(sched_rq_t *rq);
uint64_t sched_tick_now(const sched_rq_t *rq);
/* The time at which this CPU has counted so many ticks. Without a clock, times are ticks. */
uint64_t sched_time_of_tick(const sched_rq_t *rq, uint64_t tick);
uint64_t sched_time_now(const sched_rq_t *rq);
/* Lets the timer interrupt this CPU when the next deadline ends or a budget needs it, if that is
 * before the next tick. A new tick takes this back. */
void sched_set_timer(sched_rq_t *rq);
/* Before a program goes back to its own code: what the timer brought while it was in the kernel */
void sched_serve_timer_event(void);
void sched_tick_restart(sched_rq_t *rq);
void sched_tick_prepare_idle(void);
uint64_t sched_processes_created(void);
void sched_report_silence(void);

sched_entity_t *sched_allocate_entity(uint32_t core);
void sched_free_entity(uint32_t core, sched_entity_t *entity);
sched_entity_t *sched_find_entity_by_thread(const bh_thread_t *thread);
kstatus_t sched_remote_respond_cell(uint16_t origin_cpu, uint16_t slot, uint32_t generation, uint8_t kind, int32_t result);
void sched_completion_arm(sched_rq_t *rq, uint16_t slot, uint32_t generation);
kstatus_t sched_completion_publish(uint16_t origin_cpu, uint16_t slot, uint32_t generation, uint16_t responder_cpu, uint8_t kind, int32_t result, uint32_t epoch, const void *payload, size_t payload_size);
void sched_log_txn(sched_rq_t *rq, sched_cmd_handle_t handle, uint64_t tid, uint32_t epoch, uint16_t cmd_type, uint16_t outcome, int32_t result);
bool sched_find_txn(sched_rq_t *rq, sched_cmd_handle_t handle, uint16_t *out_outcome, int32_t *out_result);

/* Tells the other CPUs how many threads want this one, with the one that runs. A CPU that
 * runs one thread and has another waiting must not look like one that idles. */
static inline void sched_publish_load(sched_rq_t *rq) {
  const bh_thread_t *current = rq->current_thread;
  const uint32_t running = current && current != rq->idle_thread &&
                           current->state == THREAD_STATE_RUNNING ? 1U : 0U;
  uint32_t seq = rq->load_snapshot.load_seq;
  __atomic_store_n(&rq->load_snapshot.load_seq, seq + 1, __ATOMIC_RELEASE);
  __atomic_store_n(&rq->load_snapshot.runnable_count, rq->runnable_count + running, __ATOMIC_RELEASE);
  __atomic_store_n(&rq->load_snapshot.load_seq, seq + 2, __ATOMIC_RELEASE);
}
int sched_mark_thread_terminated(bh_thread_t *thread);
/* Ends the calling thread. */
void sched_thread_exit_trampoline(void);
int sched_enqueue_reap(thread_slot_t *slot);
void sched_retire_thread(thread_slot_t *slot);
void sched_flush_retired_threads(void);
void sched_rq_remove(bh_thread_t *thread);
void sched_reap_terminated_threads(void);
void sched_process_pending_ai_suggestions(void);
/* Wakes the thread at that tick of this CPU, which has it. If the thread waits for a message, the
 * wait ends without one. */
void sched_deadline_begin(thread_slot_t *slot, uint64_t time);
void sched_deadline_end(thread_slot_t *slot);
void sched_ready_bitmap_set(sched_rq_t *rq, uint32_t prio);
void sched_ready_bitmap_clear_if_empty(sched_rq_t *rq, uint32_t prio);
int sched_pick_priority_from_bitmap(const sched_rq_t *rq, int highest);
uint32_t sched_run_queue_depth(uint32_t core_id);
bh_thread_t *sched_pick_next_ready(uint32_t core_id);
void sched_cfs_enqueue(sched_rq_t *rq, bh_thread_t *thread);
void sched_cfs_dequeue(sched_rq_t *rq, bh_thread_t *thread);
bh_thread_t *sched_cfs_pick_next(sched_rq_t *rq);
void sched_cfs_update_vruntime(sched_rq_t *rq, bh_thread_t *thread, uint64_t delta_exec);
void sched_edf_enqueue(sched_rq_t *rq, bh_thread_t *thread);
void sched_edf_dequeue(sched_rq_t *rq, bh_thread_t *thread);
bh_thread_t *sched_edf_pick_next(sched_rq_t *rq);
/* The threads that wait, on all CPUs, by what they wait for. As with an endpoint, the lock is
 * held only for a few steps, and never while something waits. A bucket is in the order in
 * which the waits began. */
typedef struct {
  spinlock_t lock;
  list_head_t threads; /* zero until the first use */
} wait_bucket_t;
uint32_t wait_bucket_of(const bh_process_t *process, uint64_t key);
wait_bucket_t *wait_bucket_lock(uint32_t number);
/* Call the next three with the lock of the bucket held. */
void wait_begin_in(wait_bucket_t *bucket, bh_thread_t *thread, thread_wait_kind_t kind,
                   uint64_t key, uint32_t bits);
void wait_end(bh_thread_t *thread);
/* The thread after link, or NULL */
bh_thread_t *wait_next(const wait_bucket_t *bucket, const list_head_t *link);
/* A wake-up must not get lost, because nobody repeats it. */
void wait_wake(uint64_t tid, uint32_t wait_number);
/* Gives the thread the priority that it has by the locks others wait for. On another CPU it asks
 * for that. */
int sched_take_lock_priority(uint64_t tid);
/* Wakes the thread if it still sleeps in the wait with that number, see thread_wait_begin(). */
int sched_wake_from_wait(uint64_t tid, uint32_t wait_number);
#define SCHED_SHARE_LOAD_TICKS 4U /* how often a CPU does it */
void sched_share_load(void);
/* The calling thread has slept in a wait and was woken */
void sched_note_wakeup(void);
sched_entity_t *sched_find_entity_by_tid_local(sched_rq_t *rq, uint64_t tid);
bool sched_entity_is_moving(const sched_entity_t *entity);
bool sched_migration_advance(sched_rq_t *rq, sched_remote_cmd_t *cmd, uint32_t state);
kstatus_t sched_commit_owner(bh_thread_t *thread, uint32_t old_owner, uint32_t new_owner,
                             uint16_t slot, uint32_t entity_generation, uint32_t epoch);
void sched_activate_migrated(bh_thread_t *thread, sched_entity_t *entity);
void sched_smp_check_ping(void);
void sched_smp_check_run(uint32_t core);
bh_thread_t *sched_smp_check_create_probe(void (*entry)(void), uint32_t cpu);
bool sched_smp_check_wait_until_freed(uint64_t tid);
#if defined(BHARAT_SMP_BENCHMARK)
void smp_bench_start(uint32_t core);
#endif
#if defined(BHARAT_SMP_FAULT_TEST)
void sched_fault_check_start(uint32_t core);
#endif
void sched_detach_thread_from_queues(thread_slot_t *slot);
/* Ranges by which a CPU partition admits priority-scheduled threads */
#define SCHED_PRIORITY_SYSTEM_MIN 24U
#define SCHED_PRIORITY_BACKGROUND_MAX 7U

bool sched_is_core_admissible(bh_thread_t *t, int cpu_id);
bool sched_placement_allows(const bh_thread_t *t, int cpu_id);
bh_thread_t *sched_validate_picked_candidate(bh_thread_t *candidate,
                                             bh_thread_t *idle,
                                             uint32_t core_id);
bh_thread_t *sched_prefer_running_over_idle(bh_thread_t *current,
                                            bh_thread_t *next,
                                            bh_thread_t *idle,
                                            uint32_t core_id);
void sched_account_context_switch(sched_rq_t *rq, bh_thread_t *next);
/* Call on that CPU. Does nothing while a thread other than the idle one runs. */
void sched_idle_leave_space(uint32_t core);
void sched_switch_to(bh_thread_t *next, uint32_t core_id, hal_irq_state_t irq_state);
void sched_update_telemetry(bh_thread_t *thread);
void sched_validate_rq(sched_rq_t *rq);

// Invariant checks
void sched_invariant_check_thread(bh_thread_t *thread);
void sched_invariant_on_enqueue(bh_thread_t *thread, uint32_t core_id);
void sched_invariant_on_dequeue(bh_thread_t *thread);
void sched_invariant_on_switch(bh_thread_t *prev, bh_thread_t *next, uint32_t core_id);

#endif // BHARAT_SCHED_INTERNAL_H
