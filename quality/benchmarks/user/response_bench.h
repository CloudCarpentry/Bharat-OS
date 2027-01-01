#ifndef BHARAT_RESPONSE_BENCH_H
#define BHARAT_RESPONSE_BENCH_H

#include <hold_times.h>
#include <shared_memory_check.h>

static inline void response_log(const char *line) {
    long length = 0;
    while (line[length] != '\0') ++length;
    (void)bh_syscall(SYSCALL_WRITE, 1, (long)(uintptr_t)line, length, 0, 0, 0);
}
#define BENCH_LOG(line) response_log(line)
#include "bench_report.h"

/*
 * How soon a program with a real-time priority runs, first with nothing else to do and then with
 * ordinary programs on every CPU that compute and use memory. A program on another CPU wakes it
 * through a word in shared memory, as a driver or a sensor service would. Then it works in periods
 * with a time budget. Both sides are here, because init starts the programs of a
 * general-purpose or mixed system and rt-supervisor those of a real-time one.
 *
 * What an emulator shows are observed values and no guaranteed worst case.
 */
#define RESPONSE_SAMPLES 1000U
#define RESPONSE_PERIODS 500U
#define RESPONSE_PERIOD_US 10000U
#define RESPONSE_BUDGET_US 3000U
#define RESPONSE_OVER_PERIODS 200U /* in which a program uses up its budget */
#define RESPONSE_PRIORITY (BH_PROCESS_PRIORITY_TASK + 10U)
/* Below the program that starts the others, which could otherwise not visit a CPU that computes */
#define RESPONSE_LOAD_PRIORITY (BH_PROCESS_PRIORITY_TASK - 2U)
#define RESPONSE_CPU 1U /* of the measured program. The one that wakes it is on the next. */
#define RESPONSE_MAX_CPUS 4U
#define RESPONSE_LENGTH 0x1000U
#define RESPONSE_TICKS 60000U /* for all samples of one kind, also on a slow host */
#define RESPONSE_LOAD_ADDRESS 0x6C000000U
#define RESPONSE_LOAD_LENGTH (BHARAT_RESPONSE_LOAD_KIB * 1024U)

/* What the parent sends, together with the phase. The waiter creates the memory that both use, and
 * the waker gets a capability to it. */
enum { RESPONSE_MSG_LOAD = 1, RESPONSE_MSG_WAKER, RESPONSE_MSG_WAITER, RESPONSE_MSG_PERIODIC,
       RESPONSE_MSG_NEVER_STOPS, RESPONSE_MSG_SERVICE, RESPONSE_MSG_CALLER, RESPONSE_MSG_ASKS_ALWAYS,
       RESPONSE_MSG_MIDDLE };
#define RESPONSE_IN_PHASE(message, phase) ((message) | (phase) << 8)

typedef struct {
    uint32_t asked;    /* the number of the wake-up, on which the measured program sleeps */
    uint32_t answered; /* how many it has seen */
    uint64_t asked_at; /* written before asked */
} response_memory_t;

static const char *const g_response_phases[] = {"quiet", "loaded", "recorded"};

static inline uint64_t response_now(void) {
    uint64_t now = 0;
    (void)bh_syscall(SYSCALL_TIME_GET, 1, (long)(uintptr_t)&now, 0, 0, 0, 0);
    return now;
}

static inline void response_log_number(const char *kind, const char *name, uint32_t number) {
    char line[64];
    size_t n = put_text(line, 0U, kind);
    n = put_text(line, n, name);
    n = put_number(line, n, number);
    line[n++] = '\n';
    line[n] = '\0';
    response_log(line);
}

static uint64_t g_response_samples[RESPONSE_SAMPLES];

static inline void response_report(const char *what, uint32_t phase, uint32_t home, uint32_t count) {
    char name[40];
    size_t n = put_text(name, 0U, what);
    n = put_text(name, n, g_response_phases[phase]);
    name[n] = '\0';
    bench_report(name, home, g_response_samples, count);
    bench_report_tail(name, home, g_response_samples, count);
}

