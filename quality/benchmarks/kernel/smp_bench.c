#include "capability.h"
#include "console/console_core.h"
#include "hal/hal_boot.h"
#include "hal/hal_pt.h"
#include "mm.h"
#include "mm/tlb.h"
#include "sched/sched.h"
#include "sched_internal.h"
#include "slab.h"
#include "smp_bench.h"
#include "time/ktime.h"

/*
 * Benchmark builds only (BHARAT_SMP_BENCHMARK). Measures what kernel operations cost on
 * one CPU and across CPUs, from a kernel thread on CPU 0 after all programs are quiet.
 * tools/bench/run_smp_bench.py reads the output. Results that are not better than the
 * clock's own cost, or that vary a lot, show up as such in min, median and max.
 */
#define BENCH_SAMPLES 201U
#define BENCH_QUIET_TICKS 2000U
#define BENCH_QUIET_TRIES 60U
#if UINTPTR_MAX > UINT32_MAX
#define BENCH_VA (g_kernel_virt_offset + 0x1000400000ULL)
#else
#define BENCH_VA 0xE0200000ULL
#endif

extern address_space_t kernel_space;
extern const virt_addr_t g_kernel_virt_offset;

static uint64_t g_samples[BENCH_SAMPLES];
capability_table_t *g_bench_tables[MAX_CPUS];
static bh_cap_locator_t g_offer; /* a capability of CPU 1 */
static uint32_t g_ready;
static uint32_t g_ran;
static uint32_t g_root;
static uint32_t g_copy;
static phys_addr_t g_page;
static uint32_t g_online;

typedef bool (*bench_step_t)(void);

static size_t put_text(char *line, size_t n, const char *text) {
  while (*text != '\0') {
    line[n++] = *text++;
  }
  return n;
}

static size_t put_number(char *line, size_t n, uint64_t value) {
  char digits[20];
  uint32_t used = 0U;
  do {
    digits[used++] = (char)('0' + value % 10U);
    value /= 10U;
  } while (value != 0U);
  line[n++] = ' ';
  while (used != 0U) {
    line[n++] = digits[--used];
  }
  return n;
}

void smp_bench_report(const char *name, uint64_t *samples, uint32_t count) {
  for (uint32_t i = 1; i < count; ++i) {
    uint64_t value = samples[i];
    uint32_t at = i;
    while (at != 0U && samples[at - 1U] > value) {
      samples[at] = samples[at - 1U];
      --at;
    }
    samples[at] = value;
  }
  char line[128];
  size_t n = put_text(line, 0U, "SMP_BENCH: kernel.");
  n = put_text(line, n, name);
  n = put_number(line, n, samples[0]);
  n = put_number(line, n, samples[count / 2U]);
  n = put_number(line, n, samples[count - 1U]);
  line[n++] = '\n';
  console_write_raw(line, n);

  /* How many samples, and what 50, 95 and 99 percent of them do not exceed */
  static const uint32_t percents[] = {50U, 95U, 99U};
  n = put_text(line, 0U, "SMP_BENCH_TAIL: kernel.");
  n = put_text(line, n, name);
  n = put_number(line, n, count);
  for (uint32_t i = 0; i < 3U; ++i) {
    n = put_number(line, n, samples[(count * percents[i] + 99U) / 100U - 1U]);
  }
  line[n++] = '\n';
  console_write_raw(line, n);
}

void smp_bench_not_measured(const char *name) {
  char line[128];
  size_t n = put_text(line, 0U, "SMP_BENCH: NOT_MEASURED kernel.");
  n = put_text(line, n, name);
  line[n++] = '\n';
  console_write_raw(line, n);
}

/* prepare and clean_up are not measured. Each sample is one operation. */
static bool measure(const char *name, bench_step_t prepare, bench_step_t step,
                    bench_step_t clean_up) {
  for (uint32_t i = 0; i < BENCH_SAMPLES; ++i) {
    bool ok = prepare == NULL || prepare();
    uint64_t begin = bh_ktime_now();
    ok = ok && step();
    g_samples[i] = bh_ktime_now() - begin;
    if (!ok || (clean_up != NULL && !clean_up())) {
      smp_bench_not_measured(name);
      return false;
    }
  }
  smp_bench_report(name, g_samples, BENCH_SAMPLES);
  return true;
}

