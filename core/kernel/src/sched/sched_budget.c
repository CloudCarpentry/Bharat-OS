#include "sched_internal.h"

#if SCHED_HAS_BUDGETS

#include "hal/hal_timer.h"
#include "ipc_endpoint.h"
#include "sched/sched_invariants.h"
#if defined(BHARAT_RESPONSE_BENCHMARK)
#include "hold_times.h"
#endif

/*
 * Time budgets. A program with one may use a CPU for so much time in every period, all its threads
 * there together. When it has used that up, they rest until the next period. Priorities decide as
 * always among those that do not rest.
 *
 * Only the CPU itself reads and changes its budgets. Other CPUs only set a bit in `over` when a
 * program has ended, and the CPU then takes back what it gave.
 *
 * A program with work in every period says when that is done, and sleeps until the next one. From
 * its first such call on, a period that ends without one is a missed deadline.
 *
 * Budget 0 stands for the time that is promised to nobody.
 *
 * A product can keep time for the system on each CPU. No program gets that as a budget, so work of
 * the system without one goes on whatever the programs do. In each period such work comes first,
 * as its priority says, until it has used that time. Then real-time programs with a budget run
 * before it, until the next period. It never rests, because it may use what they leave.
 *
 * Where budgets are required, a thread that has a lock and got its priority from one that waits
 * could still run without a limit, or rest with the lock. It then uses the time that the product
 * keeps for locks on this CPU, all such threads together. Without a budget here it has that
 * priority only as long as there is such time, and otherwise its own.
 *
 * With BHARAT_IPC_CALLER_PAYS, a service that has a request of a program with a budget here uses that
 * budget instead of its own time, and has at least the priority of the caller. When the budget is used
 * up, both rest until the next period, and the service goes on as if nobody had asked. So it never has
 * the priority without the time. The loan is over when the caller waits no more. If several lend
 * something, the first one with time pays, and the most urgent of those with time gives the priority.
 */
#define SLOTS (SCHED_BUDGETS + 1U)
#define WHOLE_CPU 1000000000U /* shares are in billionths of a CPU */
#define NONE 0U
#define SHARE_OF(budget_us, period_us)                                                             \
    ((uint32_t)(((uint64_t)(budget_us) * WHOLE_CPU + (period_us) - 1U) / (period_us)))

typedef struct {
    bool used;
    bool resting;
    bool periodic;      /* it says when its work is done */
    bool done;          /* for this period */
    bool late;          /* it still does the work of a period that is over */
#if SCHED_HAS_LOANS
    bool lends;         /* a thread of a service may work for it */
#endif
    uint8_t giver;      /* whose share its own came from */
    uint32_t share;     /* of the CPU, without what it gave to others */
    uint32_t period_us;
    uint64_t period;    /* the rest is in steps of the clock */
    uint64_t next;      /* start of the next period */
    int64_t full;       /* what each period brings */
    int64_t left;       /* below 0 if it ran for longer, which the next period pays */
    list_head_t waiting; /* threads that could run, first the one that came last */
    uint64_t program_id;
    uint32_t missed;    /* deadlines */
    uint32_t used_up;   /* in how many periods it had to rest */
#if SCHED_HAS_LOANS
    uint32_t loans_used_up; /* how many of these because of a service */
#endif
} budget_t;

/* Who wants to know when one of the last two changes. A queue holds the first member, so this stays
 * when the budget gets another program. */
typedef struct {
    sched_irq_work_t work;
    uint64_t endpoint; /* 0: nobody */
} watcher_t;

#if SCHED_KEEPS_SYSTEM_TIME || SCHED_LIMITS_LENT
/* Time that a CPU keeps, in periods of BHARAT_SCHED_SYSTEM_PERIOD_US */
typedef struct {
    uint64_t period;
    uint64_t next; /* start of the next period */
    int64_t full;  /* 0: this CPU keeps nothing */
    int64_t left;
    bool started;
    bool used_up;  /* in this period */
} kept_time_t;

/* Returns whether there is time again after it was used up */
static __attribute__((noinline)) bool renew(kept_time_t *kept, uint64_t now) {
    if (kept->full == 0 || now < kept->next) return false;
    const uint64_t periods = 1U + (now - kept->next) / kept->period;
    kept->next += periods * kept->period;
    kept->left = periods > 1U ? kept->full : kept->left + kept->full;
    if (kept->left > kept->full) kept->left = kept->full;
    if (!kept->used_up || kept->left <= 0) return false;
    kept->used_up = false;
    return true;
}

static __attribute__((noinline)) void start(kept_time_t *kept, uint32_t us) {
    const uint64_t freq = hal_timer_read_freq();
    const uint64_t period = (uint64_t)BHARAT_SCHED_SYSTEM_PERIOD_US * freq / 1000000U;
    const int64_t full = (int64_t)((uint64_t)us * freq / 1000000U);
    *kept = (kept_time_t){.period = period, .full = full, .left = full, .started = true,
                          .next = hal_timer_read_counter() + period};
}

/* The last number is for all CPUs from there on */
#define OF_CPU(list, cpu)                                                                          \
    (list)[(cpu) < sizeof(list) / sizeof((list)[0]) ? (cpu) : sizeof(list) / sizeof((list)[0]) - 1U]