/* For about a tenth of a millisecond */
static inline uint32_t response_compute(void) {
    uint32_t value = 1U;
    for (uint32_t i = 0; i < 50000U; ++i) {
        value = value * 1664525U + 1013904223U;
        __asm__ volatile("" : "+r"(value));
    }
    return value;
}

/* Computes, then takes memory, uses it and gives it back. Never waits. */
static inline int32_t response_load(const bh_share_child_t *self) {
    for (;;) {
        const uint32_t value = response_compute();
        bh_private_memory_t memory;
        if (bh_private_reserve(self->process_cap, RESPONSE_LOAD_ADDRESS, RESPONSE_LOAD_LENGTH,
                               BH_SHARE_RW, &memory) != 0) return 201;
        for (uint32_t at = 0; at < RESPONSE_LOAD_LENGTH; at += 0x1000U)
            ((volatile uint32_t *)memory.address)[at / sizeof(uint32_t)] = value;
        if (bh_private_release(self->process_cap, &memory) != 0) return 202;
    }
}

static inline int32_t response_waker(response_memory_t *shared, uint32_t cap) {
    for (uint32_t i = 1U; i <= RESPONSE_SAMPLES; ++i) {
        do {
            bh_share_sleep(); /* so that the other one sleeps again */
        } while (__atomic_load_n(&shared->answered, __ATOMIC_ACQUIRE) != i - 1U);
        /* Not always at the same distance from a tick */
        const uint64_t until = response_now() + (i * 7919U) % 1000U * 1000ULL;
        while (response_now() < until) {}
        shared->asked_at = response_now();
        __atomic_store_n(&shared->asked, i, __ATOMIC_RELEASE);
        if (bh_shared_wake(cap, 0U, 1U) != 0) return 211;
    }
    return 0;
}

static inline int32_t response_waiter(response_memory_t *shared, uint32_t cap, uint32_t phase,
                                      uint32_t home) {
    for (uint32_t i = 1U; i <= RESPONSE_SAMPLES; ++i) {
        while (__atomic_load_n(&shared->asked, __ATOMIC_ACQUIRE) != i) {
            const long status = bh_shared_wait(cap, 0U, i - 1U, BH_WAIT_FOREVER);
            if (status != 0 && status != BH_ERR_TRY_AGAIN) return 221;
        }
        g_response_samples[i - 1U] = response_now() - shared->asked_at;
        __atomic_store_n(&shared->answered, i, __ATOMIC_RELEASE);
    }
    response_report("wake.", phase, home, RESPONSE_SAMPLES);
    return 0;
}

/* The periods begin at fixed distances, but the program is not told when. So its starts are laid
 * over each other on a circle of one period, and what follows the widest gap there is the start that
 * was soonest after its period began. The result is how much later than that one the others were. */
static inline int32_t response_periodic(const bh_share_child_t *self, uint32_t phase, uint32_t home) {
    const uint64_t period = RESPONSE_PERIOD_US * 1000ULL;
    uint32_t missed = 0U;
    for (uint32_t i = 0; i <= RESPONSE_PERIODS; ++i) {
        const long status = bh_shared_invoke(self->process_cap, BH_PROCESS_OP_END_PERIOD, 0, 0);
        const uint64_t now = response_now();
        if (status != 0 && status != BH_ERR_TIMEOUT) return 231;
        if (i == 0U) continue; /* the first call may come in the middle of a period */
        if (status != 0) ++missed;
        g_response_samples[i - 1U] = now % period;
    }
    bench_sort(g_response_samples, RESPONSE_PERIODS);
    uint64_t soonest = g_response_samples[0];
    uint64_t widest = soonest + period - g_response_samples[RESPONSE_PERIODS - 1U];
    for (uint32_t i = 1U; i < RESPONSE_PERIODS; ++i) {
        const uint64_t gap = g_response_samples[i] - g_response_samples[i - 1U];
        if (gap <= widest) continue;
        widest = gap;
        soonest = g_response_samples[i];
    }
    for (uint32_t i = 0; i < RESPONSE_PERIODS; ++i)
        g_response_samples[i] = (g_response_samples[i] + period - soonest) % period;
    response_log_number("RESPONSE_BENCH_MISSED: ", g_response_phases[phase], missed);
    response_report("period.", phase, home, RESPONSE_PERIODS);
    return 0;
}