static bool nothing(void) { return true; }

/* --- Threads --- */

static bool yield(void) {
  bh_thread_yield();
  return true;
}

static void short_thread(void) { __atomic_store_n(&g_ran, 1U, __ATOMIC_RELEASE); }

static bool run_thread_on(uint32_t cpu) {
  g_ran = 0U;
  bh_thread_t *thread = sched_smp_check_create_probe(short_thread, cpu);
  if (thread == NULL || sched_enqueue(thread, cpu) != 0) {
    return false;
  }
  bh_kdeadline_t limit = bh_deadline_after_ns(1000U * BH_KTIME_NS_PER_MS);
  while (__atomic_load_n(&g_ran, __ATOMIC_ACQUIRE) == 0U) {
    if (bh_deadline_expired(limit)) {
      return false;
    }
    bh_thread_yield();
  }
  return true;
}

static bool run_thread_here(void) { return run_thread_on(0U); }
static bool run_thread_there(void) { return run_thread_on(1U); }

/* Until the slot and the stack of the thread are free again */
static bool run_thread_to_its_end(void) {
  bh_thread_t *thread = sched_smp_check_create_probe(short_thread, 0U);
  if (thread == NULL) {
    return false;
  }
  const uint64_t id = thread->thread_id;
  if (sched_enqueue(thread, 0U) != 0) {
    return false;
  }
  bh_kdeadline_t limit = bh_deadline_after_ns(1000U * BH_KTIME_NS_PER_MS);
  while (sched_thread_exists(id)) {
    if (bh_deadline_expired(limit)) {
      return false;
    }
    bh_thread_yield();
  }
  return true;
}

/* An address space and a capability table, without an image and threads */
static bool create_and_destroy_process(void) {
  bh_process_t *process = process_create("bench");
  return process != NULL && process_destroy(process) == K_OK;
}

static void report_size(const char *name, uint64_t bytes) {
  char line[128];
  size_t n = put_text(line, 0U, "SMP_BENCH_SIZE: kernel.");
  n = put_text(line, n, name);
  n = put_number(line, n, bytes);
  line[n++] = '\n';
  console_write_raw(line, n);
}

static bool report_sizes(void) {
  bh_process_t *process = process_create("bench");
  if (process == NULL) {
    return false;
  }
  report_size("thread.slot", sizeof(thread_slot_t));
  report_size("thread.stack", KERNEL_STACK_SIZE);
  report_size("process.slot", sizeof(process_slot_t));
  report_size("process.charged_when_empty", __atomic_load_n(&process->account->used, __ATOMIC_RELAXED));
  return process_destroy(process) == K_OK;
}

/* So that the thread slots of earlier samples are free again */
static bool settle(void) {
  sched_sleep(2U);
  return true;
}

static bool move_to(uint32_t cpu) {
  if (sched_set_affinity(sched_current_thread()->thread_id, 1U << cpu) != 0) {
    return false;
  }
  bh_thread_yield();
  return sched_current_core_or_panic() == cpu;
}

static bool move_and_return(void) { return move_to(1U) && move_to(0U); }

/* --- Capabilities --- */

static bool look_up(void) {
  return cap_table_lookup(g_bench_tables[0], g_root, CAP_TYPE_MEMORY, CAP_RIGHT_MEMORY_MAP, NULL) == 0;
}

static bool grant_root(void) {
  return cap_table_grant(g_bench_tables[0], CAP_TYPE_MEMORY, g_page, BENCH_RIGHTS, &g_root) == 0;
}

static bool share_with(uint32_t cpu) {
  return cap_table_delegate(g_bench_tables[0], g_bench_tables[cpu], g_root, BENCH_RIGHTS, &g_copy) == 0;
}