#endif

#if SCHED_KEEPS_SYSTEM_TIME
static const uint32_t g_system_us[] = {BHARAT_SCHED_SYSTEM_BUDGET_US};
#endif
#if SCHED_LIMITS_LENT
static const uint32_t g_lock_us[] = {BHARAT_SCHED_LOCK_BUDGET_US};
#endif

/*
 * The timer of the CPU interrupts when the time of the running thread is used up and when a period
 * starts, so budgets do not wait for a tick. There are so few of them that the first one is found by
 * looking at all, and only when a period has started. If an interrupt is lost, the next tick does
 * its work. One that comes too early changes nothing and sets the timer again.
 */
typedef struct {
    uint32_t over; /* set by any CPU: these budgets have no program any more */
    uint32_t used; /* how many programs have one */
    uint64_t starts; /* the first period to start, or earlier */
    budget_t of[SLOTS];
    watcher_t watchers[SLOTS];
#if SCHED_KEEPS_SYSTEM_TIME
    kept_time_t system; /* when it is used up, programs with a budget come first */
    sched_system_time_t system_sum;
#endif
#if SCHED_LIMITS_LENT
    kept_time_t lock;
#endif
#if SCHED_HAS_LOANS
    bool loans_changed; /* a budget that lends has time again, or is gone */
#endif
} __attribute__((aligned(64))) cpu_budgets_t;

static cpu_budgets_t g_budgets[MAX_CPUS];

#if SCHED_HAS_LOANS
/* The budget of a program here, used up or not. Another program may have got the place of one that
 * ended, and a thread that works for it may have come from another CPU. */
static uint32_t budget_with_id(uint64_t program_id, uint32_t cpu) {
    for (uint32_t i = 1U; i < SLOTS; ++i) {
        const budget_t *budget = &g_budgets[cpu].of[i];
        if (budget->used && budget->program_id == program_id) return i;
    }
    return NONE;
}
#endif

/* Who pays for the thread: the caller that it works for, if that one has time, or its own program */
static uint32_t budget_of(const bh_thread_t *thread, uint32_t cpu) {
#if SCHED_HAS_LOANS
    if (thread && thread->payer.link.number != 0U) {
        const uint32_t lender = budget_with_id(thread->payer.program_id, cpu);
        if (lender != NONE && !g_budgets[cpu].of[lender].resting) return lender;
    }
#endif
    const bh_process_t *process = thread ? thread->process : NULL;
    return process ? __atomic_load_n(&process->budget_on[cpu], __ATOMIC_ACQUIRE) : NONE;
}

#if SCHED_KEEPS_SYSTEM_TIME
/* Threads of the kernel itself, and of programs with a system priority and no budget here */
static bool is_system_work(const bh_thread_t *thread, uint32_t cpu) {
    return thread->first_user_entry_valid == 0U ||
           (thread->priority >= SCHED_PRIORITY_SYSTEM_MIN && budget_of(thread, cpu) == NONE);
}

static void charge_system(sched_rq_t *rq, uint32_t cpu, uint64_t steps) {
    kept_time_t *system = &g_budgets[cpu].system;
    if (system->full == 0 || g_budgets[cpu].used == 0U || rq->current_thread == NULL ||
        rq->current_thread == rq->idle_thread || !is_system_work(rq->current_thread, cpu)) return;
    g_budgets[cpu].system_sum.steps += steps;
    if (system->used_up) return; /* what the programs leave costs nothing */
    system->left -= (int64_t)steps;
    if (system->left > 0) return;
    system->used_up = true;
    g_budgets[cpu].system_sum.used_up++;
    rq->ready_added = true; /* somebody who waits may now be better */
}

/* Does this waiting or running thread let real-time programs with a budget go first? */
static bool gives_way(const bh_thread_t *thread, uint32_t cpu) {
    return thread->paused || (g_budgets[cpu].system.used_up && thread->first_user_entry_valid != 0U &&
                              is_system_work(thread, cpu));
}

static bool somebody_gives_way(const sched_rq_t *rq, uint32_t cpu) {
    return rq->paused_work != 0U || g_budgets[cpu].system.used_up;
}

void sched_system_time(uint32_t cpu, sched_system_time_t *out) { *out = g_budgets[cpu].system_sum; }
#else
static void charge_system(sched_rq_t *rq, uint32_t cpu, uint64_t steps) {
    (void)rq; (void)cpu; (void)steps;
}
static bool gives_way(const bh_thread_t *thread, uint32_t cpu) { (void)cpu; return thread->paused; }
static bool somebody_gives_way(const sched_rq_t *rq, uint32_t cpu) {
    (void)cpu;
    return rq->paused_work != 0U;
}
#endif

static bool is_real_time_level(uint32_t priority) {
    return priority > SCHED_PRIORITY_BACKGROUND_MAX && priority < SCHED_PRIORITY_SYSTEM_MIN;
}

#if SCHED_LIMITS_LENT
static __attribute__((noinline)) bool has_lock_time(uint32_t cpu) {
    kept_time_t *lock = &g_budgets[cpu].lock;
    if (!lock->started) start(lock, OF_CPU(g_lock_us, cpu));
    return lock->full != 0 && !lock->used_up;
}