/* In request_bench.h */
static inline int32_t request_run_child(uint32_t task, uint32_t which, uint32_t cap, uint32_t home);

/* Returns the step that failed, and never returns if all is well: the parent ends it. */
static inline int32_t response_run_child(const bh_share_child_t *self, uint32_t home) {
    uint32_t message = 0, length = 0, cap = 0;
    void *address = 0;
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, 0)) return 241;
    if (ipc_endpoint_receive(self->receive_cap, &message, sizeof(message), &length, RESPONSE_TICKS,
                             &cap) != 0 || length != sizeof(message)) return 242;
    const uint32_t phase = message >> 8;
    const uint32_t task = message & 0xFFU;
    if (task == RESPONSE_MSG_LOAD) return response_load(self);
    if (task == RESPONSE_MSG_NEVER_STOPS) {
        for (volatile uint32_t count = 0;; ++count) {}
    }
    if (task == RESPONSE_MSG_PERIODIC) {
        const int32_t failed = response_periodic(self, phase, home);
        if (failed != 0) return failed;
        if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, (int32_t)message)) return 245;
        for (;;) bh_share_sleep();
    }
    if (task == RESPONSE_MSG_WAITER) {
        const bh_bootstrap_service_event_t event = {.version = BH_BOOTSTRAP_SERVICE_ABI,
            .type = BH_BOOTSTRAP_EVENT_READY};
        uint32_t lent = 0;
        if (bh_shared_create(self->process_cap, RESPONSE_LENGTH, &cap) != 0 ||
            bh_shared_derive(cap, 0U, &lent) != 0 ||
            bh_shared_send(self->event_cap, lent, &event, sizeof(event), BH_SHARE_TICKS) != 0)
            return 246;
    }
    if (task >= RESPONSE_MSG_SERVICE) {
        const int32_t failed = request_run_child(task, phase, cap, home);
        if (failed != 0) return failed;
        if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, (int32_t)message)) return 245;
        for (;;) bh_share_sleep();
    }
    if (cap == 0U || bh_shared_map(self->process_cap, cap, BH_SHARE_CHILD_ADDRESS, RESPONSE_LENGTH,
                                   BH_SHARE_RW, &address) != 0) return 243;
    response_memory_t *shared = address;
    int32_t step = 244;
    if (task == RESPONSE_MSG_WAKER) step = response_waker(shared, cap);
    if (task == RESPONSE_MSG_WAITER) step = response_waiter(shared, cap, phase, home);
    if (step != 0) return step;
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, (int32_t)message)) return 245;
    for (;;) bh_share_sleep();
}

/* ---- The program that starts the others ---- */

typedef struct {
    uint32_t self_process_cap;
    uint32_t bootstrap_cap;
    uint64_t online;
    /* Starts the program that calls response_run_child(), with this home */
    bool (*launch)(uint32_t cpu, bh_share_parent_t *out);
    bool (*end)(const bh_share_parent_t *program);
} response_parent_t;

static inline bool response_place(const bh_share_parent_t *p, uint32_t priority) {
    return bh_shared_invoke(p->process_cap, BH_PROCESS_OP_PLACE,
                            (const void *)(uintptr_t)(1UL << p->child_home),
                            (void *)(uintptr_t)priority) == 0;
}