static bool share_here(void) { return share_with(0U); }
static bool share_there(void) { return share_with(1U); }

static bool grant_and_share_here(void) { return grant_root() && share_here(); }
static bool grant_and_share_there(void) { return grant_root() && share_there(); }

static bool grant_and_share_everywhere(void) {
  bool ok = grant_root();
  for (uint32_t cpu = 1; cpu < g_online && ok; ++cpu) {
    ok = share_with(cpu);
  }
  return ok;
}

static bool revoke_root(void) { return cap_table_revoke(g_bench_tables[0], g_root) == 0; }

static bool fetch(void) {
  return bh_cap_transfer_install(&g_offer, g_bench_tables[0], BENCH_RIGHTS, &g_copy) == K_OK;
}

static bool revoke_copy(void) { return cap_table_revoke(g_bench_tables[0], g_copy) == 0; }

/* --- Small allocations --- */

#define BENCH_OBJECT_SIZE 32U
#define BENCH_OBJECTS 32U /* more than a CPU keeps for itself, so the shared cache is searched */
#define BENCH_HELD_OBJECTS 4096U /* 32 pages */

typedef struct bench_object { struct bench_object *next; } bench_object_t;
static bench_object_t *g_objects;
static bench_object_t *g_held;

static bool allocate_objects(bench_object_t **list, uint32_t count) {
  for (uint32_t i = 0; i < count; ++i) {
    bench_object_t *object = kmalloc(BENCH_OBJECT_SIZE);
    if (object == NULL) {
      return false;
    }
    object->next = *list;
    *list = object;
  }
  return true;
}

static bool free_objects(bench_object_t **list) {
  while (*list != NULL) {
    bench_object_t *object = *list;
    *list = object->next;
    kfree(object);
  }
  return true;
}

static bool allocate_and_free(void) {
  return allocate_objects(&g_objects, BENCH_OBJECTS) && free_objects(&g_objects);
}

static bool measure_allocations(void) {
  bool ok = measure("allocate_and_free.32_objects", NULL, allocate_and_free, NULL);
  ok = allocate_objects(&g_held, BENCH_HELD_OBJECTS) && ok;
  ok = measure("allocate_and_free.behind_full_pages", NULL, allocate_and_free, NULL) && ok;
  (void)free_objects(&g_objects);
  return free_objects(&g_held) && ok;
}

/* --- Mappings --- */

#if !defined(BHARAT_PROFILE_MPU_ONLY)
static bool map_page(void) {
  return hal_pt_map_range(kernel_space.root_pt, BENCH_VA, g_page, PAGE_SIZE,
                          HAL_PT_FLAG_READ | HAL_PT_FLAG_WRITE) == 0;
}

static bool unmap_page(void) {
  return hal_pt_unmap_range(kernel_space.root_pt, BENCH_VA, PAGE_SIZE) == 0 &&
         tlb_invalidate_all(&kernel_space, BENCH_VA, PAGE_SIZE, TLB_INV_RANGE) == 0;
}
#endif

static bool run_all(void) {
  bool ok = grant_root();
  ok = measure("clock", NULL, nothing, NULL) && ok;
  ok = measure("yield", NULL, yield, NULL) && ok;
  ok = measure("thread_run.same_cpu", NULL, run_thread_here, settle) && ok;
  ok = measure("thread_life.same_cpu", NULL, run_thread_to_its_end, NULL) && ok;
  ok = measure("process_life.empty", NULL, create_and_destroy_process, NULL) && ok;
  ok = report_sizes() && ok;
  ok = measure("cap_lookup", NULL, look_up, NULL) && ok;
  ok = measure("cap_share.same_cpu", NULL, share_here, revoke_copy) && ok;
  ok = revoke_root() && ok;
  ok = measure("cap_revoke.same_cpu", grant_and_share_here, revoke_root, NULL) && ok;
#if !defined(BHARAT_PROFILE_MPU_ONLY)
  ok = measure("unmap_page_and_flush", map_page, unmap_page, NULL) && ok;
#endif
  ok = measure_allocations() && ok;
  if (g_online > 1U) {
    ok = measure("thread_run.other_cpu", NULL, run_thread_there, settle) && ok;
    ok = measure("thread_move.there_and_back", NULL, move_and_return, NULL) && ok;
    ok = measure("cap_share.other_cpu", grant_root, share_there, revoke_root) && ok;
    ok = measure("cap_revoke.one_other_cpu", grant_and_share_there, revoke_root, NULL) && ok;
    ok = measure("cap_revoke.all_cpus", grant_and_share_everywhere, revoke_root, NULL) && ok;
    ok = measure("cap_fetch.other_cpu", NULL, fetch, revoke_copy) && ok;
  }
  ok = smp_bench_run_kmem(g_online) && ok;
  ok = smp_bench_run_rt(g_online) && ok;
  return smp_bench_run_load(g_online) && ok;
}

