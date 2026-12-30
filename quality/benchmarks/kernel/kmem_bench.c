#include "mm.h"
#include "sched/sched.h"
#include "sched_internal.h"
#include "slab.h"
#include "smp_bench.h"
#include "time/ktime.h"

/*
 * What single allocations and releases cost: from a CPU's own stock, when it is refilled, when
 * the cache is nearly or completely full, for whole pages, in fragmented memory, on another CPU
 * than the one that allocated, and while all CPUs allocate. The first samples of a series need
 * more, as the kernel gets pages for them. What an emulator shows are observed values and no
 * bounds: the host may stop a CPU of the guest at any time.
 */
#define SAMPLES 401U
#define BLOCKS 512U /* what the largest series holds at once */
#define ROUND 32U   /* more than a CPU keeps for itself */
#define LIMIT_NS (20000U * (uint64_t)BH_KTIME_NS_PER_MS)

static uint64_t g_took[SAMPLES];
static uint64_t g_took_too[SAMPLES];
static void *g_block[BLOCKS];
static uint32_t g_freed;
static uint32_t g_stop;
static uint32_t g_left;

static uint64_t since(uint64_t begin) { return bh_ktime_now() - begin; }

static void release(uint32_t count) {
  while (count != 0U) {
    kfree(g_block[--count]);
    g_block[count] = NULL;
  }
}

/* Rounds of allocations, and then of releases */
static bool series(const char *name, size_t size, bool measure_release) {
  uint32_t taken = 0U;
  while (taken < SAMPLES) {
    for (uint32_t i = 0; i < ROUND; ++i) {
      const uint64_t begin = bh_ktime_now();
      g_block[i] = kmalloc(size);
      const uint64_t took = since(begin);
      if (g_block[i] == NULL) {
        release(i);
        smp_bench_not_measured(name);
        return false;
      }
      if (!measure_release && taken < SAMPLES) g_took[taken++] = took;
    }
    for (uint32_t i = 0; i < ROUND; ++i) {
      const uint64_t begin = bh_ktime_now();
      kfree(g_block[i]);
      const uint64_t took = since(begin);
      g_block[i] = NULL;
      if (measure_release && taken < SAMPLES) g_took[taken++] = took;
    }
  }
  smp_bench_report(name, g_took, SAMPLES);
  return true;
}

#if defined(BHARAT_KMEM_ALLOCATOR_RT_POOL)
/* What a real-time thread still gets when the cache has nothing left */
static bool reserved_objects(void) {
  bh_thread_t *self = sched_current_thread();
  const uint32_t priority = self->priority;
  bool ok = true;
  self->priority = MAX_PRIORITY_LEVELS - 2U;
  for (uint32_t i = 0; i < SAMPLES; ++i) {
    uint64_t begin = bh_ktime_now();
    void *object = kmalloc(1024U);
    g_took[i] = since(begin);
    ok = ok && object != NULL;
    begin = bh_ktime_now();
    kfree(object);
    g_took_too[i] = since(begin);
  }
  self->priority = priority;
  if (!ok) {
    smp_bench_not_measured("kmem.alloc.1024.reserved");
    return false;
  }
  smp_bench_report("kmem.alloc.1024.reserved", g_took, SAMPLES);
  smp_bench_report("kmem.free.1024.reserved", g_took_too, SAMPLES);
  return true;
}
#endif

/* The last free object of the cache for 1024 bytes, and the answer that there is none */
static bool nearly_full(void) {
  uint32_t held = 0U;
  while (held < BLOCKS && (g_block[held] = kmalloc(1024U)) != NULL) ++held;
  if (held == 0U || held == BLOCKS) {
    release(held);
    smp_bench_not_measured("kmem.alloc.1024.last_one");
    return false;
  }
  for (uint32_t i = 0; i < SAMPLES; ++i) {
    const uint64_t begin = bh_ktime_now();
    void *none = kmalloc(1024U);
    g_took[i] = since(begin);
    kfree(none);
  }
  smp_bench_report("kmem.alloc.1024.none_left", g_took, SAMPLES);
#if defined(BHARAT_KMEM_ALLOCATOR_RT_POOL)
  if (!reserved_objects()) return false;
#endif
  for (uint32_t i = 0; i < SAMPLES; ++i) {
    const uint64_t begin = bh_ktime_now();
    kfree(g_block[held - 1U]);
    g_took[i] = since(begin);
    g_block[held - 1U] = kmalloc(1024U);
  }
  smp_bench_report("kmem.free.1024.nearly_full", g_took, SAMPLES);
  for (uint32_t i = 0; i < SAMPLES; ++i) {
    kfree(g_block[held - 1U]);
    const uint64_t begin = bh_ktime_now();
    g_block[held - 1U] = kmalloc(1024U);
    g_took[i] = since(begin);
  }
  smp_bench_report("kmem.alloc.1024.last_one", g_took, SAMPLES);
  release(held);
  return true;
}

/* More pages in a row than a CPU keeps for itself */
static bool many_pages(void) {
  for (uint32_t i = 0; i < SAMPLES; ++i) {
    const uint64_t begin = bh_ktime_now();
    g_block[i] = kmalloc(PAGE_SIZE);
    g_took_too[i] = since(begin);
    if (g_block[i] == NULL) {
      release(i);
      smp_bench_not_measured("kmem.alloc.4096.many");
      return false;
    }
  }
  smp_bench_report("kmem.alloc.4096.many", g_took_too, SAMPLES);
  for (uint32_t i = 0; i < SAMPLES; ++i) {
    const uint64_t begin = bh_ktime_now();
    kfree(g_block[i]);
    g_took[i] = since(begin);
    g_block[i] = NULL;
  }
  smp_bench_report("kmem.free.4096.many", g_took, SAMPLES);
  return true;
}