/* Has it a real-time priority only because a more urgent thread waits for it? */
static bool is_lent(const bh_thread_t *thread) {
    return thread && thread->first_user_entry_valid != 0U && thread->priority > thread->base_priority &&
           is_real_time_level(thread->priority);
}

static __attribute__((noinline)) bool lent_uses_lock_time(const bh_thread_t *thread, uint32_t cpu) {
    if (!is_lent(thread)) return false;
    const uint32_t which = budget_of(thread, cpu);
    return (which == NONE || g_budgets[cpu].of[which].resting) && has_lock_time(cpu);
}

static bool uses_lock_time(const bh_thread_t *thread, uint32_t cpu) {
    return thread && thread->priority > thread->base_priority && lent_uses_lock_time(thread, cpu);
}

static void settle_lent(bh_thread_t *thread, uint32_t cpu) {
    if (thread->first_user_entry_valid == 0U || budget_of(thread, cpu) != NONE) return;
    const uint32_t raise = __atomic_load_n(&thread->lock_raise, __ATOMIC_ACQUIRE);
    if (raise > thread->priority) thread->priority = raise;
    if (is_lent(thread) && !has_lock_time(cpu)) thread->priority = thread->base_priority;
}
#else
static bool is_lent(const bh_thread_t *thread) { (void)thread; return false; }
static bool uses_lock_time(const bh_thread_t *thread, uint32_t cpu) { (void)thread; (void)cpu; return false; }
#endif

#if SCHED_HAS_LOANS
static void settle_loan(bh_thread_t *thread, uint32_t cpu) {
    if (__atomic_load_n(&thread->offered_loan.link.number, __ATOMIC_ACQUIRE) != 0U) {
        thread->loan = thread->offered_loan;
        __atomic_store_n(&thread->offered_loan.link.number, 0U, __ATOMIC_RELAXED);
    }
    if (thread->loan.link.number == 0U && thread->ipc_serves.number == 0U && !thread->raised_by_loan) return;
    if (!ipc_endpoint_loan_counts(thread->loan.link)) thread->loan.link.number = 0U;
    sched_lender_t lenders[SCHED_LENDERS_MAX];
    const uint32_t count = ipc_endpoint_lenders(thread, lenders);
    uint32_t lent = 0U;
    thread->payer.link.number = 0U;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t which = budget_with_id(lenders[i].program_id, cpu);
        if (which == NONE) continue;
        budget_t *budget = &g_budgets[cpu].of[which];
        budget->lends = true;
        if (budget->resting) continue;
        if (thread->payer.link.number == 0U) thread->payer = lenders[i];
        if (lenders[i].priority > lent) lent = lenders[i].priority;
    }
    const uint32_t raise = __atomic_load_n(&thread->lock_raise, __ATOMIC_ACQUIRE);
    const uint32_t own = raise > thread->base_priority ? raise : thread->base_priority;
    const bool was_raised = thread->raised_by_loan;
    thread->raised_by_loan = lent > own;
    if (lent > own) thread->priority = lent;
    else if (was_raised) thread->priority = own;
}
#else
static void settle_loan(bh_thread_t *thread, uint32_t cpu) { (void)thread; (void)cpu; }
#endif

#if SCHED_LIMITS_LENT || SCHED_HAS_LOANS
void sched_budget_settle_priority(bh_thread_t *thread) {
    const uint32_t cpu = hal_cpu_get_id();
    settle_loan(thread, cpu);
#if SCHED_LIMITS_LENT
    settle_lent(thread, cpu);
#endif
}
#endif

static sched_entity_t *entity_at(list_head_t *node) {
    return (sched_entity_t *)(void *)((char *)node - offsetof(sched_entity_t, run_node));
}

static void put_ready(sched_rq_t *rq, sched_entity_t *entity) {
    list_add(&entity->run_node, &rq->ready_queue[entity->priority]);
    sched_ready_bitmap_set(rq, entity->priority);
    entity->is_on_runqueue = SCHED_ON_READY_QUEUE;
    rq->runnable_count++;
    rq->ready_added = true;
}

static void put_to_rest(budget_t *budget, sched_entity_t *entity) {
    list_add(&entity->run_node, &budget->waiting);
    entity->is_on_runqueue = SCHED_ON_REST;
}

static void notify_watcher(sched_irq_work_t *work) {
    const uint64_t endpoint = ((watcher_t *)work)->endpoint;
    if (endpoint != 0U) ipc_endpoint_notify(endpoint); /* nothing if it was closed */
}

/* Later, because this may be in the middle of a choice who runs next */
static void tell_watcher(uint32_t cpu, uint32_t which) {
    watcher_t *watcher = &g_budgets[cpu].watchers[which];
    if (watcher->endpoint == 0U) return;
    watcher->work.run = notify_watcher;
    sched_irq_work_add(&watcher->work);
}

#if SCHED_LIMITS_LENT || SCHED_HAS_LOANS
static void settle_all(sched_rq_t *rq, uint32_t cpu);
#endif

