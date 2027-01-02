#include "arch/user_entry.h"
#ifndef BHARAT_SCHED_H
#define BHARAT_SCHED_H

#include <stddef.h>
#include <stdint.h>
#include "mm.h"
#include "numa.h"
#include "sched/ai_sched.h"
#include "list.h"
#include <lib/rbtree/rbtree.h>
#include "sched/sched_deadline.h"
#include "kernel_safety.h"
#include "kernel/status.h"
#include "spinlock.h"
#include "personality_ops.h"
#include <stdbool.h>
#include <bharat/constraints.h>
#include "bh_process_personality.h"
#include "bharat/kernel/ds/bh_mpsc_queue.h"
#include "sched/cpu_context.h"
#include "trap/syscall_regs.h"
#include "time/ktime.h"
#include "bharat/cpu_limits.h"
#include "process/process_limits.h"

#define BH_TID_SLOT_BITS       16U
#define BH_TID_CORE_BITS       16U
#define BH_TID_GENERATION_BITS 32U

/* How many bits of a slot number and of a CPU number are really used */
#define SCHED_THREAD_SLOT_BITS 8U
#define SCHED_CPU_BITS         5U

static inline uint16_t bh_tid_slot(uint64_t tid)
{
    return (uint16_t)(tid & 0xFFFFU);
}

static inline uint16_t bh_tid_home_core(uint64_t tid)
{
    return (uint16_t)((tid >> 16) & 0xFFFFU);
}

static inline uint16_t bh_tid_identity_home_cpu(uint64_t tid)
{
    return bh_tid_home_core(tid);
}

static inline uint32_t bh_tid_generation(uint64_t tid)
{
    return (uint32_t)(tid >> 32);
}

/* A shorter number for programs that keep it in 30 bits of a lock. It is never 0. The rest of the
 * bits says how often the place was used: a number comes back after 32768 threads there. */
#define SCHED_THREAD_NUMBER_BIT 0x10000000U
#define SCHED_THREAD_PLACE_BITS (SCHED_THREAD_SLOT_BITS + SCHED_CPU_BITS)
#define SCHED_THREAD_AGE_MASK ((SCHED_THREAD_NUMBER_BIT >> SCHED_THREAD_PLACE_BITS) - 1U)
_Static_assert(SCHED_THREAD_AGE_MASK >= 0x7FFFU, "thread numbers come back late");

static inline uint32_t sched_thread_number(uint64_t tid)
{
    return SCHED_THREAD_NUMBER_BIT |
           ((bh_tid_generation(tid) & SCHED_THREAD_AGE_MASK) << SCHED_THREAD_PLACE_BITS) |
           ((uint32_t)bh_tid_home_core(tid) << SCHED_THREAD_SLOT_BITS) | bh_tid_slot(tid);
}

typedef struct {
    volatile uint32_t runnable_count;
    volatile uint32_t load_seq;
} sched_load_snapshot_t;

/* Requests that one CPU can have open with others, and those that can wait for it. A CPU never
 * sends one to itself, so a kernel for a single CPU has no use for them: it keeps no room, and
 * sched_allocate_outbound_cmd() finds none. All of it is storage of the CPU's own runqueue. */
#define SCHED_HAS_OTHER_CPUS (MAX_SUPPORTED_CORES > 1)
#define SCHED_REMOTE_CMD_CAPACITY (SCHED_HAS_OTHER_CPUS ? 256U : 0U)

typedef enum {
    SCHED_REMOTE_WAKE,
    SCHED_REMOTE_MIGRATE,
    SCHED_REMOTE_BLOCK,
    SCHED_REMOTE_YIELD,
    SCHED_REMOTE_ENQUEUE,
    SCHED_REMOTE_DEQUEUE,
    SCHED_REMOTE_HANDOFF,
    SCHED_REMOTE_SET_AFFINITY,
    SCHED_REMOTE_QUARANTINE,
    SCHED_REMOTE_MIGRATE_PREPARE,
    SCHED_REMOTE_MIGRATE_COMMIT,
    SCHED_REMOTE_MIGRATE_ROLLBACK,
    SCHED_REMOTE_SET_PRIORITY,
    SCHED_REMOTE_SET_THROTTLE,
    SCHED_REMOTE_TERMINATE,
    SCHED_REMOTE_REAP,
    SCHED_REMOTE_SET_CONSTRAINTS,
    SCHED_REMOTE_MIGRATE_RESERVE,
    SCHED_REMOTE_MIGRATE_COMMIT_IDENTITY,
    SCHED_REMOTE_MIGRATE_STAGE,
    SCHED_REMOTE_MIGRATE_ACTIVATE,
    SCHED_REMOTE_MIGRATE_RETIRE,
    SCHED_REMOTE_QUERY_STATE,
    SCHED_REMOTE_LOCK_PRIORITY /* carries no value: the owner looks at the thread */
} sched_remote_cmd_type_t;

/* In ticks, like all times of the scheduler that do not name another unit */
typedef struct {
    uint64_t deadline_ticks;
    uint64_t period_ticks;
    uint64_t wcet_ticks;
} bh_thread_attr_t;

typedef struct {
    uint16_t slot;
    uint16_t origin_cpu;
    uint32_t generation;
} sched_cmd_handle_t;

typedef struct {
    sched_cmd_handle_t handle;
    sched_remote_cmd_type_t type;
    uint32_t source_cpu;
    uint32_t target_cpu;
    uint64_t thread_id;
    uint64_t expected_thread_generation;
    uint32_t migration_epoch;
    uint32_t flags;
    uint32_t priority;
    bh_exec_constraints_k_t constraints;

    cpu_context_t context;
    int64_t vruntime;
    uint64_t absolute_deadline;
    bh_thread_attr_t rt_attr;
    uint16_t target_entity_slot;
    uint32_t target_entity_generation;
} sched_remote_cmd_envelope_t;

typedef struct {
    volatile uint32_t seq;
    sched_remote_cmd_envelope_t value;
} sched_cmd_slot_t;

/* Native-width MPSC synchronization counters.  Ring capacity is bounded well
 * below 2^31 so modulo subtraction remains ordered across uint32_t rollover. */
typedef struct {
    sched_cmd_slot_t *slots;
    uint32_t capacity;
    uint32_t mask;
    volatile uint32_t head;
    uint32_t tail;
} sched_cmd_ring_t;

typedef enum {
    SCHED_COMPLETION_ACK = 0,
    SCHED_COMPLETION_NACK,
} sched_completion_kind_t;

typedef struct {
    sched_cmd_ring_t cmd_ring;
    sched_cmd_slot_t cmd_slots[SCHED_REMOTE_CMD_CAPACITY];

    volatile uint32_t resched_pending;

    uint32_t submitted;
    uint32_t consumed;
    uint32_t full;
    uint32_t ipi_sent;
    uint32_t ipi_coalesced;
} sched_remote_inbox_t;

/*
 * Bharat-OS Process & Thread Management
 * Handles contexts from RTOS edge threading to datacenter high-throughput workloads.
 */

typedef enum {
    THREAD_STATE_READY,
    THREAD_STATE_RUNNING,
    THREAD_STATE_BLOCKED,
    THREAD_STATE_SLEEPING,
    THREAD_STATE_TERMINATED,
    THREAD_STATE_DEG_PENDING,
    THREAD_STATE_REMOTE_HANDOFF_PENDING,
    THREAD_STATE_QUARANTINED
} thread_state_t;

