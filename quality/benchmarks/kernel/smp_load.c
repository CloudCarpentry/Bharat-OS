#include "capability.h"
#include "mm.h"
#include "mm/tlb.h"
#include "sched/sched.h"
#include "sched_internal.h"
#include "slab.h"
#include "smp_bench.h"
#include "time/ktime.h"

/*
 * What an operation costs while other CPUs do the same, or compute. Every case first runs
 * with one CPU, so the results compare directly. "compute" uses nothing that CPUs share:
 * if it gets slower with more CPUs, the host does, and the other cases with it.
 *
 * Kernel threads are not preempted, so a CPU whose kernel thread computes for seconds would
 * answer nobody, and count as silent. "others_compute" therefore yields every few
 * microseconds. smp_bench_user.c measures next to programs that never yield.
 */
#define LOAD_SAMPLES 101U
#define LOAD_MAX_CPUS 4U
#define LOAD_LIMIT_NS (20000U * (uint64_t)BH_KTIME_NS_PER_MS)

extern address_space_t kernel_space;

typedef bool (*load_step_t)(uint32_t me);

typedef struct {
  const char *name;
  load_step_t step;
  uint32_t batch; /* steps in one sample */
  uint32_t first; /* the first CPU that works */
} load_case_t;

static uint64_t g_samples[LOAD_MAX_CPUS * LOAD_SAMPLES];
static const load_case_t *g_case;
static uint32_t g_online;
static uint32_t g_measure; /* CPUs that run the case; the other workers only compute */
static uint32_t g_arrived;
static uint32_t g_go;
static uint32_t g_done;
static uint32_t g_left;
static uint32_t g_failed;

static bool compute(uint32_t me) {
  uint32_t value = me + 1U;
  for (uint32_t i = 0; i < 2000U; ++i) {
    value = value * 1664525U + 1013904223U;
    __asm__ volatile("" : "+r"(value));
  }
  return true;
}

/* Before a lookup went straight to its slot it searched the table from the start. So that a
 * comparison with older builds stays fair, all CPUs look up the same slot. Free slots are
 * handed out in turn, so every slot comes up. */
#define LOAD_SLOT_ID 16U

static bool grant_in_slot(capability_table_t *table, uint32_t *out) {
  for (uint32_t i = 0; i < 2U * cap_table_slots(table); ++i) {
    if (cap_table_grant(table, CAP_TYPE_MEMORY, 0x1000U, BENCH_RIGHTS, out) != 0) {
      return false;
    }
    if ((*out & 0xFFFFU) == LOAD_SLOT_ID) {
      return true;
    }
    if (cap_table_revoke(table, *out) != 0) {
      return false;
    }
  }
  return false;
}

static bool look_up(uint32_t me) {
  static uint32_t own[LOAD_MAX_CPUS]; /* granted once, and kept */
  static bool granted[LOAD_MAX_CPUS];
  if (!granted[me]) {
    if (!grant_in_slot(g_bench_tables[me], &own[me])) {
      return false;
    }
    granted[me] = true;
  }
  return cap_table_lookup(g_bench_tables[me], own[me], CAP_TYPE_MEMORY, CAP_RIGHT_MEMORY_MAP,
                          NULL) == 0;
}

static bool page(uint32_t me) {
  (void)me;
  phys_addr_t address = mm_alloc_page(NUMA_NODE_ANY);
  if (address == 0U) {
    return false;
  }
  mm_free_page(address);
  return true;
}

static bool small_object(uint32_t me) {
  (void)me;
  void *object = kmalloc(64U);
  if (object == NULL) {
    return false;
  }
  kfree(object);
  return true;
}

static bool yield(uint32_t me) {
  (void)me;
  bh_thread_yield();
  return true;
}

static bool move_to(uint32_t cpu) {
  if (sched_set_affinity(sched_current_thread()->thread_id, 1U << cpu) != 0) {
    return false;
  }
  bh_thread_yield();
  return sched_current_core_or_panic() == cpu;
}

static bool move(uint32_t me) { return move_to((me + 1U) % g_online) && move_to(me); }

static bool share_and_revoke(uint32_t me, uint32_t with) {
  uint32_t root = 0;
  uint32_t copy = 0;
  if (cap_table_grant(g_bench_tables[me], CAP_TYPE_MEMORY, 0x1000U, BENCH_RIGHTS, &root) != 0) {
    return false;
  }
  bool ok = cap_table_delegate(g_bench_tables[me], g_bench_tables[with], root, BENCH_RIGHTS,
                               &copy) == 0;
  return cap_table_revoke(g_bench_tables[me], root) == 0 && ok;
}

static bool share_with_next(uint32_t me) { return share_and_revoke(me, (me + 1U) % g_online); }
static bool share_with_cpu0(uint32_t me) { return share_and_revoke(me, 0U); }

#if !defined(BHARAT_PROFILE_MPU_ONLY)
static bool flush(uint32_t me) {
  /* Nothing is mapped there. The flush does not know. */
  return tlb_invalidate_all(&kernel_space, 0x1000U * (me + 1U), PAGE_SIZE, TLB_INV_RANGE) == 0;
}
#endif