/* Once in a period, and at most as many steps as threads can run on this CPU */
static void begin_rest(sched_rq_t *rq, uint32_t cpu, uint32_t which) {
    budget_t *budget = &g_budgets[cpu].of[which];
    budget->resting = true;
    budget->used_up++;
#if SCHED_HAS_LOANS
    const bh_thread_t *last = rq->current_thread;
    if (last && last->payer.link.number != 0U && last->payer.program_id == budget->program_id)
        budget->loans_used_up++;
#endif
    tell_watcher(cpu, which);
    for (uint32_t ready = rq->ready_bitmap; ready != 0U; ready &= ready - 1U) {
        const uint32_t priority = (uint32_t)__builtin_ctz(ready);
        list_head_t *head = &rq->ready_queue[priority];
        for (list_head_t *node = head->prev; node != head;) { /* the first in the queue first */
            sched_entity_t *entity = entity_at(node);
            node = node->prev;
            const bh_thread_t *thread = sched_find_thread_by_id(entity->tid);
            if (budget_of(thread, cpu) != which || uses_lock_time(thread, cpu)) continue;
            list_del(&entity->run_node);
            rq->runnable_count--;
            put_to_rest(budget, entity);
        }
        sched_ready_bitmap_clear_if_empty(rq, priority);
    }
#if SCHED_HAS_LOANS
    if (budget->lends) settle_all(rq, cpu);
#endif
}

static void end_rest(sched_rq_t *rq, budget_t *budget) {
    budget->resting = false;
    while (!list_empty(&budget->waiting)) {
        sched_entity_t *entity = entity_at(budget->waiting.prev);
        list_del(&entity->run_node);
        put_ready(rq, entity);
    }
}

#if SCHED_LIMITS_LENT || SCHED_HAS_LOANS
/* Takes the thread out of the ready queue and puts it back with the priority that it has now */
static void put_again(sched_rq_t *rq, sched_entity_t *entity, uint32_t priority) {
    const uint32_t before = entity->priority;
    list_del(&entity->run_node);
    sched_ready_bitmap_clear_if_empty(rq, before);
    rq->runnable_count--;
    entity->priority = priority;
    put_ready(rq, entity);
}

/* After the lock time or a budget that lends was used up, or is there again. At most as many steps
 * as threads can run on this CPU, and at most twice in a period. */
static __attribute__((noinline)) void settle_all(sched_rq_t *rq, uint32_t cpu) {
    cpu_budgets_t *budgets = &g_budgets[cpu];
#if SCHED_HAS_LOANS
    budgets->loans_changed = false;
    /* Those that still have a loan set it again, now or when they wake */
    for (uint32_t i = 1U; i < SLOTS; ++i) budgets->of[i].lends = false;
#endif
    for (uint32_t ready = rq->ready_bitmap; ready != 0U; ready &= ready - 1U) {
        const uint32_t priority = (uint32_t)__builtin_ctz(ready);
        list_head_t *head = &rq->ready_queue[priority];
        for (list_head_t *node = head->prev; node != head;) {
            sched_entity_t *entity = entity_at(node);
            node = node->prev;
            bh_thread_t *thread = sched_find_thread_by_id(entity->tid);
            if (!thread) continue;
            sched_budget_settle_priority(thread);
            const uint32_t which = budget_of(thread, cpu);
            if (thread->priority != priority) {
                put_again(rq, entity, thread->priority);
            } else if (which != NONE && budgets->of[which].resting && !uses_lock_time(thread, cpu)) {
                list_del(&entity->run_node);
                rq->runnable_count--;
                put_to_rest(&budgets->of[which], entity);
            }
        }
        sched_ready_bitmap_clear_if_empty(rq, priority);
    }
    for (uint32_t i = 1U; i < SLOTS; ++i) {
        list_head_t *head = &budgets->of[i].waiting;
        if (!budgets->of[i].resting) continue;
        for (list_head_t *node = head->prev; node != head;) {
            sched_entity_t *entity = entity_at(node);
            node = node->prev;
            bh_thread_t *thread = sched_find_thread_by_id(entity->tid);
#if SCHED_HAS_LOANS
            if (!thread) continue;
            sched_budget_settle_priority(thread);
            entity->priority = thread->priority;
            if (sched_budget_rests(thread)) continue;
#else
            if (!uses_lock_time(thread, cpu)) continue;
#endif
            list_del(&entity->run_node);
            put_ready(rq, entity);
        }
    }
    if (rq->current_thread) sched_budget_settle_priority(rq->current_thread);
    rq->ready_added = true;
}
#endif

#if SCHED_LIMITS_LENT
static void charge_lock(sched_rq_t *rq, uint32_t cpu, uint64_t steps) {
    kept_time_t *lock = &g_budgets[cpu].lock;
    lock->left -= (int64_t)steps;
    if (lock->left > 0) return;
    lock->used_up = true;
    settle_all(rq, cpu);
}
#endif

static void set_full(budget_t *budget) {
    const uint64_t us = (uint64_t)budget->share * budget->period_us / WHOLE_CPU;
    budget->full = (int64_t)(us * hal_timer_read_freq() / 1000000U);
    if (budget->left > budget->full) budget->left = budget->full;
}

static void give_share(budget_t *from, budget_t *to, uint32_t share) {
    from->share -= share;
    to->share += share;
    set_full(from);
    set_full(to);
}