typedef enum {
    THREAD_OWNER_NONE,
    THREAD_OWNER_RUNQUEUE,
    THREAD_OWNER_RUNNING,
    THREAD_OWNER_BLOCKED,
    THREAD_OWNER_REMOTE_PENDING,
    THREAD_OWNER_QUARANTINED,
} thread_sched_owner_state_t;

typedef enum {
    SCHED_POLICY_ROUND_ROBIN = 0,
    SCHED_POLICY_CLOUD_FAIR  = 1,
    SCHED_POLICY_PRIORITY = 2,
    SCHED_POLICY_EDF = 3,
    SCHED_POLICY_RMS = 4
} sched_policy_t;


typedef bh_personality_id_t personality_type_t;


#define SCHED_MAX_PRIORITY 31U
#define SCHED_DEFAULT_SLICE_TICKS 10U /* then others of the same priority have their turn */
#define MAX_PRIORITY_LEVELS (SCHED_MAX_PRIORITY + 1U)

#define BH_THREAD_FLAG_IDLE (1U << 0)
/* A thread that the kernel itself needs on its CPU whatever class of work the CPU
 * partition admits. Affinity still applies. Never set it for a user thread. */
#define BH_THREAD_FLAG_KERNEL_PERCPU (1U << 1)

#define SCHED_CMD_BITMAP_WORDS (SCHED_REMOTE_CMD_CAPACITY / 32U)

typedef enum {
    SCHED_REMOTE_CMD_EMPTY = 0,
    SCHED_REMOTE_CMD_RESERVED,
    SCHED_REMOTE_CMD_PENDING,
    SCHED_REMOTE_CMD_ACKED,
    SCHED_REMOTE_CMD_FAILED,
    SCHED_REMOTE_CMD_TIMEOUT
} sched_remote_cmd_state_t;

typedef enum {
    SCHED_MIG_NONE = 0,
    SCHED_MIG_RESERVE_SENT,
    SCHED_MIG_TARGET_RESERVED,
    SCHED_MIG_SOURCE_FROZEN,
    SCHED_MIG_TARGET_PREPARED,
    SCHED_MIG_OWNER_COMMIT_SENT,
    SCHED_MIG_OWNER_COMMITTED,
    SCHED_MIG_ACTIVATE_SENT,
    SCHED_MIG_TARGET_ACTIVE,
    SCHED_MIG_SOURCE_RETIRED,
    SCHED_MIG_ROLLBACK_SENT,
    SCHED_MIG_ROLLED_BACK,
    SCHED_MIG_RECONCILING,
    SCHED_MIG_FAILED
} sched_migration_state_t;

#define SCHED_MIGRATION_NONE          SCHED_MIG_NONE
#define SCHED_MIGRATION_PREPARE_SENT  SCHED_MIG_RESERVE_SENT
#define SCHED_MIGRATION_DEQUEUED      SCHED_MIG_SOURCE_FROZEN
#define SCHED_MIGRATION_COMMIT_SENT   SCHED_MIG_OWNER_COMMIT_SENT
#define SCHED_MIGRATION_COMMITTED     SCHED_MIG_TARGET_ACTIVE
#define SCHED_MIGRATION_ROLLBACK_SENT SCHED_MIG_ROLLBACK_SENT
#define SCHED_MIGRATION_FAILED        SCHED_MIG_FAILED

/* Requests of other CPUs that this one remembers, in case they come again */
#define SCHED_RECENT_TXN_COUNT (SCHED_HAS_OTHER_CPUS ? 256U : 0U)

typedef struct {
    sched_cmd_handle_t handle;

    uint64_t tid;
    uint32_t migration_epoch;
    uint16_t command_type;

    uint16_t outcome; // SCHED_COMPLETION_ACK or SCHED_COMPLETION_NACK
    int32_t result;

    uint64_t completed_tick;
} sched_recent_txn_t;

typedef struct {
    uint16_t cpu;
    uint16_t slot;
    uint32_t entity_generation;
    uint32_t migration_epoch;
} sched_owner_locator_t;

struct bh_thread;
typedef struct bh_thread bh_thread_t;

typedef struct {
    uint64_t tid;
    uint32_t entity_generation;
    uint32_t owner_cpu;
    uint32_t state; // thread_state_t values
    uint32_t priority;
    uint32_t base_priority;
    uint32_t affinity_mask;
    bh_exec_constraints_k_t constraints;
    int64_t vruntime;
    uint64_t absolute_deadline;
    bh_thread_attr_t rt_attr;
    cpu_context_t context;
    list_head_t run_node;
    list_head_t wait_node;
    struct rb_node cfs_node;
    struct rb_node edf_node;
    uint32_t migration_epoch;
    sched_migration_state_t migration_state;
    bool runnable;
    bool is_sleeping;
    bool is_blocked;
    uint8_t is_on_runqueue;
} sched_entity_t;

typedef struct {
    sched_entity_t entity;
    uint32_t generation;
    uint32_t next_free;
    uint8_t in_use;
} sched_entity_slot_t;

/* The threads that the kernel starts on every CPU, in slots of their own */
enum {
    SCHED_BOOTSTRAP_IDLE = 0,
    SCHED_BOOTSTRAP_MONITOR = 1,
    SCHED_BOOTSTRAP_THREAD_TYPES = 2
};

/* A thread has one entity on the CPU that owns it, and a second one on the target while it moves.
 * All threads of one CPU must fit, or the last ones could never run. Those that come from other
 * CPUs share what is left: a move that finds no room is refused, and the thread stays. */
#define SCHED_HOME_ENTITIES (THREAD_MAX_PER_CPU + SCHED_BOOTSTRAP_THREAD_TYPES)
#define SCHED_MIN_SHARED_ENTITIES 256U
#define SCHED_MAX_LOCAL_ENTITIES                                                   \
    (SCHED_HAS_OTHER_CPUS && SCHED_HOME_ENTITIES < SCHED_MIN_SHARED_ENTITIES       \
         ? SCHED_MIN_SHARED_ENTITIES                                               \
         : SCHED_HOME_ENTITIES)
_Static_assert(SCHED_MAX_LOCAL_ENTITIES >= SCHED_HOME_ENTITIES, "every thread of a CPU can run");
_Static_assert(SCHED_MAX_LOCAL_ENTITIES <= UINT16_MAX, "entity slots fit into a locator");

#define COMPLETION_EMPTY     0U
#define COMPLETION_ARMED     1U
#define COMPLETION_PUBLISHED 2U

typedef struct {
    volatile uint32_t state; // COMPLETION_EMPTY, COMPLETION_ARMED, COMPLETION_PUBLISHED
    uint32_t generation;

    int32_t result;
    uint16_t responder_cpu;
    uint8_t kind; // SCHED_COMPLETION_ACK or SCHED_COMPLETION_NACK
    uint8_t reserved;

    uint32_t migration_epoch;

    union {
        sched_owner_locator_t locator;

        struct {
            uint32_t observed_state;
            sched_owner_locator_t owner;
            uint32_t owner_epoch;
        } query;
    } payload;
} sched_completion_cell_t;