static const load_case_t g_cases[] = {
    {"compute", compute, 5U, 0U},
    {"cap_lookup", look_up, 50U, 0U},
    {"page_alloc_and_free", page, 10U, 0U},
    {"kmalloc_and_free", small_object, 10U, 0U},
    {"yield", yield, 10U, 0U},
    {"thread_move", move, 1U, 0U},
    {"cap_share_and_revoke.next_cpu", share_with_next, 1U, 0U},
    {"cap_share_and_revoke.cpu0", share_with_cpu0, 1U, 1U},
#if !defined(BHARAT_PROFILE_MPU_ONLY)
    {"tlb_flush", flush, 1U, 0U},
#endif
};

static bool wait_for(const uint32_t *mask, uint32_t expected) {
  bh_kdeadline_t limit = bh_deadline_after_ns(LOAD_LIMIT_NS);
  while ((__atomic_load_n(mask, __ATOMIC_ACQUIRE) & expected) != expected) {
    if (bh_deadline_expired(limit)) {
      return false;
    }
    sched_sleep(1U);
  }
  return true;
}

static void work(void) {
  const uint32_t me = sched_current_core_or_panic();
  const load_case_t *c = g_case;
  const uint32_t measure = g_measure;
  const bool measures = (measure & (1U << me)) != 0U;
  uint64_t *samples = &g_samples[(me - c->first) * LOAD_SAMPLES];
  bool ok = c->step(me); /* what a first use costs is not the question */

  __atomic_fetch_or(&g_arrived, 1U << me, __ATOMIC_RELEASE);
  while (__atomic_load_n(&g_go, __ATOMIC_ACQUIRE) == 0U) {
    bh_thread_yield();
  }
  for (uint32_t i = 0; measures && ok && i < LOAD_SAMPLES; ++i) {
    uint64_t begin = bh_ktime_now();
    for (uint32_t k = 0; k < c->batch && ok; ++k) {
      ok = c->step(me);
    }
    samples[i] = (bh_ktime_now() - begin) / c->batch;
  }
  if (!ok) {
    __atomic_store_n(&g_failed, 1U, __ATOMIC_RELEASE);
  }
  if (measures) {
    __atomic_fetch_or(&g_done, 1U << me, __ATOMIC_RELEASE);
  }
  /* Keep up the load until the slowest CPU has all its samples */
  while ((__atomic_load_n(&g_done, __ATOMIC_ACQUIRE) & measure) != measure) {
    if (measures && ok) {
      (void)c->step(me);
    } else {
      (void)compute(me);
      bh_thread_yield();
    }
  }
  __atomic_fetch_or(&g_left, 1U << me, __ATOMIC_RELEASE);
}

/* Reports kernel.load.<case>.<how> */
static bool run_case(const load_case_t *c, const char *how, uint32_t workers, uint32_t measuring) {
  char name[96];
  uint32_t n = 0;
  const char *parts[] = {"load.", c->name, ".", how};
  for (uint32_t p = 0; p < sizeof(parts) / sizeof(parts[0]); ++p) {
    for (const char *s = parts[p]; *s != '\0' && n < sizeof(name) - 1U; ++s) {
      name[n++] = *s;
    }
  }
  name[n] = '\0';

  const uint32_t all = ((1U << workers) - 1U) << c->first;
  g_case = c;
  g_measure = ((1U << measuring) - 1U) << c->first;
  g_arrived = 0U;
  g_go = 0U;
  g_done = 0U;
  g_left = 0U;
  g_failed = 0U;
  uint32_t started = 0U;
  for (uint32_t cpu = c->first; cpu < c->first + workers; ++cpu) {
    bh_thread_t *thread = sched_smp_check_create_probe(work, cpu);
    if (thread != NULL && sched_enqueue(thread, cpu) == 0) {
      started |= 1U << cpu;
    }
  }
  bool ok = started == all && wait_for(&g_arrived, all);
  __atomic_store_n(&g_go, 1U, __ATOMIC_RELEASE);
  /* The workers use g_case, so the next case must not start before they have left */
  if (!wait_for(&g_left, started) || !ok || g_failed != 0U) {
    smp_bench_not_measured(name);
    return false;
  }
  sched_sleep(2U); /* so that their thread slots are free again */
  smp_bench_report(name, g_samples, measuring * LOAD_SAMPLES);
  return true;
}

bool smp_bench_run_load(uint32_t online) {
  static const char *const names[] = {"cpus_1", "cpus_2", "cpus_3", "cpus_4"};
  g_online = online;
  for (uint32_t i = 0; i < sizeof(g_cases) / sizeof(g_cases[0]); ++i) {
    const load_case_t *c = &g_cases[i];
    uint32_t most = online - c->first;
    if (most > LOAD_MAX_CPUS) {
      most = LOAD_MAX_CPUS;
    }
    for (uint32_t cpus = 1; cpus <= most; ++cpus) {
      if ((cpus <= 2U || cpus == most) && !run_case(c, names[cpus - 1U], cpus, cpus)) {
        return false; /* workers may be left behind */
      }
    }
    if (most > 1U && !run_case(c, "others_compute", most, 1U)) {
      return false;
    }
  }
  return true;
}