static void take_back(sched_rq_t *rq, cpu_budgets_t *budgets) {
    if (__atomic_load_n(&budgets->over, __ATOMIC_RELAXED) == 0U) return;
    const uint32_t over = __atomic_exchange_n(&budgets->over, 0U, __ATOMIC_ACQUIRE);
    for (uint32_t i = 1U; i < SLOTS; ++i) {
        if ((over & (1U << i)) == 0U) continue;
        budget_t *budget = &budgets->of[i];
        end_rest(rq, budget); /* nobody waits there, because the program is gone */
        give_share(budget, &budgets->of[budget->giver], budget->share);
        /* What it gave to others does not come back to it */
        for (uint32_t k = 1U; k < SLOTS; ++k) {
            if (budgets->of[k].giver == i) budgets->of[k].giver = budget->giver;
        }
        budget->used = false;
#if SCHED_HAS_LOANS
        budgets->loans_changed |= budget->lends;
#endif
        budgets->watchers[i].endpoint = 0U;
        budgets->used--;
    }
}

bool sched_budget_rests(const bh_thread_t *thread) {
    const uint32_t cpu = hal_cpu_get_id();
    const uint32_t which = budget_of(thread, cpu);
    return which != NONE && g_budgets[cpu].of[which].resting && !uses_lock_time(thread, cpu);
}

bool sched_budget_makes_wait(const bh_thread_t *thread, sched_entity_t *entity) {
    if (!sched_budget_rests(thread)) return false;
    const uint32_t cpu = hal_cpu_get_id();
    put_to_rest(&g_budgets[cpu].of[budget_of(thread, cpu)], entity);
    return true;
}

static void charge(sched_rq_t *rq, uint64_t steps, uint32_t cpu) {
#if SCHED_LIMITS_LENT
    if (uses_lock_time(rq->current_thread, cpu)) {
        charge_lock(rq, cpu, steps);
        return;
    }
#endif
    const uint32_t which = budget_of(rq->current_thread, cpu);
    if (which == NONE) {
        charge_system(rq, cpu, steps);
        return;
    }
    budget_t *budget = &g_budgets[cpu].of[which];
    budget->left -= (int64_t)steps;
    if (budget->left <= 0 && !budget->resting) begin_rest(rq, cpu, which);
}

void sched_budget_charge(sched_rq_t *rq, uint64_t steps) {
    charge(rq, steps, hal_cpu_get_id());
#if SCHED_HAS_LOANS
    bh_thread_t *thread = rq->current_thread;
    if (thread && thread->payer.link.number != 0U && !ipc_endpoint_loan_counts(thread->payer.link)) {
        sched_budget_settle_priority(thread);
        rq->ready_added = true; /* somebody who waits may now be better */
    }
#endif
}

#if SCHED_HAS_LOANS
void sched_loan_begin(const sched_loan_t *loan) {
    bh_thread_t *thread = sched_current_thread();
    hal_irq_state_t irq_state = hal_irq_save_disable();
    sched_rq_t *rq = sched_local_rq();
    sched_charge_time(rq); /* who paid until now */
    __atomic_store_n(&thread->offered_loan.link.number, 0U, __ATOMIC_RELAXED);
    thread->loan.link.number = 0U;
    if (loan) thread->loan = *loan;
    thread->raised_by_loan = true; /* so that it gets its own priority back */
    sched_budget_settle_priority(thread);
    sched_budget_set_timer(rq);
    hal_irq_restore(irq_state);
}

bool sched_has_budget(const bh_process_t *program) {
    for (uint32_t cpu = 0; cpu < g_active_core_count; ++cpu) {
        if (__atomic_load_n(&program->budget_on[cpu], __ATOMIC_RELAXED) != NONE) return true;
    }
    return false;
}
#endif

void sched_budget_look(sched_rq_t *rq) {
    if (budget_of(rq->current_thread, hal_cpu_get_id()) != NONE || is_lent(rq->current_thread)) sched_charge_time(rq);
}

static void note_time(uint64_t *first, uint64_t time) {
    if (time < *first) *first = time;
}

void sched_budget_tick(sched_rq_t *rq) {
    const uint32_t cpu = hal_cpu_get_id();
    cpu_budgets_t *budgets = &g_budgets[cpu];
#if SCHED_LIMITS_LENT
    if (budgets->used == 0U && !budgets->lock.started) return;
#else
    if (budgets->used == 0U) return;
#endif
    take_back(rq, budgets);
    sched_charge_time(rq); /* so that time before the start of a period counts for the last one */
    const uint64_t now = hal_timer_read_counter();
#if SCHED_KEEPS_SYSTEM_TIME
    if (renew(&budgets->system, now)) rq->ready_added = true;
#endif
    budgets->starts = UINT64_MAX;
    for (uint32_t i = 1U; i < SLOTS; ++i) {
        budget_t *budget = &budgets->of[i];
        if (!budget->used) continue;
        if (now < budget->next) {
            note_time(&budgets->starts, budget->next);
            continue;
        }
        /* More than one only after a long sleep of the CPU, or of its clock */
        const uint64_t late = now - budget->next;
        const uint64_t periods = late < budget->period ? 1U : 1U + late / budget->period;
        budget->next += periods * budget->period;
        note_time(&budgets->starts, budget->next);
        const uint32_t missed = budget->periodic ? (uint32_t)periods - (budget->done ? 1U : 0U) : 0U;
        if (missed != 0U) {
            budget->missed += missed;
            tell_watcher(cpu, i);
        }
#if defined(BHARAT_RESPONSE_BENCHMARK)
        if (budget->resting && bh_hold_ran_over) bh_hold_ran_over((uint64_t)-budget->left);
#endif
        budget->late = budget->periodic && !budget->done;
        budget->done = false;
        budget->left += budget->full * (int64_t)(periods < 1000U ? periods : 1000U);
        if (budget->left > budget->full) budget->left = budget->full;
        if (budget->resting && budget->left > 0) {
            end_rest(rq, budget);
#if SCHED_HAS_LOANS
            budgets->loans_changed |= budget->lends;
#endif
        }
    }
#if SCHED_LIMITS_LENT
    if (renew(&budgets->lock, now)) settle_all(rq, cpu);
#endif
#if SCHED_HAS_LOANS
    if (budgets->loans_changed) settle_all(rq, cpu);
#endif
}