typedef struct {
    uint64_t thread_id;
    uint32_t home_core_id;
    uint32_t bound_core_id;
    uint32_t owner_cpu;
    uint32_t state;
    uint32_t priority;
    uint32_t affinity_mask;
    uint32_t migration_state;
    uint32_t migration_epoch;
} sched_thread_snapshot_t;

typedef struct sched_remote_cmd {
    sched_cmd_handle_t handle;
    uint64_t cmd_id; // Keep cmd_id for any backward-compatible field lookup

    sched_remote_cmd_type_t type;
    volatile uint32_t state;

    uint32_t source_cpu;
    uint32_t target_cpu;

    uint64_t thread_id;
    uint64_t expected_thread_generation;

    uint32_t migration_epoch;
    int32_t result;

    uint64_t submit_tick;
    bh_kdeadline_t deadline_ns;

    uint32_t flags;
    uint32_t priority;
    bh_exec_constraints_k_t constraints;

    cpu_context_t context;
    int64_t vruntime;
    uint64_t absolute_deadline;
    bh_thread_attr_t rt_attr;
    uint16_t target_entity_slot;
    uint32_t target_entity_generation;

    list_head_t list;
} sched_remote_cmd_t;

struct bh_process;
typedef struct bh_process bh_process_t;

struct thread_slot;
struct process_slot;

typedef enum {
    THREAD_FAULT_NONE = 0,
    THREAD_FAULT_SEGV,
    THREAD_FAULT_STACK_OVERFLOW,
    THREAD_FAULT_MIGRATION_ROLLBACK_FAILED,
} thread_fault_t;

/* Products for real-time programs can limit how long a program runs, see sched_budget_reserve() */
#if defined(BHARAT_KERNEL_PROFILE_RT) || defined(BHARAT_KERNEL_PROFILE_MIX) || \
    defined(BHARAT_SCHED_BUDGETS_TEST)
#define SCHED_HAS_BUDGETS 1
#else
#define SCHED_HAS_BUDGETS 0
#endif

/* While a program with a budget waits for the answer of a service, the thread that has the request
 * works with its priority and on its budget for the CPU of the service. This is that loan. Only the
 * CPU of the thread reads and changes it. See sched_budget.c and ADR-062.
 *
 * More may lend something to the same thread: callers whose request waits behind this one, and, if the
 * caller is a service itself, whoever lends to that one. */
#if SCHED_HAS_BUDGETS && defined(BHARAT_IPC_CALLER_PAYS)
#define SCHED_HAS_LOANS 1
#include "sched/sched_loan.h"
typedef struct {
    sched_link_t link; /* to where the caller waits for the answer. That one knows when this is over */
    uint32_t from;     /* the endpoint of the service that the request came to */
    bool taken;        /* the thread has the request. Before that, it was only woken for it */
} sched_loan_t;
#else
#define SCHED_HAS_LOANS 0
#endif

typedef struct sched_rq {
    /* Owner-core policy: only this runqueue's CPU may change this field. */
    sched_policy_t policy;
    bh_thread_t* current_thread;
    bh_thread_t* idle_thread;

    // Priority / RT Scheduler
    list_head_t ready_queue[MAX_PRIORITY_LEVELS];
    uint32_t ready_bitmap;

    // CFS Scheduler
    struct rb_root cfs_runqueue;
    int64_t min_vruntime;

    // EDF Scheduler
    struct rb_root edf_runqueue;

#if SCHED_HAS_BUDGETS
    uint32_t paused_work; /* how many threads wait here in a pause of long work */
#endif
    bool timer_event; /* the timer came before the next tick, and that is still to be served */

    // RT Admissions
    uint64_t rt_budget_used;
    uint64_t rt_budget_total;

    // Remote Scheduler Command Inbox (MPSC Lock-Free)
    sched_remote_inbox_t remote;

    // Outbound Command Pool & load snapshot
    sched_remote_cmd_t outbound_cmds[SCHED_REMOTE_CMD_CAPACITY];
    volatile uint32_t outbound_alloc_bitmap[SCHED_CMD_BITMAP_WORDS];
    sched_load_snapshot_t load_snapshot;

    // Flag to avoid IPI storms
    uint8_t resched_pending;

    // Debug counters
    uint64_t remote_enqueues;
    uint64_t ipi_sent;
    uint64_t ipi_coalesced;
    uint64_t inbox_drains;
    uint64_t remote_preemptions;

    uint32_t runnable_count;
    sched_deadline_queue_t deadlines; /* of threads that sleep or wait for a limited time */
    list_head_t retired_list; /* terminated threads this CPU has not handed back yet */
    uint64_t total_ticks;
    struct sched_irq_work *irq_work; /* what handlers of interrupts left to do on this CPU */
    uint32_t deferred_ticks; /* ticks that interrupted kernel code */
    bool tick_running;
    bool tick_stopped;    /* the timer waits for a deadline of the idle CPU instead; read by all */
    bool idle_for_a_tick; /* no other thread ran since the last tick */
    uint64_t tick_time;   /* counter of the clock when total_ticks last changed */
    uint64_t tick_length; /* counter steps per tick */
    uint32_t ms_length;   /* counter steps per millisecond, 0 before the CPU has its clock */
    uint64_t charged_until; /* counter up to which the threads have their time, see sched_charge_time() */
    uint64_t tick_stopped_until; /* as a value of the counter */
    uint32_t tick_hz;
    uint32_t served; /* times this CPU served its queues; see sched_cpu_is_silent() */
    struct {
        uint32_t served; /* last seen value of the other CPU's counter */
        uint64_t tick;   /* when it was seen to change */
    } watched[MAX_SUPPORTED_CORES]; /* written by the watching CPU */
    uint32_t user_ticks; /* ticks that interrupted a program on this CPU */
    uint32_t busy_ticks; /* ticks at which this CPU did not idle */
    bool irq_from_kernel;    /* origin of the interrupt being handled */
    bool idle_in_irq;        /* the idle thread is inside an interrupt, perhaps switched out */
    bool idle_irq_pending;   /* another CPU rang meanwhile */
    bool move_needs_switch;  /* the move of the running thread goes on once it is off this CPU */
    bool ready_added;        /* a thread became ready since the last time one was chosen */
    uint64_t context_switches;
    uint32_t throttled;
    bool sched_isolated;
    uint32_t isolation_reason;
    spinlock_t lock;

    // Deferred reaping queue
    uint32_t reap_head;
    uint32_t reap_tail;

    // Per-core object pools
    uint32_t free_thread_head;
    uint32_t free_process_head;
    struct thread_slot *threads;
    struct process_slot *processes;
    struct thread_slot *bootstrap_threads;
    void *pending_suggestions;
    uint8_t *bootstrap_stacks;

    // Per-core execution entity pool
    sched_entity_slot_t entities[SCHED_MAX_LOCAL_ENTITIES];
    uint32_t free_entity_head;

    // Outbound command completion cells
    sched_completion_cell_t completions[SCHED_REMOTE_CMD_CAPACITY];

    // Recent transaction cache
    sched_recent_txn_t recent_txns[SCHED_RECENT_TXN_COUNT];
    uint32_t recent_txn_head;
} sched_rq_t;

typedef sched_rq_t sched_core_state_t;

