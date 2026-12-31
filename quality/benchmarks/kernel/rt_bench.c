#include "sched/sched.h"
#include "sched_internal.h"
#include "smp_bench.h"
#include "time/ktime.h"

/*
 * How soon a thread of high priority runs after it was woken, and how far its periods are from
 * what it asked for. Next to nothing else, and next to a thread of low priority that computes and
 * yields every few microseconds, as kernel threads are not preempted. What an emulator shows are
 * observed values and no bounds: the host may stop a CPU of the guest at any time.
 */
#define RT_SAMPLES 401U
#define RT_PRIORITY (MAX_PRIORITY_LEVELS - 2U)
#define RT_PERIOD_TICKS 2U
#define RT_SETTLE_NS 50000U
#define RT_LIMIT_NS (20000U * (uint64_t)BH_KTIME_NS_PER_MS)

static uint64_t g_samples[RT_SAMPLES];
static bh_thread_t *g_sleeper;
static uint32_t g_waiting; /* how often it was about to block */
static uint32_t g_ran;
static uint64_t g_ran_at;
static uint32_t g_stop;
static uint32_t g_left;

static uint32_t get(const uint32_t *word) { return __atomic_load_n(word, __ATOMIC_ACQUIRE); }
static void set(uint32_t *word, uint32_t value) { __atomic_store_n(word, value, __ATOMIC_RELEASE); }

static void compute(void) {
  uint32_t value = 1U;
  while (get(&g_stop) == 0U) {
    for (uint32_t i = 0; i < 2000U; ++i) {
      value = value * 1664525U + 1013904223U;
      __asm__ volatile("" : "+r"(value));
    }
    bh_thread_yield();
  }
  __atomic_fetch_add(&g_left, 1U, __ATOMIC_RELEASE);
}

static void sleeper(void) {
  for (uint32_t i = 1; i <= RT_SAMPLES; ++i) {
    set(&g_waiting, i);
    sched_block();
    g_ran_at = bh_ktime_now();
    set(&g_ran, i);
  }
  __atomic_fetch_add(&g_left, 1U, __ATOMIC_RELEASE);
}

static void periodic(void) {
  const uint64_t period = RT_PERIOD_TICKS * (uint64_t)BH_KTIME_NS_PER_SEC / sched_local_rq()->tick_hz;
  sched_sleep(RT_PERIOD_TICKS); /* from here on it starts right after a tick */
  uint64_t last = bh_ktime_now();
  for (uint32_t i = 0; i < RT_SAMPLES; ++i) {
    sched_sleep(RT_PERIOD_TICKS);
    const uint64_t now = bh_ktime_now();
    const uint64_t took = now - last;
    g_samples[i] = took > period ? took - period : period - took;
    last = now;
  }
  set(&g_ran, RT_SAMPLES);
  __atomic_fetch_add(&g_left, 1U, __ATOMIC_RELEASE);
}

static bh_thread_t *start(void (*entry)(void), uint32_t cpu, uint32_t priority) {
  bh_thread_t *thread = sched_smp_check_create_probe(entry, cpu);
  if (thread == NULL) {
    return NULL;
  }
  if (priority != 0U) {
    thread->priority = priority;
    thread->base_priority = priority;
  }
  return sched_enqueue(thread, cpu) == 0 ? thread : NULL;
}

/* Until the word has the value. It sleeps, or only yields where the answer is measured. */
static bool wait_for(const uint32_t *word, uint32_t value, bool sleeps) {
  const bh_kdeadline_t limit = bh_deadline_after_ns(RT_LIMIT_NS);
  while (get(word) != value) {
    if (bh_deadline_expired(limit)) {
      return false;
    }
    if (sleeps) {
      sched_sleep(1U);
    } else {
      bh_thread_yield();
    }
  }
  return true;
}

static bool wake_often(void) {
  for (uint32_t i = 1; i <= RT_SAMPLES; ++i) {
    if (!wait_for(&g_waiting, i, false)) {
      return false;
    }
    /* Time to leave the CPU: a wake before that would find it still running */
    const bh_kdeadline_t settled = bh_deadline_after_ns(RT_SETTLE_NS);
    while (!bh_deadline_expired(settled)) {
      bh_thread_yield();
    }
    const uint64_t begin = bh_ktime_now();
    sched_wakeup(g_sleeper);
    if (!wait_for(&g_ran, i, false)) {
      return false;
    }
    g_samples[i - 1U] = g_ran_at - begin;
  }
  return true;
}

static bool run(const char *name, void (*entry)(void), uint32_t cpu, bool busy) {
  g_waiting = 0U;
  g_ran = 0U;
  g_stop = 0U;
  g_left = 0U;
  const uint32_t started = 1U + (busy ? 1U : 0U);
  if (busy && start(compute, cpu, 0U) == NULL) {
    smp_bench_not_measured(name);
    return false;
  }
  g_sleeper = start(entry, cpu, RT_PRIORITY);
  bool ok = g_sleeper != NULL &&
            (entry == sleeper ? wake_often() : wait_for(&g_ran, RT_SAMPLES, true));
  set(&g_stop, 1U);
  ok = wait_for(&g_left, started, true) && ok;
  sched_sleep(2U); /* so that the thread slots are free again */
  if (!ok) {
    smp_bench_not_measured(name);
    return false;
  }
  smp_bench_report(name, g_samples, RT_SAMPLES);
  return true;
}

bool smp_bench_run_rt(uint32_t online) {
  bool ok = run("rt.wakeup.here", sleeper, 0U, false);
  if (ok && online > 1U) {
    ok = run("rt.wakeup.other_cpu", sleeper, 1U, false) &&
         run("rt.wakeup.other_cpu_busy", sleeper, 1U, true) &&
         run("rt.period_error.other_cpu", periodic, 1U, false) &&
         run("rt.period_error.other_cpu_busy", periodic, 1U, true);
  }
  return ok;
}