static bool is_real_time_with_budget(const bh_thread_t *thread, uint32_t cpu) {
    return is_real_time_level(thread->priority) &&
           (budget_of(thread, cpu) != NONE || uses_lock_time(thread, cpu));
}

#if defined(BHARAT_SCHED_BUDGET_REQUIRED)
bool sched_budget_permits(const bh_process_t *program, uint32_t cpus, uint32_t priority) {
    if (!program || !is_real_time_level(priority)) return true;
    for (uint32_t cpu = 0; cpu < g_active_core_count; ++cpu) {
        /* Its system calls run at home with the same priority, whatever else that CPU takes */
        if ((cpu == program->owner_core_id || ((cpus & (1U << cpu)) != 0U && sched_cpu_runs(cpu, priority))) &&
            __atomic_load_n(&program->budget_on[cpu], __ATOMIC_ACQUIRE) == NONE) return false;
    }
    return true;
}
#endif

/* The first in the queue that does not let others go first */
static bh_thread_t *first_active(const sched_rq_t *rq, uint32_t priority) {
    const uint32_t cpu = hal_cpu_get_id();
    const list_head_t *head = &rq->ready_queue[priority];
    for (list_head_t *node = head->prev; node != head; node = node->prev) {
        bh_thread_t *thread = sched_find_thread_by_id(entity_at(node)->tid);
        if (thread && !gives_way(thread, cpu)) return thread;
    }
    return NULL;
}

bh_thread_t *sched_budget_before_work(const sched_rq_t *rq, const bh_thread_t *work) {
    const uint32_t cpu = hal_cpu_get_id();
    if (!gives_way(work, cpu) || g_budgets[cpu].used == 0U || budget_of(work, cpu) != NONE ||
        rq->policy == SCHED_POLICY_ROUND_ROBIN) return NULL;
    const bh_thread_t *current = rq->current_thread; /* is in no queue */
    const bool runs = current && current->state == THREAD_STATE_RUNNING &&
                      is_real_time_with_budget(current, cpu) && !sched_budget_rests(current);
    bh_thread_t *service = NULL; /* of the system, and so before the real-time program */
    for (uint32_t ready = rq->ready_bitmap; ready != 0U;) {
        const uint32_t priority = 31U - (uint32_t)__builtin_clz(ready);
        ready &= ~(1U << priority);
        bh_thread_t *thread = first_active(rq, priority);
        if (!thread) continue;
        if (priority < SCHED_PRIORITY_SYSTEM_MIN) {
            if (!is_real_time_with_budget(thread, cpu)) break;
            return service ? service : thread;
        }
        if (!service) service = thread;
    }
    return runs ? service : NULL;
}

uint32_t sched_budget_rivals(const sched_rq_t *rq) {
    const bh_thread_t *current = rq->current_thread;
    uint32_t rivals = rq->ready_bitmap;
    const uint32_t cpu = hal_cpu_get_id();
    if (!somebody_gives_way(rq, cpu) || rq->policy == SCHED_POLICY_ROUND_ROBIN ||
        !is_real_time_with_budget(current, cpu)) return rivals;
    for (uint32_t ready = rivals; ready != 0U; ready &= ready - 1U) {
        const uint32_t priority = (uint32_t)__builtin_ctz(ready);
        if (!first_active(rq, priority)) rivals &= ~(1U << priority);
    }
    return rivals;
}

uint64_t sched_budget_ends_idle(void) {
    const cpu_budgets_t *budgets = &g_budgets[hal_cpu_get_id()];
    uint64_t next = UINT64_MAX;
    bool rests = false;
    for (uint32_t i = 1U; budgets->used != 0U && i < SLOTS; ++i) {
        const budget_t *budget = &budgets->of[i];
        bool rest_ends = budget->resting && !list_empty(&budget->waiting);
#if SCHED_HAS_LOANS
        /* A thread that works for it may rest with its own program */
        if (budget->resting && budget->lends) note_time(&next, budget->next);
#endif
        const bool has_deadline = budget->periodic && !budget->done;
        if (budget->used && (rest_ends || has_deadline)) note_time(&next, budget->next);
        rests = rests || rest_ends;
    }
#if SCHED_LIMITS_LENT
    /* One of those that rest may have a lock */
    if (rests && budgets->lock.used_up) note_time(&next, budgets->lock.next);
#else
    (void)rests;
#endif
    return next;
}