typedef struct {
    bh_thread_t* head;
    bh_thread_t* tail;
} wait_queue_t;

typedef enum {
    THREAD_WAIT_NONE = 0,
    THREAD_WAIT_WORD, /* key: the address of a word in the program */
    THREAD_WAIT_END,  /* key: the id of a thread */
    THREAD_WAIT_SHARED_WORD, /* key: the physical address. The program is NULL. */
    THREAD_WAIT_SOURCE, /* key: the id of the thread itself, see wait_source.h. The program is NULL. */
    THREAD_WAIT_LOCK, /* key: the address of the lock in the program, see thread_lock_wait_begin() */
} thread_wait_kind_t;
#define THREAD_WAIT_FOREVER UINT64_MAX

/* What a thread cost so far. Only the CPU that it is on counts, and that needs no lock. */
typedef struct {
    uint32_t faults;   /* on memory that the kernel then supplied */
    uint32_t waits;    /* gave its CPU away because it had to wait */
    uint32_t preempts; /* had to give its CPU to another thread */
    uint32_t moves;    /* arrived on another CPU, also for a system call at home */
    uint32_t flushes;  /* made other CPUs forget addresses */
    uint32_t time_ms;   /* that it ran, by the clock, with the interrupts that arrived meanwhile */
    uint32_t time_rest; /* less than a millisecond more, in steps of the clock */
} sched_usage_t;

/* CMakeLists.txt sets it by the personalities of the build */
#if defined(BHARAT_THREAD_PERSONALITY_WORDS)
#define THREAD_PERSONALITY_WORDS BHARAT_THREAD_PERSONALITY_WORDS
#else
#define THREAD_PERSONALITY_WORDS 12U /* tests on the build machine */
#endif

struct bh_thread {
    uint64_t thread_id;
    uint64_t process_id;
    bh_process_t* process;

    bh_exec_constraints_k_t constraints;

    // Ownership and lookup metadata
    uint32_t home_core_id;
    uint32_t generation;


    // CPU Architectural Context (Registers)
    void* cpu_context;

    // Kernel Stack
    virt_addr_t kernel_stack;
    struct mem_account *stack_account; /* pays for the kernel stack; NULL for kernel threads */

    arch_user_entry_t first_user_entry;
    uint8_t first_user_entry_valid;


    thread_state_t state;
    uint32_t priority;

    uint32_t base_priority;
    uint32_t lock_raise; /* the highest priority that waits for its locks, or 0; see sched_pi.c */
    uint32_t memory_setup; /* not 0: uses the shared memory, not the reserved objects (mm/rt_pool.h) */

    // Personality tagging for subsystems (e.g., Linux, Android, Windows)
    personality_type_t personality;

    // Capability and accounting metadata
    void* capability_list;
    mm_color_config_t mm_color_policy;
    uint64_t time_slice_ticks;
    uint64_t cpu_time_consumed;

    // CFS Scheduler metadata
    int64_t vruntime;
    uint32_t weight;

    // EDF Scheduler metadata
    uint64_t absolute_deadline_ticks;

    /* Owner-local scheduling state; copied only by the migration protocol. */
    numa_affinity_t numa_affinity;
    ai_sched_context_t* ai_sched_ctx;
    uint64_t context_switch_count;
    bh_thread_attr_t rt_attr;
    uint32_t bound_core_id;
    uint32_t affinity_mask;

    // Scheduling context for distributed execution groups (DEGs)
    struct sched_context* sched_ctx;

    // Next thread in a wait queue
    bh_thread_t* next_waiter;

    // IPC blocking state
    uint64_t ipc_deadline_ticks;
    int ipc_wakeup_reason;
#if defined(BHARAT_IPC_URGENT_REQUESTS)
    uint64_t ipc_place; /* the endpoint that keeps its place for a message for this thread, or 0 */
#endif
#if SCHED_HAS_LOANS
    sched_link_t ipc_call; /* where it waits for an answer and lends its time */
    uint32_t ipc_asked;    /* the endpoint of the service that it sent this request to */
    sched_link_t ipc_serves; /* where it took the last request. Who waits there helps it */
    bool raised_by_loan;
    sched_lender_t payer;  /* whose budget it uses now, if the number is not 0 */
    sched_loan_t loan;
    sched_loan_t offered_loan; /* whoever wakes it for a request writes this, the number last */
#endif

    // Fault state
    thread_fault_t pending_fault;
    bool fault_pending;

    uint32_t flags;

    // Phase K0: Invariant tracking
    uint32_t owner_cpu;
    uint64_t sched_generation;
    thread_sched_owner_state_t owner_state;
    bool enqueued;

    sched_owner_locator_t owner_locator;

    // Migration state
    uint32_t migration_target_cpu;
    sched_migration_state_t migration_state;
    uint32_t migration_epoch;
    bool terminate_pending; /* terminated while frozen for a migration */
    bool kernel_work;       /* a program's thread is in the kernel, so it stays on kernel_cpu */
    uint32_t kernel_cpu;    /* its home, except during a visit or a call that runs anywhere */
    bool visiting;          /* since then it ends only when its kernel work is complete */
    bool long_work;         /* see sched_begin_long_work() */
    bool paused;            /* it waits between two steps of such work */
    bool timer_waits;       /* the timer came in its kernel work, and is served at the end of it */
    uint64_t last_clock_ns; /* what it last read, so that its clock never goes back */
    uintptr_t thread_pointer; /* of the program; while the thread runs, the CPU has it */

    /* What it waits for, see thread_wait_begin(). The lock of the bucket protects all but the
     * last two, and those change only on the CPU that the thread is on. The notice is for
     * anybody to set. */
    list_head_t wait_link;
    uint64_t wait_key;
    uint32_t wait_bits;
    uint32_t wait_bucket; /* the same as long as it waits, except for thread_wait_move() */
    thread_wait_kind_t wait_kind;
    bool wait_interrupted; /* thread_notify() ended this wait */
    bool wait_asleep;     /* it may be woken; before that, it may sleep for another reason */
    bool notice; /* the personality looks at the thread before it goes back to its program */
    uint32_t wait_number; /* of this wait, so that a late wake-up does not end another one */
    const void *wait_table; /* for a shared word, the capability that gives the right to wait */
    uint32_t wait_cap;
    uint64_t wait_holder;  /* for a lock, the thread that has it */
    bool wait_sure;        /* it has looked at the lock, so its priority counts for the holder */
    bool wait_given;       /* it is about to get the lock, so nothing else may end the wait */
    kstatus_t wait_status; /* what ended the wait for a lock */
    struct wait_set *wait_set; /* on its stack, while it waits for sources */

    /* Of the program's personality. Zero when the thread is created. */
#if THREAD_PERSONALITY_WORDS > 0
    uint64_t personality_data[THREAD_PERSONALITY_WORDS];
#endif

    struct {                /* on the monotonic clock, for sched_spread_new_thread() */
        uint64_t released;  /* could run from then on */
        uint64_t started;   /* entered the program, or 0 */
        uint64_t left;      /* went home for the kernel call that it is in, or 0 */
        bool sent;          /* was sent to another CPU before it started */
    } first_run;
    struct {                 /* waits that another CPU ended, see sched_note_wakeup() */
        uint32_t woken_by;   /* that CPU + 1, or 0 */
        uint32_t cpu;
        uint32_t count;
        uint64_t since;      /* tick of the first one */
        uint32_t join;       /* a CPU + 1 to go to when it leaves the kernel, or 0 */
    } turns;
    sched_usage_t usage;
};