static inline long response_give_budget_on(const bh_share_parent_t *p, uint32_t cpu, uint32_t budget_us) {
    const bh_process_budget_t budget = {.version = BH_PROCESS_BUDGET_ABI_VERSION,
        .struct_size = sizeof(budget), .cpu = cpu, .budget_us = budget_us,
        .period_us = RESPONSE_PERIOD_US};
    return bh_shared_invoke(p->process_cap, BH_PROCESS_OP_SET_BUDGET, &budget, 0);
}

static inline long response_give_budget(const bh_share_parent_t *p, uint32_t budget_us) {
    return response_give_budget_on(p, p->child_home, budget_us);
}

/* A program with a real-time priority. It gets that before anything else, because one that computes
 * at the same priority may never let it run. Where the priority needs a budget, that comes first. */
static inline bool response_start(const response_parent_t *parent, uint32_t cpu,
                                  bh_share_parent_t *out) {
    return parent->launch(cpu, out) && (!BH_BUDGET_REQUIRED || response_give_budget(out, RESPONSE_BUDGET_US) == 0) &&
           response_place(out, RESPONSE_PRIORITY) && bh_share_child_says(out, 0U);
}

static inline bool response_done(const bh_share_parent_t *p, uint32_t message) {
    bh_bootstrap_service_event_t event = {0};
    uint32_t length = 0;
    if (ipc_endpoint_receive(p->event_cap, &event, sizeof(event), &length, RESPONSE_TICKS, 0) != 0 ||
        length != sizeof(event)) return false;
    if (event.type != BH_BOOTSTRAP_EVENT_READY) bh_share_child_failed_step = event.status;
    return event.type == BH_BOOTSTRAP_EVENT_READY && event.status == (int32_t)message;
}

#include "request_bench.h"

static inline int32_t response_measure_wake(const response_parent_t *parent, uint32_t phase) {
    const uint32_t messages[2] = {RESPONSE_IN_PHASE(RESPONSE_MSG_WAITER, phase),
                                  RESPONSE_IN_PHASE(RESPONSE_MSG_WAKER, phase)};
    bh_share_parent_t programs[2];
    for (uint32_t i = 0; i < 2U; ++i) {
        if (!response_start(parent, RESPONSE_CPU + i, &programs[i])) return 1;
    }
    bh_bootstrap_service_event_t event = {0};
    uint32_t length = 0, memory = 0;
    if (!bh_share_tell(&programs[0], messages[0], 0U)) return 2;
    if (ipc_endpoint_receive(programs[0].event_cap, &event, sizeof(event), &length, BH_SHARE_TICKS,
                             &memory) != 0 || memory == 0U) return 3;
    if (!bh_share_tell(&programs[1], messages[1], memory)) return 4;
    for (uint32_t i = 0; i < 2U; ++i) {
        if (!response_done(&programs[i], messages[i])) return 5;
    }
    return parent->end(&programs[0]) && parent->end(&programs[1]) ? 0 : 6;
}

static inline int32_t response_measure_periods(const response_parent_t *parent, uint32_t phase) {
    const uint32_t message = RESPONSE_IN_PHASE(RESPONSE_MSG_PERIODIC, phase);
    bh_share_parent_t program;
    if (!response_start(parent, RESPONSE_CPU, &program)) return 11;
    const long reserved = BH_BUDGET_REQUIRED ? 0 : response_give_budget(&program, RESPONSE_BUDGET_US);
    /* The fair policy of a general-purpose system has no time budgets, and so no periods */
    if (reserved != 0 && reserved != BH_ERR_NOT_SUPPORTED) return 12;
    if (reserved == 0 && (!bh_share_tell(&program, message, 0U) || !response_done(&program, message)))
        return 13;
    return parent->end(&program) ? 0 : 14;
}