/* When the time that the running thread uses will be used up. It is charged from charged_until on. */
static uint64_t runs_out(const sched_rq_t *rq, uint32_t cpu) {
    const cpu_budgets_t *budgets = &g_budgets[cpu];
    const bh_thread_t *current = rq->current_thread;
    const uint32_t which = budget_of(current, cpu);
#if SCHED_LIMITS_LENT
    if (uses_lock_time(current, cpu)) return rq->charged_until + (uint64_t)budgets->lock.left;
#endif
    if (which != NONE) {
        const budget_t *budget = &budgets->of[which];
        return budget->resting ? UINT64_MAX : rq->charged_until + (uint64_t)budget->left;
    }
#if SCHED_KEEPS_SYSTEM_TIME
    if (current && current != rq->idle_thread && budgets->system.full != 0 && !budgets->system.used_up &&
        is_system_work(current, cpu)) return rq->charged_until + (uint64_t)budgets->system.left;
#endif
    return UINT64_MAX;
}

static bool has_budgets(const cpu_budgets_t *budgets) {
#if SCHED_LIMITS_LENT
    if (budgets->lock.started) return true;
#endif
    return budgets->used != 0U;
}

uint64_t sched_budget_next_event(const sched_rq_t *rq) {
    const uint32_t cpu = hal_cpu_get_id();
    const cpu_budgets_t *budgets = &g_budgets[cpu];
    if (!has_budgets(budgets)) return UINT64_MAX;
    uint64_t next = runs_out(rq, cpu);
    if (budgets->used != 0U) note_time(&next, budgets->starts);
#if SCHED_KEEPS_SYSTEM_TIME
    if (budgets->system.used_up) note_time(&next, budgets->system.next);
#endif
#if SCHED_LIMITS_LENT
    if (budgets->lock.used_up) note_time(&next, budgets->lock.next);
#endif
    return next;
}

void sched_budget_set_timer(sched_rq_t *rq) {
    if (has_budgets(&g_budgets[hal_cpu_get_id()])) sched_set_timer(rq);
}

static kstatus_t reserve_here(cpu_budgets_t *budgets, uint32_t giver, uint64_t program_id,
                              uint32_t budget_us, uint32_t period_us, uint8_t *out) {
    if (budgets->of[NONE].used == false) {
        budgets->of[NONE] = (budget_t){.used = true, .share = WHOLE_CPU};
#if SCHED_KEEPS_SYSTEM_TIME
        const uint32_t kept_us = OF_CPU(g_system_us, hal_cpu_get_id());
        budgets->of[NONE].share -= SHARE_OF(kept_us, BHARAT_SCHED_SYSTEM_PERIOD_US);
        start(&budgets->system, kept_us);
#endif
#if SCHED_LIMITS_LENT
        budgets->of[NONE].share -= SHARE_OF(OF_CPU(g_lock_us, hal_cpu_get_id()), BHARAT_SCHED_SYSTEM_PERIOD_US);
#endif
    }
    take_back(sched_local_rq(), budgets);
    /* Rounded up, so that all shares together are never more than the CPU. Then the budget that
     * follows from the share is exactly the one that was asked for. */
    const uint32_t share = SHARE_OF(budget_us, period_us);
    budget_t *from = &budgets->of[giver];
    uint32_t mine = 1U;
    while (mine < SLOTS && budgets->of[mine].used) ++mine;
    if (mine == SLOTS || from->share < share) return K_ERR_NO_RESOURCES;
    if (giver != NONE &&
        (uint64_t)(from->share - share) * from->period_us / WHOLE_CPU == 0U)
        return K_ERR_NO_RESOURCES; /* the giver could never run again */

    budget_t *budget = &budgets->of[mine];
    *budget = (budget_t){.used = true, .giver = (uint8_t)giver, .period_us = period_us,
                         .program_id = program_id,
                         .period = (uint64_t)period_us * hal_timer_read_freq() / 1000000U};
    list_init(&budget->waiting);
    give_share(from, budget, share);
    budget->left = budget->full;
    budget->next = hal_timer_read_counter() + budget->period;
    if (budgets->used == 0U) budgets->starts = budget->next;
    note_time(&budgets->starts, budget->next);
    budgets->used++;
    *out = (uint8_t)mine;
    return K_OK;
}

kstatus_t sched_budget_reserve(const bh_process_t *launcher, uint64_t program_id,
                               uint32_t budget_us, uint32_t period_us, uint8_t *out) {
    hal_irq_state_t irq_state = hal_irq_save_disable(); /* so that the thread stays here */
    const uint32_t cpu = hal_cpu_get_id();
    const sched_rq_t *rq = sched_local_rq();
    const uint32_t giver = __atomic_load_n(&launcher->budget_on[cpu], __ATOMIC_ACQUIRE);
    kstatus_t status;
    if (budget_us == 0U || budget_us > period_us || period_us > SCHED_BUDGET_PERIOD_MAX_US ||
        rq->tick_hz == 0U || period_us < 1000000U / rq->tick_hz) {
        status = K_ERR_INVALID_ARG;
    } else if (rq->policy == SCHED_POLICY_CLOUD_FAIR || rq->policy == SCHED_POLICY_EDF ||
               hal_timer_get_capabilities()->rate == HAL_TIMER_RATE_GUESSED) {
        status = K_ERR_UNSUPPORTED;
    } else if (giver == NONE && launcher->starter != NULL) {
        status = K_ERR_DENIED;
    } else {
        status = reserve_here(&g_budgets[cpu], giver, program_id, budget_us, period_us, out);
        sched_budget_set_timer(sched_local_rq()); /* the giver has less now */
    }
    hal_irq_restore(irq_state);
    return status;
}