#if defined(__cplusplus)
static_assert(sizeof(((bh_thread_t *)0)->numa_affinity.target_node) ==
                  sizeof(memory_node_id_t),
              "thread NUMA node storage must not truncate memory_node_id_t");
#else
_Static_assert(sizeof(((bh_thread_t *)0)->numa_affinity.target_node) ==
                   sizeof(memory_node_id_t),
               "thread NUMA node storage must not truncate memory_node_id_t");
#endif

kstatus_t thread_raise_fault(bh_thread_t *thread, thread_fault_t fault);
int sched_mark_thread_terminated(bh_thread_t *thread);
int sched_quarantine_thread(bh_thread_t *thread, uint32_t reason);

struct bh_process {
    uint64_t process_id;
    address_space_t* addr_space;
    address_space_t* old_space; /* of the program that this one replaced, until no CPU uses it */
    bh_thread_t* main_thread; /* its first thread, or NULL once that one is gone */
    uint32_t launch_event_cap; /* launcher's send handle that the process's own is derived from */
    uint32_t cpu_limit; /* CPUs that its launcher left to it and its children; 0 is all */
    struct mem_account *account; /* its memory and kernel objects, and the most of them */
    struct mem_account *starter; /* of the program that started it, which counts it */
    uint32_t priority_limit; /* highest priority that it may choose for itself */
#if defined(BHARAT_KMEM_ALLOCATOR_RT_POOL)
    uint8_t rt_part[MAX_CPUS]; /* of the reserved objects of a CPU, for mm/pmm/rt_pool.c. 0: none */
#endif
#if SCHED_HAS_BUDGETS
    uint8_t budget_on[MAX_CPUS]; /* its time budget on a CPU, for sched/sched_budget.c. 0: none */
#endif
    bool launching;          /* its launcher still works on it, so nobody may manage it yet */
    bool ending;             /* all its threads are to end, and it gets no new ones */
    uint32_t threads;        /* that exist. Only its home CPU changes this */
    uintptr_t entry_point;   /* where its first thread began */
    uint64_t first_thread_id;  /* stays when the thread is gone */
    int32_t first_thread_status; /* what that one said when it ended */
    uint32_t end_reason;     /* process_end_reason_t, valid once end_recorded is set */
    int32_t end_status;
    uint32_t end_recorded;   /* 1: a CPU writes the two above, 2: they are written */
    uint64_t exit_endpoint;  /* that is notified when the last thread is gone, or 0 */
    uint32_t thread_run_ns;  /* how long its threads run from their start to their end. 0: unknown */
    uint32_t thread_send_ns; /* how much later one starts that is sent to another CPU. 0: unknown */
    struct wait_source *exit_source; /* the same for who waits in the kernel, or NULL. Both
                                      * programs have the same home CPU, which changes it. */
    sched_usage_t ended_usage; /* of its threads that are gone */
    bool unattended;         /* nobody asks how it ended, so the kernel destroys it then */

    // Ownership and lookup metadata
    uint32_t home_core_id;
    uint32_t generation;

    // brk boundary tracking
    uintptr_t brk_start;
    uintptr_t brk_current;

    // Personality tagging for subsystems (e.g., Linux, Android, Windows)
    bh_process_personality_t personality;

    // Ops mapping syscalls/faults to personality specific behavior
    const struct personality_ops* personality_ops;

    // Capability-based security context would be linked here
    void* security_sandbox_ctx;

    // Personality-specific runtime context (e.g. Linux per-process FD table)
    void* personality_data;

    // Ownership tracking
    uint32_t owner_core_id;
    /* Names the program to others, and the incarnation of the service that it is (ADR-056).
     * Counts up and is never given to another program before the next boot, also if a launch
     * fails. fork() makes a program with its own, and exec() keeps it. */
    uint64_t object_id;
    /* The service that its launcher started it as, or 0. Only BH_BOOTSTRAP_OP_LAUNCH and
     * BH_PROCESS_OP_START set it, before the program runs, and nobody inherits it. */
    uint32_t service_id;
};

// Scheduler Core
void sched_init(void);
int sched_global_init(uint32_t core_count);
int sched_cpu_prepare(uint32_t cpu_id);
int sched_cpu_online(uint32_t cpu_id);
int sched_system_enable(void);

// Create process and main thread
/* process_create() is for the kernel, and sets the default memory limit and no others. */
bh_process_t* process_create(const char* name);
/* For a program that another one starts. It gets the limits of the account `starter`, but at
 * most a part of what there is, and counts as a process of that account. */
kstatus_t process_create_for(const char* name, struct mem_account* starter, bh_process_t** out);
/* For a copy of a program. It uses the account of that one, so all copies together have the
 * limits of one program. */
kstatus_t process_create_copy(const bh_process_t* original, bh_process_t** out);
/* Ends a process without threads, for good once this returns K_OK. If another CPU has not
 * confirmed yet that it stopped using something of it, the process keeps its slot and
 * memory, and sched_finish_ended_processes() tries again. */
kstatus_t process_destroy(bh_process_t* process);
void sched_finish_ended_processes(void);
/* True if this CPU owns the process at that address and it still has that id. */
bool process_is_here(const bh_process_t *process, uint64_t process_id);
/* The next process at home on this CPU that was not destroyed, or NULL. Start with *cursor = 0. */
bh_process_t *process_next(uint32_t *cursor);
/* The next thread of a process at home on this CPU, or NULL. Start with *cursor = 0. The
 * threads of a program have one home, but each may run on another CPU. */
bh_thread_t *process_next_thread(uint64_t process_id, uint32_t *cursor);
void sched_usage_add(sched_usage_t *sum, const sched_usage_t *more);
uint64_t sched_usage_time_us(const sched_usage_t *usage);
/* Of all threads that a process at home on this CPU has and had. What runs on another CPU was
 * charged there up to the last tick or switch. */
void process_usage(const bh_process_t *process, sched_usage_t *out);

/* A program with a time budget on a CPU runs there for at most budget_us in every period_us, all
 * its threads together, and then rests until the next period (sched/sched_budget.c).
 *
 * 1. sched_budget_reserve() on that CPU takes the share of it from what the launcher may give:
 *    the first program from what is promised to nobody, any other one from its own budget there.
 *    K_ERR_NO_RESOURCES: not so much is left, or SCHED_BUDGETS programs have a budget on the CPU.
 * 2. sched_budget_attach() on the home CPU of the program gives it that. Once for each CPU.
 * If the second step fails, sched_budget_give_back() undoes the first one, from any CPU.
 *
 * sched_end_period(): the calling thread has done the work of its program for this period, and
 * sleeps until the next one of the first CPU where it may compute and has a budget. From the first
 * such call on, a period that ends without one is a missed deadline. The next call then returns
 * K_ERR_TIMEOUT at once, because the work of the new period waits already. K_ERR_BAD_STATE: no
 * budget. Call with the kernel work at home.
 *
 * sched_budget_watch(), on the CPU of the budget: how many deadlines the program has missed, and
 * in how many periods it used up its budget, and its loans among these. endpoint is notified when one of them grows, or 0 to
 * leave that as it is. K_ERR_NOT_FOUND: the program has no budget there. */