/* Blocks of two pages, of which every second one is free */
static bool fragmented(void) {
  uint32_t held = 0U;
  while (held < BLOCKS && (g_block[held] = kmalloc(2U * PAGE_SIZE)) != NULL) ++held;
  if (held != BLOCKS) {
    release(held);
    smp_bench_not_measured("kmem.free.8192.fragmented");
    return false;
  }
  for (uint32_t i = 0; i < BLOCKS; i += 2U) {
    kfree(g_block[i]);
    g_block[i] = NULL;
  }
  for (uint32_t i = 0; i < SAMPLES; ++i) {
    const uint32_t at = 1U + 2U * (i % (BLOCKS / 2U));
    const uint64_t begin = bh_ktime_now();
    kfree(g_block[at]);
    g_took[i] = since(begin);
    g_block[at] = kmalloc(2U * PAGE_SIZE);
  }
  smp_bench_report("kmem.free.8192.fragmented", g_took, SAMPLES);
  release(BLOCKS);
  return true;
}

static void free_there(void) {
  for (uint32_t i = 0; i < SAMPLES; ++i) {
    const uint64_t begin = bh_ktime_now();
    kfree(g_block[i]);
    g_took[i] = since(begin);
    g_block[i] = NULL;
  }
  __atomic_store_n(&g_freed, 1U, __ATOMIC_RELEASE);
}

static void allocate_all_the_time(void) {
  void *mine[ROUND / 2U];
  while (__atomic_load_n(&g_stop, __ATOMIC_ACQUIRE) == 0U) {
    for (uint32_t i = 0; i < ROUND / 2U; ++i) mine[i] = kmalloc(1024U);
    for (uint32_t i = 0; i < ROUND / 2U; ++i) kfree(mine[i]);
    bh_thread_yield();
  }
  __atomic_fetch_add(&g_left, 1U, __ATOMIC_RELEASE);
}

static bool start(void (*entry)(void), uint32_t cpu) {
  bh_thread_t *thread = sched_smp_check_create_probe(entry, cpu);
  return thread != NULL && sched_enqueue(thread, cpu) == 0;
}

static bool wait_for(const uint32_t *word, uint32_t value) {
  const bh_kdeadline_t limit = bh_deadline_after_ns(LIMIT_NS);
  while (__atomic_load_n(word, __ATOMIC_ACQUIRE) != value) {
    if (bh_deadline_expired(limit)) return false;
    sched_sleep(1U);
  }
  return true;
}

static bool freed_on_another_cpu(const char *name, size_t size) {
  uint32_t held = 0U;
  while (held < SAMPLES && (g_block[held] = kmalloc(size)) != NULL) ++held;
  g_freed = 0U;
  if (held != SAMPLES || !start(free_there, 1U)) {
    release(held);
    smp_bench_not_measured(name);
    return false;
  }
  if (!wait_for(&g_freed, 1U)) { /* the other CPU may still use the blocks */
    smp_bench_not_measured(name);
    return false;
  }
  smp_bench_report(name, g_took, SAMPLES);
  return true;
}

static bool while_all_allocate(uint32_t online) {
  uint32_t started = 0U;
  g_stop = 0U;
  g_left = 0U;
  for (uint32_t cpu = 1; cpu < online; ++cpu) started += start(allocate_all_the_time, cpu) ? 1U : 0U;
  sched_sleep(2U);
  bool ok = started == online - 1U && series("kmem.alloc.1024.all_cpus", 1024U, false) &&
            series("kmem.free.1024.all_cpus", 1024U, true);
  __atomic_store_n(&g_stop, 1U, __ATOMIC_RELEASE);
  ok = wait_for(&g_left, started) && ok;
  sched_sleep(2U); /* so that the thread slots are free again */
  return ok;
}

/* What the monitor thread does once a second, when there is nothing to return */
static bool housekeeping(void) {
  uint32_t returned = 0U;
  for (uint32_t i = 0; i < 2U; ++i) {
    kmem_return_stock();
    returned += kmem_return_pages();
  }
  if (returned < BLOCKS / 16U) { /* nearly_full() has just left many more */
    smp_bench_not_measured("kmem.housekeeping");
    return false;
  }
  for (uint32_t i = 0; i < SAMPLES; ++i) {
    const uint64_t begin = bh_ktime_now();
    kmem_return_stock();
    (void)kmem_return_pages();
    g_took[i] = since(begin);
  }
  smp_bench_report("kmem.housekeeping", g_took, SAMPLES);
  return true;
}

bool smp_bench_run_kmem(uint32_t online) {
  bool ok = series("kmem.alloc.64", 64U, false);
  ok = series("kmem.free.64", 64U, true) && ok;
  ok = series("kmem.alloc.1024", 1024U, false) && ok;
  ok = series("kmem.free.1024", 1024U, true) && ok;
  ok = series("kmem.alloc.4096", PAGE_SIZE, false) && ok;
  ok = series("kmem.free.4096", PAGE_SIZE, true) && ok;
  ok = series("kmem.alloc.16384", 4U * PAGE_SIZE, false) && ok;
  ok = series("kmem.free.16384", 4U * PAGE_SIZE, true) && ok;
  ok = many_pages() && ok;
  ok = fragmented() && ok;
  if (online > 1U) {
    ok = freed_on_another_cpu("kmem.free.64.other_cpu", 64U) && ok;
    ok = freed_on_another_cpu("kmem.free.4096.other_cpu", PAGE_SIZE) && ok;
    ok = while_all_allocate(online) && ok;
  }
  ok = nearly_full() && ok; /* last, as the cache then has all its pages */
  return housekeeping() && ok;
}