kstatus_t sched_budget_attach(bh_process_t *program, uint32_t cpu, uint8_t which) {
    if (program->budget_on[cpu] != NONE) return K_ERR_BAD_STATE;
    __atomic_store_n(&program->budget_on[cpu], which, __ATOMIC_RELEASE);
    return K_OK;
}

void sched_budget_give_back(uint32_t cpu, uint8_t which) {
    (void)__atomic_fetch_or(&g_budgets[cpu].over, 1U << which, __ATOMIC_RELEASE);
}

void sched_budget_end_program(bh_process_t *program) {
    for (uint32_t cpu = 0; cpu < MAX_CPUS; ++cpu) {
        const uint8_t which = program->budget_on[cpu];
        if (which == NONE) continue;
        __atomic_store_n(&program->budget_on[cpu], NONE, __ATOMIC_RELAXED);
        sched_budget_give_back(cpu, which);
    }
}

/* On the CPU of the budget. Sets *until to the start of the next period, on the clock, or to 0 if
 * the thread need not wait. */
static kstatus_t end_period_here(const bh_process_t *program, uint64_t *until) {
    hal_irq_state_t irq_state = hal_irq_save_disable();
    const uint32_t cpu = hal_cpu_get_id();
    budget_t *budget = &g_budgets[cpu].of[__atomic_load_n(&program->budget_on[cpu], __ATOMIC_ACQUIRE)];
    sched_budget_tick(sched_local_rq()); /* the period may have ended since the last tick */
    const bool late = budget->late;
    budget->late = false;
    if (!late) {
        budget->periodic = true;
        budget->done = true;
    }
    *until = late ? 0U : budget->next;
    hal_irq_restore(irq_state);
    return late ? K_ERR_TIMEOUT : K_OK;
}

/* From now on the thread can be ended while it sleeps */
static void visit_ends(bh_thread_t *thread, uint32_t home) {
    (void)sched_visit_cpu(home);
    thread->visiting = false;
    if (__atomic_load_n(&thread->terminate_pending, __ATOMIC_ACQUIRE)) sched_leave_kernel_work_and_end();
}

kstatus_t sched_end_period(void) {
    bh_thread_t *thread = sched_current_thread();
    const bh_process_t *program = thread->process;
    const uint32_t home = hal_cpu_get_id();
    uint32_t cpu = 0U;
    while (cpu < MAX_CPUS && (__atomic_load_n(&program->budget_on[cpu], __ATOMIC_ACQUIRE) == NONE ||
                              !sched_placement_allows(thread, (int)cpu))) ++cpu;
    if (cpu == MAX_CPUS) return K_ERR_BAD_STATE;
    kstatus_t status = cpu == home ? K_OK : sched_visit_cpu(cpu);
    if (status != K_OK) return status;
    uint64_t until = 0U;
    status = end_period_here(program, &until);
    if (cpu != home) visit_ends(thread, home);
    if (until == 0U) return status;
    sched_sleep_until(until); /* at home, where the end of the program finds it */
#if defined(BHARAT_RESPONSE_BENCHMARK)
    if (bh_hold_started_late) bh_hold_started_late(hal_timer_read_counter() - until);
#endif
    if (cpu != home && sched_visit_cpu(cpu) == K_OK) {
        /* The tick of that CPU may come later than the one here */
        hal_irq_state_t irq_state = hal_irq_save_disable();
        sched_budget_tick(sched_local_rq());
        hal_irq_restore(irq_state);
        visit_ends(thread, home);
    }
    return K_OK;
}

kstatus_t sched_budget_watch(uint64_t program_id, uint64_t endpoint, sched_budget_counts_t *out) {
    hal_irq_state_t irq_state = hal_irq_save_disable();
    cpu_budgets_t *budgets = &g_budgets[hal_cpu_get_id()];
    sched_budget_tick(sched_local_rq()); /* takes back the time of programs that are gone */
    kstatus_t status = K_ERR_NOT_FOUND;
    for (uint32_t i = 1U; i < SLOTS; ++i) {
        const budget_t *budget = &budgets->of[i];
        if (!budget->used || budget->program_id != program_id) continue;
        *out = (sched_budget_counts_t){.missed = budget->missed, .used_up = budget->used_up};
#if SCHED_HAS_LOANS
        out->loans_used_up = budget->loans_used_up;
#endif
        if (endpoint != 0U) budgets->watchers[i].endpoint = endpoint;
        status = K_OK;
    }
    hal_irq_restore(irq_state);
    return status;
}

#if defined(BHARAT_ENABLE_KERNEL_SELFTESTS)
void sched_budget_reset(void) {
    for (uint32_t cpu = 0; cpu < MAX_CPUS; ++cpu) g_budgets[cpu] = (cpu_budgets_t){0};
}
#endif

#endif