#define SCHED_BUDGETS 7U
#define SCHED_BUDGET_PERIOD_MAX_US 10000000U
typedef struct {
    uint32_t missed;
    uint32_t used_up;
    uint32_t loans_used_up; /* a service had it at that time */
} sched_budget_counts_t;
#if SCHED_HAS_BUDGETS
kstatus_t sched_budget_reserve(const bh_process_t *launcher, uint64_t program_id,
                               uint32_t budget_us, uint32_t period_us, uint8_t *out);
kstatus_t sched_budget_attach(bh_process_t *program, uint32_t cpu, uint8_t which);
void sched_budget_give_back(uint32_t cpu, uint8_t which);
/* When it has no threads any more */
void sched_budget_end_program(bh_process_t *program);
kstatus_t sched_end_period(void);
kstatus_t sched_budget_watch(uint64_t program_id, uint64_t endpoint, sched_budget_counts_t *out);
#else
static inline kstatus_t sched_end_period(void) { return K_ERR_UNSUPPORTED; }
static inline kstatus_t sched_budget_watch(uint64_t program_id, uint64_t endpoint,
                                           sched_budget_counts_t *out) {
    (void)program_id; (void)endpoint; (void)out;
    return K_ERR_UNSUPPORTED;
}
static inline kstatus_t sched_budget_reserve(const bh_process_t *launcher, uint64_t program_id,
                                             uint32_t budget_us, uint32_t period_us, uint8_t *out) {
    (void)launcher; (void)program_id; (void)budget_us; (void)period_us; (void)out;
    return K_ERR_UNSUPPORTED;
}
static inline kstatus_t sched_budget_attach(bh_process_t *program, uint32_t cpu, uint8_t which) {
    (void)program; (void)cpu; (void)which;
    return K_ERR_UNSUPPORTED;
}
static inline void sched_budget_give_back(uint32_t cpu, uint8_t which) { (void)cpu; (void)which; }
static inline void sched_budget_end_program(bh_process_t *program) { (void)program; }
#endif

/* Time that the product keeps for the system on each CPU, BHARAT_SCHED_SYSTEM_BUDGET_US in every
 * BHARAT_SCHED_SYSTEM_PERIOD_US. The kernel and programs with a system priority and no budget use
 * it. Nobody can give it to a program, and once it is used up in a period, real-time programs with
 * a budget run before those programs. It counts only while a program has a budget on that CPU.
 * sched_system_time(): what such work used on a CPU, for tests and measurements. */
#if SCHED_HAS_BUDGETS && defined(BHARAT_SCHED_KEEPS_SYSTEM_TIME)
#define SCHED_KEEPS_SYSTEM_TIME 1
typedef struct {
    uint64_t steps;   /* of the clock */
    uint32_t used_up; /* in how many periods it wanted more */
} sched_system_time_t;
void sched_system_time(uint32_t cpu, sched_system_time_t *out);
#else
#define SCHED_KEEPS_SYSTEM_TIME 0
#endif

/* Where budgets are required, a thread that has a lock may use the priority of one that waits only
 * within its budget, or within BHARAT_SCHED_LOCK_BUDGET_US in every BHARAT_SCHED_SYSTEM_PERIOD_US,
 * which each CPU keeps for all such threads together. See sched_budget.c. */
#if SCHED_HAS_BUDGETS && defined(BHARAT_SCHED_BUDGET_REQUIRED)
#define SCHED_LIMITS_LENT 1
#else
#define SCHED_LIMITS_LENT 0
#endif

/* With BHARAT_SCHED_BUDGET_REQUIRED a thread of a program gets a real-time priority (8 to 23) only
 * if the program has a budget at its home, where its system calls run, and on each other CPU where
 * the thread may run and that takes such threads. Whoever sets a priority or an affinity for a program asks this
 * first. System priorities need none. Locks may still raise a thread for a while. */
#if SCHED_HAS_BUDGETS && defined(BHARAT_SCHED_BUDGET_REQUIRED)
bool sched_budget_permits(const bh_process_t *program, uint32_t cpus, uint32_t priority);
#else
static inline bool sched_budget_permits(const bh_process_t *program, uint32_t cpus,
                                        uint32_t priority) {
    (void)program; (void)cpus; (void)priority;
    return true;
}
#endif
/* Lets a thread run now that is better than the caller */
void sched_give_way(void);
#if SCHED_HAS_LOANS
/* The running thread works for this loan from now on, or for none with NULL */
void sched_loan_begin(const sched_loan_t *loan);
/* Who lends something to this thread has changed, so its CPU looks at it again. On whichever CPU. */
void sched_loans_changed(uint64_t tid);
/* Has the program a budget on any CPU? */
bool sched_has_budget(const bh_process_t *program);
#endif
#define SCHED_PRIORITY_WITHOUT_BUDGET 7U /* the highest one that needs none */

/* Lets a thread wait for another one of the same program, on any CPU:
 *   thread_wait_begin(), look whether there is still a reason to wait, and then
 *   thread_wait_finish() or thread_wait_cancel().
 * Looking may take a while. Who wakes the thread meanwhile is not missed. */
void thread_wait_begin(thread_wait_kind_t kind, uint64_t key, uint32_t bits);
/* The same for a word in memory that several programs may use. The caller has looked up the
 * capability cap_id in table on this CPU, and did not wait since. When that capability ends,
 * so does the wait. */
void thread_wait_begin_shared(uint64_t key, const void *table, uint32_t cap_id);
/* Ends the waits through a capability of this CPU, which can no longer be used */
void thread_wait_end_through(const void *table, uint32_t cap_id);
/* True if a thread waits through that capability */
bool thread_waits_through(const void *table, uint32_t cap_id);
/* True if somebody has woken the thread already, who counts on it */
bool thread_wait_cancel(void);
/* For a thread that has ended while it waited */
void thread_wait_forget(bh_thread_t *thread);
/* ticks: the longest time to wait, or THREAD_WAIT_FOREVER. K_OK, K_ERR_TIMEOUT, or
 * K_ERR_INTERRUPTED if thread_notify() ended the wait. */
kstatus_t thread_wait_finish(uint64_t ticks);
/* The same until a time of sched_sleep_until() */
kstatus_t thread_wait_finish_until(uint64_t time);
/* Wakes up to max threads of the program, or with NULL of any, that wait for this and share
 * one of the bits, the longest wait first, and returns how many. */
uint32_t thread_wake(const bh_process_t *process, thread_wait_kind_t kind, uint64_t key,
                     uint32_t bits, uint32_t max);
/* Lets up to max threads that wait for the word at from wait for the one at to instead. */
uint32_t thread_wait_move(const bh_process_t *process, uint64_t from, uint64_t to, uint32_t max);
/* Waits for a lock of the program: a word that says which thread holds it, and which only the
 * program and the calls below change. The priority of who waits counts for the holder as well,
 * see sched_pi.c. A new priority counts for that from the thread's next wait on. begin(), look at
 * the word, and then finish() or cancel(), as above.
 *
 * finish(): K_OK if the caller has the lock now, and the word says so. K_ERR_AGAIN if the lock was
 * released, K_ERR_BAD_STATE if the holder has ended, and K_ERR_INVALID_ARG if the holder waits for
 * the caller. cancel(): true if the wait has ended already, or is about to. Then call finish(). */