static void finish(bool ok) {
  static const char done[] = "SMP_BENCH: COMPLETE\n";
  static const char failed[] = "SMP_BENCH: INCOMPLETE\n";
  console_write_raw(ok ? done : failed, ok ? sizeof(done) - 1U : sizeof(failed) - 1U);
}

/* A program that has nothing to do is blocked or sleeps. One that measures hardly ever
 * is, because it waits only while a service works for it. */
static bool a_program_works(void) {
  for (uint32_t cpu = 0; cpu < g_online; ++cpu) {
    const thread_slot_t *slots = (const thread_slot_t *)g_cpu_locals[cpu].runqueue.threads;
    for (uint32_t i = 0; i < SCHED_MAX_THREADS; ++i) {
      thread_state_t state = __atomic_load_n(&slots[i].thread.state, __ATOMIC_RELAXED);
      if (slots[i].in_use != 0U && slots[i].thread.first_user_entry_valid &&
          state != THREAD_STATE_BLOCKED && state != THREAD_STATE_SLEEPING &&
          state != THREAD_STATE_TERMINATED) {
        return true;
      }
    }
  }
  return false;
}

static bool wait_until_programs_are_quiet(void) {
  for (uint32_t tries = 0; tries < BENCH_QUIET_TRIES; ++tries) {
    uint32_t busy = 0U;
    for (uint32_t i = 0; i < BENCH_QUIET_TICKS; ++i) {
      sched_sleep(1U);
      busy += a_program_works() ? 1U : 0U;
    }
    if (busy < BENCH_QUIET_TICKS / 20U) {
      return true;
    }
  }
  return false;
}

static void bench_thread(void) {
  uint32_t core = sched_current_core_or_panic();
  uint32_t offered;
  g_page = core == 0U ? mm_alloc_page(NUMA_NODE_ANY) : g_page;
  g_bench_tables[core] = cap_table_create();
  if (core == 1U) {
    (void)cap_table_grant(g_bench_tables[1], CAP_TYPE_MEMORY, 0x1000U, BENCH_RIGHTS, &offered);
    (void)bh_cap_transfer_capture(g_bench_tables[1], offered, BENCH_RIGHTS, &g_offer);
  }
  __atomic_fetch_or(&g_ready, 1U << core, __ATOMIC_RELEASE);
  if (core != 0U) {
    return; /* the table stays, and the CPU is idle while CPU 0 measures */
  }
  while (__atomic_load_n(&g_ready, __ATOMIC_ACQUIRE) != (1U << g_online) - 1U) {
    sched_sleep(1U);
  }
  finish(wait_until_programs_are_quiet() && run_all());
}

void smp_bench_start(uint32_t core) {
  static bool started[MAX_SUPPORTED_CORES];
  uint32_t online = bh_smp_get_online_core_count();
  if (started[core] || online > 31U) {
    return;
  }
  started[core] = true;
  g_online = online;
  bh_thread_t *thread = sched_smp_check_create_probe(bench_thread, core);
  if (thread != NULL) {
    (void)sched_enqueue(thread, core);
  }
}