/* For the recorder: in each period this program is stopped a little after its budget is used up */
static inline int32_t response_use_up_budget(const response_parent_t *parent) {
    bh_share_parent_t program;
    if (!response_start(parent, RESPONSE_CPU, &program)) return 21;
    const long reserved = BH_BUDGET_REQUIRED ? 0 : response_give_budget(&program, RESPONSE_BUDGET_US);
    if (reserved != 0 && reserved != BH_ERR_NOT_SUPPORTED) return 22;
    if (reserved == 0) {
        const uint64_t until = response_now() + RESPONSE_OVER_PERIODS * RESPONSE_PERIOD_US * 1000ULL;
        if (!bh_share_tell(&program, RESPONSE_MSG_NEVER_STOPS, 0U)) return 23;
        while (response_now() < until) bh_share_sleep();
    }
    return parent->end(&program) ? 0 : 24;
}

static inline int32_t response_measure(const response_parent_t *parent, uint32_t phase) {
    const int32_t step = response_measure_wake(parent, phase);
    return step != 0 ? step : response_measure_periods(parent, phase);
}

static inline int32_t response_run_phases(const response_parent_t *parent) {
    bh_share_parent_t load[RESPONSE_MAX_CPUS];
    uint32_t loads = 0;
    uint32_t cpus = 0;
    if ((parent->online & 0xFU) != 0xFU) return 30;
    int32_t step = response_measure(parent, 0U);
    if (step != 0) return step;

    /* An ordinary program for every CPU, or for those that the build chose */
    for (uint32_t cpu = 0; cpu < RESPONSE_MAX_CPUS; ++cpu) {
        if ((BHARAT_RESPONSE_LOAD_CPUS & 1U << cpu) == 0U) continue;
        if (!parent->launch(cpu, &load[loads]) || !bh_share_child_says(&load[loads], 0U)) return 31;
        /* The best-effort CPU of a mixed system takes only background work, and the system CPU of
         * a mixed or real-time one no program: what is started there has the launcher's priority. */
        if (!response_place(&load[loads], RESPONSE_LOAD_PRIORITY) &&
            !response_place(&load[loads], BH_PROCESS_PRIORITY_BACKGROUND)) {
            if (!parent->end(&load[loads])) return 32;
            continue;
        }
        if (!bh_share_tell(&load[loads], RESPONSE_MSG_LOAD, 0U)) return 33;
        cpus |= 1U << cpu;
        ++loads;
    }
    response_log_number("RESPONSE_BENCH_LOAD: ", "cpus", cpus);
    step = response_measure(parent, 1U);
    if (step != 0) return step + 100;

    /* Once more while the kernel records how long it keeps others waiting */
    if (bh_shared_invoke(parent->bootstrap_cap, BH_HOLD_OP_START, 0, 0) != 0) return 34;
    step = response_measure(parent, 2U);
    if (step == 0) step = response_use_up_budget(parent);
    if (step != 0) return step + 200;
    if (bh_shared_invoke(parent->bootstrap_cap, BH_HOLD_OP_REPORT, 0, 0) != 0) return 35;

    for (uint32_t i = 0; i < loads; ++i) {
        bh_bootstrap_service_event_t event = {0};
        uint32_t length = 0;
        if (ipc_endpoint_receive(load[i].event_cap, &event, sizeof(event), &length, 0, 0) == 0) {
            bh_share_child_failed_step = event.status;
            return 36; /* it gave up, so the system was not loaded all the time */
        }
        if (!parent->end(&load[i])) return 37;
    }
    step = request_measure_all(parent);
    return step == 0 ? 0 : step + 300;
}

/* Prints the last line that tools/bench/run_response_bench.py waits for */
static inline void response_run_parent(const response_parent_t *parent) {
    const int32_t step = response_run_phases(parent);
    char line[64];
    size_t n = put_text(line, 0U, step == 0 ? "RESPONSE_BENCH: COMPLETE" : "RESPONSE_BENCH: FAILED");
    if (step != 0) {
        n = put_number(line, n, (uint64_t)step);
        n = put_number(line, n, (uint64_t)bh_share_child_failed_step);
    }
    line[n++] = '\n';
    line[n] = '\0';
    response_log(line);
}

#endif