void thread_lock_wait_begin(uint64_t address, uint64_t holder);
kstatus_t thread_lock_wait_finish(uint64_t ticks);
bool thread_lock_wait_cancel(void);
/* For the holder that gives up the lock:
 * 1. choose() names the thread that gets it, or 0 if nobody waits.
 * 2. Write that thread into the word, or that the lock is free.
 * 3. give() lets the thread go on, with K_OK or an error. False if it has ended: choose again.
 *    release() lets all look again who came to wait since.
 * 4. released() takes back what the caller's priority was raised for this lock. */
uint64_t thread_lock_choose(const bh_process_t *process, uint64_t address);
bool thread_lock_give(const bh_process_t *process, uint64_t address, uint64_t tid,
                      kstatus_t status);
void thread_lock_release(const bh_process_t *process, uint64_t address);
void thread_lock_released(void);
/* For threads that have ended: one that others may wait for, and one that waited */
void thread_lock_holder_ended(const bh_process_t *process, uint64_t tid);
void thread_lock_waiter_ended(const bh_thread_t *thread);
/* The thread of the program with this sched_thread_number(), or 0. It may end at any time. */
uint64_t sched_find_thread_number(const bh_process_t *process, uint32_t number);
/* Has the personality look at a thread before it goes back to its program, wherever the thread
 * is. Ends its wait for a word or for sources. The caller makes sure that the thread cannot go
 * away meanwhile. */
void thread_notify(bh_thread_t *thread);
/* Ticks that last at least this long, whatever is left of the present one */
uint64_t sched_ticks_for_ns(uint64_t ns);

/* Sets the calling thread's pointer to its own data, which the program finds in a register.
 * K_ERR_UNSUPPORTED if programs set the register themselves, as on RISC-V. */
kstatus_t sched_set_thread_pointer(uintptr_t value);
/* The same for a thread that has not run yet */
kstatus_t sched_give_thread_pointer(bh_thread_t *thread, uintptr_t value);
/* What the calling thread has there now */
uintptr_t sched_thread_pointer(void);
/* One bit for each CPU that is in use and that the thread may run on */
uint32_t sched_allowed_cpus(const bh_thread_t *thread);

/* Ends all threads of a program except the caller, which has to end itself if it is one of
 * them. Call it on the home CPU of the program. Threads that run elsewhere end a little
 * later, and process_destroy() is refused until then. On failure the home CPU tries again. */
kstatus_t process_end_threads(bh_process_t *process);
/* The same for one thread, which is not the calling one */
kstatus_t process_end_thread(bh_thread_t *thread);
/* Frees process->old_space. K_ERR_BUSY while a CPU may still use it. */
kstatus_t process_free_old_space(bh_process_t *process);

typedef enum {
  PROCESS_RUNS = 0,
  PROCESS_EXITED,     /* status is from process_exit(), or from the end of its first thread */
  PROCESS_FAULTED,    /* status is a thread_fault_t */
  PROCESS_TERMINATED, /* by somebody else */
} process_end_reason_t;

/* Remembers why a program ends. The first reason stays. Any CPU may call it, for a program
 * that cannot go away meanwhile. */
void process_record_end(bh_process_t *process, process_end_reason_t reason, int32_t status);
/* PROCESS_RUNS until the last thread is gone. Call it on the home CPU of the program. */
process_end_reason_t process_ended_by(const bh_process_t *process, int32_t *status);
bh_thread_t* thread_create(bh_process_t* parent, void (*entry_point)(void));
bh_thread_t* thread_create_detached(bh_process_t* parent, void (*entry_point)(void));
bh_thread_t *thread_create_detached_arg(bh_process_t *parent, void (*entry_point)(void *), const arch_user_entry_t *arg_data);

kstatus_t thread_destroy(bh_thread_t* thread);

// Current Context Helpers
bh_process_t* sched_current_process(void);
address_space_t* sched_current_aspace(void);
struct capability_table* sched_current_cap_table(void);

// Wait Queues
void sched_wait_queue_init(wait_queue_t* queue);
void sched_wait_queue_enqueue(wait_queue_t* queue, bh_thread_t* thread);
bh_thread_t* sched_wait_queue_dequeue(wait_queue_t* queue);

// Wait Queue State
void sched_block(void);

// L0 layer access (for testing)
bh_thread_t *sched_pick_next_ready_l0(uint32_t core_id);

// Context Switching
void bh_thread_yield(void);
void sched_on_timer_tick(void);
void sched_on_timer_event(void); /* the timer came before the next tick, see hal_timer_set_event() */
void sched_note_irq_origin(bool from_kernel);
/* What the idle thread does. The boot context of each CPU ends here, as that thread. */
void sched_idle_loop(void) __attribute__((noreturn));

/*
 * A program may run on any CPU, but its CSpace and its address space belong to the
 * CPU that created it. A trap from the program therefore first takes the thread home,
 * and the return lets it go where its placement allows. Other threads are unaffected.
 */
/* Fails if the home CPU does not answer. The trap must then not be served. */
kstatus_t sched_begin_kernel_work(void);
/* The same for work that uses nothing its home owns: the thread stays on this CPU. The
 * work may still go home in the middle with sched_begin_kernel_work(). */
void sched_begin_kernel_work_here(void);
void sched_end_kernel_work(void);
/* True during such work on a CPU that is not the home of the program. */
bool sched_kernel_work_is_away(void);
/* Moves the calling program's thread to cpu, in the middle of its kernel work, to use
 * what that CPU owns. Meanwhile it must not touch what its home owns, such as its own
 * CSpace, nor hold a lock across the call. It ends the visit by visiting its home. A
 * thread that is terminated meanwhile first completes its kernel work, so that nothing
 * is left half done on another CPU.
 * Fails, on the CPU where it was, if cpu does not answer. The way home does not fail:
 * the thread sleeps until its home answers, because it can do nothing without it. */
kstatus_t sched_visit_cpu(uint32_t cpu);
/* From now on the calling thread, which is at home, ends only when its kernel work does, so that
 * it can give back what it holds. It has to look at terminate_pending and process->ending. */
void sched_finish_kernel_work_first(void);
/* Around long kernel work of the calling thread, such as the start or the end of a program. In it
 * the thread ends only when the work is complete, as above. begin returns what end needs, so such
 * work may be part of other such work. */
uint32_t sched_begin_long_work(void);
void sched_end_long_work(uint32_t begun);
/* Between two steps of such work: a thread that is more urgent runs now, and the caller goes on
 * afterwards on the same CPU. A real-time program with a time budget there is more urgent than
 * such work of any priority, unless the caller has a budget itself. Outside such work it does
 * nothing. The caller holds no lock, and others may change what it does not own. */
void sched_pause_long_work(void);
/* Ends the calling thread, also after the above */
void sched_leave_kernel_work_and_end(void) __attribute__((noreturn));

/* True if cpu has not served requests from other CPUs for some seconds. Do not start
 * anything that needs it. It may still run, so what it owns or uses must not be reused. */
bool sched_cpu_is_silent(uint32_t cpu);

