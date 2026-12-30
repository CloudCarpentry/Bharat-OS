#include "sched_internal.h"

#if SCHED_HAS_BUDGETS

#include "hal/hal_timer.h"
#include "sched/sched_invariants.h"

/*
 * Time budgets. A program with one may use a CPU for so much time in every period, all its threads
 * there together. When it has used that up, they rest until the next period. Priorities decide as
 * always among those that do not rest.
 *
 * Only the CPU itself reads and changes its budgets. Other CPUs only set a bit in `over` when a
 * program has ended, and the CPU then takes back what it gave.
 *
 * Budget 0 stands for the time that is promised to nobody.
 */
#define SLOTS (SCHED_BUDGETS + 1U)
#define WHOLE_CPU 1000000000U /* shares are in billionths of a CPU */
#define NONE 0U

typedef struct {
    bool used;
    bool resting;
    uint8_t giver;      /* whose share its own came from */
    uint32_t share;     /* of the CPU, without what it gave to others */
    uint32_t period_us;
    uint64_t period;    /* the rest is in steps of the clock */
    uint64_t next;      /* start of the next period */
    int64_t full;       /* what each period brings */
    int64_t left;       /* below 0 if it ran for longer, which the next period pays */
    list_head_t waiting; /* threads that could run, first the one that came last */
} budget_t;

typedef struct {
    uint32_t over; /* set by any CPU: these budgets have no program any more */
    uint32_t used; /* how many programs have one */
    budget_t of[SLOTS];
} __attribute__((aligned(64))) cpu_budgets_t;

static cpu_budgets_t g_budgets[MAX_CPUS];

static uint32_t budget_of(const bh_thread_t *thread, uint32_t cpu) {
    const bh_process_t *process = thread ? thread->process : NULL;
    return process ? __atomic_load_n(&process->budget_on[cpu], __ATOMIC_ACQUIRE) : NONE;
}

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

/* Once in a period, and at most as many steps as threads can run on this CPU */
static void begin_rest(sched_rq_t *rq, uint32_t cpu, uint32_t which) {
    budget_t *budget = &g_budgets[cpu].of[which];
    budget->resting = true;
    for (uint32_t ready = rq->ready_bitmap; ready != 0U; ready &= ready - 1U) {
        const uint32_t priority = (uint32_t)__builtin_ctz(ready);
        list_head_t *head = &rq->ready_queue[priority];
        for (list_head_t *node = head->prev; node != head;) { /* the first in the queue first */
            sched_entity_t *entity = entity_at(node);
            node = node->prev;
            if (budget_of(sched_find_thread_by_id(entity->tid), cpu) != which) continue;
            list_del(&entity->run_node);
            rq->runnable_count--;
            put_to_rest(budget, entity);
        }
        sched_ready_bitmap_clear_if_empty(rq, priority);
    }
}

static void end_rest(sched_rq_t *rq, budget_t *budget) {
    budget->resting = false;
    while (!list_empty(&budget->waiting)) {
        sched_entity_t *entity = entity_at(budget->waiting.prev);
        list_del(&entity->run_node);
        put_ready(rq, entity);
    }
}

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
        budgets->used--;
    }
}

bool sched_budget_rests(const bh_thread_t *thread) {
    const uint32_t cpu = hal_cpu_get_id();
    const uint32_t which = budget_of(thread, cpu);
    return which != NONE && g_budgets[cpu].of[which].resting;
}

bool sched_budget_makes_wait(const bh_thread_t *thread, sched_entity_t *entity) {
    if (!sched_budget_rests(thread)) return false;
    const uint32_t cpu = hal_cpu_get_id();
    put_to_rest(&g_budgets[cpu].of[budget_of(thread, cpu)], entity);
    return true;
}

void sched_budget_charge(sched_rq_t *rq, uint64_t steps) {
    const uint32_t cpu = hal_cpu_get_id();
    const uint32_t which = budget_of(rq->current_thread, cpu);
    if (which == NONE) return;
    budget_t *budget = &g_budgets[cpu].of[which];
    budget->left -= (int64_t)steps;
    if (budget->left <= 0 && !budget->resting) begin_rest(rq, cpu, which);
}

void sched_budget_look(sched_rq_t *rq) {
    if (budget_of(rq->current_thread, hal_cpu_get_id()) != NONE) sched_charge_time(rq);
}