/* Restricts a program's thread to the CPUs in mask; a priority of 0 keeps the present
 * one. Call it on the thread's home CPU. */
kstatus_t sched_place_thread(bh_thread_t *thread, uint32_t mask, uint32_t priority);

/* The home for a program whose launcher names none: this CPU if threads of the priority may run
 * here, otherwise the next one where they may, among those in mask (0 for all). At a home where
 * they may not run they would travel there and back for nearly every system call. */
uint32_t sched_choose_home(uint32_t mask, uint32_t priority);
/* Whether the CPU's partition takes programs of this priority */
bool sched_cpu_runs(uint32_t cpu, uint32_t priority);

/* Lets a thread that was just enqueued here for the first time start on a CPU with less to do,
 * if it may run there. */
void sched_spread_new_thread(bh_thread_t *thread);
/* For the calling thread: it enters its program, and it ends by itself, at home */
void sched_note_thread_start(void);
void sched_note_thread_end(void);

/* Start the tick on the calling CPU, which runs as its idle thread, and let its
 * runqueue run. Returns nonzero when the architecture has no tick. */
int sched_start_local(uint32_t tick_hz);
bh_thread_t* sched_current_thread(void);
/* True for real-time and system threads: neither idle nor of background priority */
bool sched_is_above_background(const bh_thread_t *thread);
/* True for real-time threads, by their own priority and not by an inherited one: above background
 * and below system */
bool sched_is_real_time(const bh_thread_t *thread);
uint64_t sched_get_ticks(void);
/* How many ticks an online CPU has not idled, and how many it has in a second */
void sched_read_cpu_time(uint32_t core, uint32_t *busy_ticks, uint32_t *tick_hz);
void sched_set_policy(sched_policy_t policy);
sched_policy_t sched_get_policy(void);
void sched_reschedule(void);
bh_thread_t* sched_current(void);
int sched_enqueue(bh_thread_t* thread, uint32_t core_id);
/* For a new thread of this CPU that is to start later. The scheduler takes all it needs for
 * the thread now, so that a start from another CPU cannot fail over there. */
kstatus_t sched_prepare(bh_thread_t *thread);
/* Starts such a thread, from any CPU. */
kstatus_t sched_start_prepared(const bh_thread_t *thread);
/* In ticks of this CPU, whose length the board decides. sched_ticks_for_ns() for a time. */
void sched_sleep(uint64_t ticks);
/* Until a value of the counter, and not only to the tick after it. THREAD_WAIT_FOREVER never comes.
 * Somebody may wake the thread before. */
void sched_sleep_until(uint64_t time);
/* The time for sched_sleep_until() at which bh_ktime_now() has reached this */
uint64_t sched_time_at_ns(uint64_t ns);
/* The time of the tick that is so many after the last one, as sched_sleep() counts */
uint64_t sched_time_after_ticks(uint64_t ticks);
bh_thread_t *sched_find_thread_by_id(uint64_t tid);
int sched_wake_tid(uint64_t tid);
int sched_wake_tid_with_priority(uint64_t tid, uint32_t priority);

void sched_wakeup(bh_thread_t *thread);

/* What the handler of an interrupt cannot do itself, because the code that it interrupted may
 * hold any lock. run() is called on the same CPU as soon as it holds none, with interrupts off.
 * It may take locks and wake threads. */
typedef struct sched_irq_work {
    void (*run)(struct sched_irq_work *work);
    struct sched_irq_work *next; /* these two belong to the scheduler, and start as zero */
    bool queued;
} sched_irq_work_t;

/* Only from the handler of an interrupt or with interrupts off, and always on the same CPU. Work
 * that has not run yet runs once. */
void sched_irq_work_add(sched_irq_work_t *work);
void sched_wakeup_with_priority(bh_thread_t *thread, uint32_t wakeup_priority);

// AI governor integration helpers
int sched_set_thread_priority(uint64_t tid, uint32_t new_priority);
int sched_set_thread_preferred_node(uint64_t tid, uint8_t node_id);
int sched_ai_apply_suggestion(const ai_suggestion_t* suggestion);
int sched_enqueue_ai_suggestion(const ai_suggestion_t* suggestion);
int sched_migrate_task(bh_thread_t *thread, uint32_t new_node);
int sched_migrate_tid(uint64_t tid, uint32_t target_cpu);
int sched_set_priority(uint64_t tid, uint32_t priority);
int sched_set_affinity(uint64_t tid, uint32_t mask);
kstatus_t sched_terminate_tid(uint64_t tid);
int sched_quarantine_tid(uint64_t tid, uint32_t reason);
int sched_throttle_core(uint32_t core_id);

// Cross-core remote handoff
int sched_request_handoff_tid(uint64_t tid, uint32_t target_cpu, uint32_t auth_token);
kstatus_t sched_get_thread_snapshot(uint64_t tid, sched_thread_snapshot_t *out);

// RT Scheduler Admissions
int sched_admission_edf(bh_thread_t* thread, uint64_t wcet_ticks, uint64_t period_ticks, uint64_t deadline_ticks);
int sched_admission_rms(bh_thread_t* thread, uint64_t wcet_ticks, uint64_t period_ticks);

int sched_set_constraints(uint64_t tid, const bh_exec_constraints_k_t *c);
int sched_get_constraints(uint64_t tid, bh_exec_constraints_k_t *c);
bool sched_thread_exists(uint64_t tid);

// System-call style entry points used by trap/syscall layer
kstatus_t sched_sys_thread_create(bh_process_t* parent, void (*entry_point)(void), uint64_t* out_tid);
kstatus_t sched_sys_thread_destroy(uint64_t tid);
int sched_sys_sleep(uint64_t ticks);
int sched_sys_set_priority(uint64_t tid, uint32_t new_priority);
int sched_sys_set_affinity(uint64_t tid, uint32_t affinity_mask);
kstatus_t sched_sys_intent_set(uint64_t tid, const void* intent);
kstatus_t sched_sys_intent_get(uint64_t tid, void* intent);

// Priority Inheritance support

// Multikernel IPC integration stub
void sched_notify_ipc_ready(uint32_t core_id, uint32_t msg_type);

#ifdef Profile_RTOS
// Tickless operation for Hard-RT OpenRAN
void sched_disable_tick_for_core(uint32_t core_id);
#endif

sched_rq_t *sched_local_rq(void);
void sched_assert_local_rq(sched_rq_t *rq);
kstatus_t sched_remote_submit(uint32_t target_cpu, const sched_remote_cmd_t *cmd);
void sched_remote_cmd_release(sched_remote_cmd_t *cmd);

kstatus_t sched_cmd_ring_init(sched_cmd_ring_t *q, sched_cmd_slot_t *slots, uint32_t capacity);
kstatus_t sched_cmd_ring_push(sched_cmd_ring_t *q, const sched_remote_cmd_envelope_t *value);
kstatus_t sched_cmd_ring_pop(sched_cmd_ring_t *q, sched_remote_cmd_envelope_t *out_value);
bool sched_cmd_ring_empty(const sched_cmd_ring_t *q);

kstatus_t sched_read_load_snapshot(uint32_t cpu, sched_load_snapshot_t *out);
bool sched_read_isolated_snapshot(uint32_t cpu);
void sched_remote_cmd_poll_timeouts(void);

#endif // BHARAT_SCHED_H