void sched_budget_tick(sched_rq_t *rq) {
    cpu_budgets_t *budgets = &g_budgets[hal_cpu_get_id()];
    if (budgets->used == 0U) return;
    take_back(rq, budgets);
    sched_charge_time(rq); /* so that time before the start of a period counts for the last one */
    const uint64_t now = hal_timer_read_counter();
    for (uint32_t i = 1U; i < SLOTS; ++i) {
        budget_t *budget = &budgets->of[i];
        if (!budget->used || now < budget->next) continue;
        /* More than one only after a long sleep of the CPU, or of its clock */
        const uint64_t late = now - budget->next;
        const uint64_t periods = late < budget->period ? 1U : 1U + late / budget->period;
        budget->next += periods * budget->period;
        budget->left += budget->full * (int64_t)(periods < 1000U ? periods : 1000U);
        if (budget->left > budget->full) budget->left = budget->full;
        if (budget->resting && budget->left > 0) end_rest(rq, budget);
    }
}

uint64_t sched_budget_next_tick(const sched_rq_t *rq) {
    const cpu_budgets_t *budgets = &g_budgets[hal_cpu_get_id()];
    uint64_t next = UINT64_MAX;
    for (uint32_t i = 1U; budgets->used != 0U && i < SLOTS; ++i) {
        const budget_t *budget = &budgets->of[i];
        if (budget->used && budget->resting && !list_empty(&budget->waiting) && budget->next < next)
            next = budget->next;
    }
    if (next == UINT64_MAX) return next;
    if (next <= rq->tick_time) return rq->total_ticks;
    return rq->total_ticks + (next - rq->tick_time + rq->tick_length - 1U) / rq->tick_length;
}

static kstatus_t reserve_here(cpu_budgets_t *budgets, uint32_t giver, uint32_t budget_us,
                              uint32_t period_us, uint8_t *out) {
    if (budgets->of[NONE].used == false) {
        budgets->of[NONE] = (budget_t){.used = true, .share = WHOLE_CPU};
    }
    take_back(sched_local_rq(), budgets);
    /* Rounded up, so that all shares together are never more than the CPU. Then the budget that
     * follows from the share is exactly the one that was asked for. */
    const uint32_t share =
        (uint32_t)(((uint64_t)budget_us * WHOLE_CPU + period_us - 1U) / period_us);
    budget_t *from = &budgets->of[giver];
    uint32_t mine = 1U;
    while (mine < SLOTS && budgets->of[mine].used) ++mine;
    if (mine == SLOTS || from->share < share) return K_ERR_NO_RESOURCES;
    if (giver != NONE &&
        (uint64_t)(from->share - share) * from->period_us / WHOLE_CPU == 0U)
        return K_ERR_NO_RESOURCES; /* the giver could never run again */

    budget_t *budget = &budgets->of[mine];
    *budget = (budget_t){.used = true, .giver = (uint8_t)giver, .period_us = period_us,
                         .period = (uint64_t)period_us * hal_timer_read_freq() / 1000000U};
    list_init(&budget->waiting);
    give_share(from, budget, share);
    budget->left = budget->full;
    budget->next = hal_timer_read_counter() + budget->period;
    budgets->used++;
    *out = (uint8_t)mine;
    return K_OK;
}

kstatus_t sched_budget_reserve(const bh_process_t *launcher, uint32_t budget_us, uint32_t period_us,
                               uint8_t *out) {
    hal_irq_state_t irq_state = hal_irq_save_disable(); /* so that the thread stays here */
    const uint32_t cpu = hal_cpu_get_id();
    const sched_rq_t *rq = sched_local_rq();
    const uint32_t giver = __atomic_load_n(&launcher->budget_on[cpu], __ATOMIC_ACQUIRE);
    kstatus_t status;
    if (budget_us == 0U || budget_us > period_us || period_us > SCHED_BUDGET_PERIOD_MAX_US ||
        rq->tick_hz == 0U || period_us < 1000000U / rq->tick_hz) {
        status = K_ERR_INVALID_ARG;
    } else if (rq->policy == SCHED_POLICY_CLOUD_FAIR || rq->policy == SCHED_POLICY_EDF) {
        status = K_ERR_UNSUPPORTED;
    } else if (giver == NONE && launcher->starter != NULL) {
        status = K_ERR_DENIED;
    } else {
        status = reserve_here(&g_budgets[cpu], giver, budget_us, period_us, out);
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

#if defined(BHARAT_ENABLE_KERNEL_SELFTESTS)
void sched_budget_reset(void) {
    for (uint32_t cpu = 0; cpu < MAX_CPUS; ++cpu) g_budgets[cpu] = (cpu_budgets_t){0};
}
#endif

#endif
