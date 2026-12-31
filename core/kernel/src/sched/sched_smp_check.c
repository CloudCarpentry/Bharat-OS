#include "sched/sched.h"
#include "sched_internal.h"
#include "hal/hal_boot.h"
#include "hal/hal_ipi.h"
#include "hal/hal_memops.h"
#include "hal/hal_timer.h"
#include "console/console_core.h"
#include "capability/cap_smp_check.h"
#include "mm/rt_pool.h"
#include "mm/tlb_smp_check.h"
#include "slab.h"

/*
 * Boot-time proof that every online CPU schedules threads and exchanges
 * interrupts. Each CPU sets only its own bit, from its own monitor thread or
 * interrupt handler, so a CPU that is merely ONLINE never appears in a mask.
 */
#define SMP_CHECK_POLL_TICKS 20U
#if defined(BHARAT_PROFILE_MPU_ONLY)
#define SMP_CHECK_HAS_TLB 0 /* protected, not translated: nothing can be stale */
#else
#define SMP_CHECK_HAS_TLB 1
#endif
#define SMP_CHECK_MAX_POLLS 100U

static uint32_t g_ran_mask;  /* a thread ran, slept on the local tick and woke, and memory
                              * is copied with the routine for this CPU, not bytewise */
static uint32_t g_ping_mask; /* a HAL_IPI_NOP was handled */
static uint32_t g_exit_mask; /* threads created here exited here and next door */
static uint32_t g_move_mask; /* threads created here moved through every CPU */
static uint32_t g_tlb_mask;  /* never used a mapping that another CPU removed */
static uint32_t g_cap_mask;  /* shared capabilities, and none outlived a revoke */
#if defined(BHARAT_KMEM_RT_STRICT)
static uint32_t g_rt_memory_mask; /* a real-time thread got what is reserved, and then nothing */
#endif
static uint32_t g_timer_mask; /* the timer kept to near, far, past and endless times */

static uint32_t g_move_laps[MAX_SUPPORTED_CORES];
static uint32_t g_move_errors;
static uint32_t g_exit_runs[MAX_SUPPORTED_CORES];

/* Two threads per round, so this needs more slots than the 128 a CPU has and only
 * finishes if exited threads are really freed. */
#define SMP_CHECK_EXIT_ROUNDS 70U
#define SMP_CHECK_MOVE_LAPS 10U
#define SMP_CHECK_MOVE_KILLS 20U

void sched_smp_check_ping(void) {
  uint32_t core = sched_current_core_or_panic();
  __atomic_fetch_or(&g_ping_mask, 1U << core, __ATOMIC_RELEASE);
  if (core != 0U) {
    hal_ipi_send(0U, HAL_IPI_NOP); /* proves the way back */
  }
}

static void print_mask(const char *name, uint32_t mask);

static bool wait_for_mask(const uint32_t *mask, uint32_t expected) {
  for (uint32_t i = 0; i < SMP_CHECK_MAX_POLLS; ++i) {
    if ((__atomic_load_n(mask, __ATOMIC_ACQUIRE) & expected) == expected) {
      return true;
    }
    sched_sleep(SMP_CHECK_POLL_TICKS);
  }
  return false;
}

/* The probes visit every CPU, also the ones a real-time partition reserves. They count
 * what happens per CPU, so an idle CPU must not steal one before it starts. */
bh_thread_t *sched_smp_check_create_probe(void (*entry)(void), uint32_t cpu) {
  bh_thread_t *thread = thread_create_detached(NULL, entry);
  if (thread) {
    thread->flags |= BH_THREAD_FLAG_KERNEL_PERCPU;
    thread->affinity_mask = 1U << cpu;
  }
  return thread;
}

static void exit_probe(void) {
  __atomic_fetch_add(&g_exit_runs[sched_current_core_or_panic()], 1U, __ATOMIC_RELAXED);
}

static void sleep_probe(void) {
  exit_probe();
  for (;;) {
    sched_sleep(UINT32_MAX);
  }
}

/* Allows for user programs, which come first and may keep a CPU busy for a while. */
bool sched_smp_check_wait_until_freed(uint64_t tid) {
  for (uint32_t i = 0; i < SMP_CHECK_MAX_POLLS * SMP_CHECK_POLL_TICKS; ++i) {
    if (!sched_thread_exists(tid)) {
      return true;
    }
    sched_sleep(1U);
  }
  return false;
}

/* Creates a thread, runs it on target and waits until this CPU has freed it. The
 * thread either returns or is terminated from here, most often while asleep. */
static bool run_exit_probe(uint32_t target, bool terminate) {
  bh_thread_t *thread = sched_smp_check_create_probe(terminate ? sleep_probe : exit_probe, target);
  if (!thread) {
    return false;
  }
  uint64_t tid = thread->thread_id;
  if (sched_enqueue(thread, target) != 0) {
    return false;
  }
  if (terminate) {
    sched_sleep(2U);
    if (sched_terminate_tid(tid) != K_OK) {
      return false;
    }
  }
  return sched_smp_check_wait_until_freed(tid);
}

/* All CPUs run this at once, so creation, exit and freeing also overlap. */
/* Sets a time and waits for its interrupt. True if it came, and not before the time. */
static bool timer_comes(uint64_t when, uint64_t limit) {
  sched_rq_t *rq = sched_local_rq();
  hal_irq_state_t irq_state = hal_irq_save_disable();
  /* An interrupt of kernel code leaves its tick for later */
  const uint32_t before = __atomic_load_n(&rq->deferred_ticks, __ATOMIC_RELAXED);
  hal_timer_set_next_tick(when);
  hal_irq_restore(irq_state);
  while (__atomic_load_n(&rq->deferred_ticks, __ATOMIC_RELAXED) == before) {
    if (hal_timer_read_counter() >= limit) return false;
  }
  return hal_timer_read_counter() >= when;
}

static void check_timer(uint32_t core) {
  sched_rq_t *rq = sched_local_rq();
  const uint64_t tick = rq->tick_length;
  const uint64_t second = tick * rq->tick_hz;
  uint64_t now = hal_timer_read_counter();
  bool good = timer_comes(now + 1U, now + second) && timer_comes(now, now + second) &&
              timer_comes(0U, now + second);
  now = hal_timer_read_counter();
  good = good && timer_comes(now + 5U * tick, now + second);
  now = hal_timer_read_counter();
  good = good && !timer_comes(UINT64_MAX, now + 3U * tick);

  hal_irq_state_t irq_state = hal_irq_save_disable();
  hal_timer_set_next_tick(rq->tick_time + tick);
  hal_irq_restore(irq_state);
  if (good) __atomic_fetch_or(&g_timer_mask, 1U << core, __ATOMIC_RELEASE);
}

static void check_exit(uint32_t core, uint32_t online) {
  for (uint32_t i = 0; i < SMP_CHECK_EXIT_ROUNDS; ++i) {
    bool terminate = (i % 2U) != 0U;
    if (!run_exit_probe(core, terminate) ||
        !run_exit_probe((core + 1U) % online, terminate)) {
      return;
    }
  }
  if (__atomic_load_n(&g_exit_runs[core], __ATOMIC_RELAXED) >= SMP_CHECK_EXIT_ROUNDS) {
    __atomic_fetch_or(&g_exit_mask, 1U << core, __ATOMIC_RELEASE);
  }
}

/* Moves the calling thread around all CPUs and checks where it wakes up. */
static void walk_one_lap(void) {
  uint64_t tid = sched_current_thread()->thread_id;
  uint32_t online = bh_smp_get_online_core_count();
  uint32_t start = sched_current_core_or_panic();
  for (uint32_t i = 1; i <= online; ++i) {
    uint32_t target = (start + i) % online;
    volatile uint64_t on_stack = tid ^ target;
    if (sched_set_affinity(tid, 1U << target) != 0) {
      __atomic_fetch_add(&g_move_errors, 1U, __ATOMIC_RELAXED);
      sched_sleep(1U); /* the caller may loop for ever */
      return;
    }
    if ((i & 1U) != 0U) {
      bh_thread_yield();
    } else {
      sched_sleep(1U); /* moves after waking on the old CPU */
    }
    if (sched_current_core_or_panic() != target || on_stack != (tid ^ target) ||
        sched_current_thread()->thread_id != tid) {
      __atomic_fetch_add(&g_move_errors, 1U, __ATOMIC_RELAXED);
    }
  }
}

static void move_probe(void) {
  uint32_t home = sched_current_core_or_panic();
  for (uint32_t lap = 0; lap < SMP_CHECK_MOVE_LAPS; ++lap) {
    walk_one_lap();
    __atomic_fetch_add(&g_move_laps[home], 1U, __ATOMIC_RELEASE);
  }
}

static void endless_move_probe(void) {
  for (;;) {
    walk_one_lap();
  }
}

/* All CPUs run this at once, so threads cross each other in every direction. */
static void check_move(uint32_t core) {
  bh_thread_t *thread = sched_smp_check_create_probe(move_probe, core);
  if (!thread || sched_enqueue(thread, core) != 0 ||
      !sched_smp_check_wait_until_freed(thread->thread_id) ||
      __atomic_load_n(&g_move_laps[core], __ATOMIC_ACQUIRE) != SMP_CHECK_MOVE_LAPS) {
    return;
  }
  /* Terminate threads at different points of a move. */
  for (uint32_t i = 0; i < SMP_CHECK_MOVE_KILLS; ++i) {
    thread = sched_smp_check_create_probe(endless_move_probe, core);
    if (!thread || sched_enqueue(thread, core) != 0) {
      return;
    }
    uint64_t tid = thread->thread_id;
    sched_sleep(1U + i);
    if (sched_terminate_tid(tid) != K_OK || !sched_smp_check_wait_until_freed(tid)) {
      return;
    }
  }
  if (__atomic_load_n(&g_move_errors, __ATOMIC_ACQUIRE) == 0U) {
    __atomic_fetch_or(&g_move_mask, 1U << core, __ATOMIC_RELEASE);
  }
}

static void check_tlb(uint32_t core, uint32_t online) {
  if (!SMP_CHECK_HAS_TLB) {
    return;
  }
  if (tlb_smp_check_run(core, online)) {
    __atomic_fetch_or(&g_tlb_mask, 1U << core, __ATOMIC_RELEASE);
  }
}

static void check_cap(uint32_t core, uint32_t online) {
  if (cap_smp_check_run(core, online)) {
    __atomic_fetch_or(&g_cap_mask, 1U << core, __ATOMIC_RELEASE);
  }
}

#if defined(BHARAT_KMEM_RT_STRICT)
/* This thread becomes a real-time thread for a moment. The kernel does not preempt it. */
static void check_rt_memory(uint32_t core) {
  bh_thread_t *self = sched_current_thread();
  const uint32_t priority = self->base_priority;
  const uint32_t refused = rt_pool_refused(core);
  const uint32_t reserved = rt_pool_state(core, RT_POOL_SIZES - 1U).common; /* may be configured as 0 */
  void *first = NULL; /* each block points to the one before it */
  void **block;
  uint32_t count = 0U;
  self->base_priority = SCHED_PRIORITY_BACKGROUND_MAX + 1U;
  while ((block = kmalloc(PAGE_SIZE)) != NULL) {
    *block = first;
    first = block;
    ++count;
  }
  void *large = kmalloc(2U * PAGE_SIZE);
  self->base_priority = priority;
  void *shared = kmalloc(PAGE_SIZE); /* others still get memory */
  const bool ok = count == reserved && large == NULL && shared != NULL &&
                  rt_pool_refused(core) == refused + 2U;
  kfree(shared);
  kfree(large);
  while ((block = first) != NULL) {
    first = *block;
    kfree(block);
  }
  if (ok && rt_pool_state(core, RT_POOL_SIZES - 1U).common == reserved) {
    rt_pool_restart_counts(core);
    __atomic_fetch_or(&g_rt_memory_mask, 1U << core, __ATOMIC_RELEASE);
  }
}
#else
static void check_rt_memory(uint32_t core) { (void)core; }
#endif

/* Every CPU was interrupted while it ran a program. Init or rt-supervisor visits all,
 * one after the other and after its other checks, so this takes longest. */
static void check_user(uint32_t online) {
  uint32_t mask = 0;
  for (uint32_t i = 0; i < 5U * SMP_CHECK_MAX_POLLS * SMP_CHECK_POLL_TICKS; ++i) {
    for (uint32_t cpu = 0; cpu < online; ++cpu) {
      if (__atomic_load_n(&g_cpu_locals[cpu].runqueue.user_ticks, __ATOMIC_RELAXED) != 0U) {
        mask |= 1U << cpu;
      }
    }
    if (mask == (uint32_t)((1ULL << online) - 1U)) {
      break;
    }
    sched_sleep(1U);
  }
  print_mask("SMP_USER_MASK: ", mask);
}

static void print_mask(const char *name, uint32_t mask) {
  static const char hex[] = "0123456789ABCDEF";
  char line[48];
  size_t n = 0;
  while (*name != '\0' && n < 24U) {
    line[n++] = *name++;
  }
  for (int shift = 28; shift >= 0; shift -= 4) {
    line[n++] = hex[(mask >> shift) & 0xFU];
  }
  line[n++] = '\n';
  console_write_raw(line, n);
}

/* Runs once in each CPU's monitor thread; the boot CPU reports. */
void sched_smp_check_run(uint32_t core) {
  static bool done[MAX_SUPPORTED_CORES];
  uint32_t online = bh_smp_get_online_core_count();
  if (!SCHED_HAS_OTHER_CPUS || done[core] || online < 2U || online > 32U) {
    return;
  }
  done[core] = true;

  sched_sleep(1U);
  if (hal_memops_is_registered(sched_current_core_or_panic())) {
    __atomic_fetch_or(&g_ran_mask, 1U << sched_current_core_or_panic(), __ATOMIC_RELEASE);
  }
  check_timer(core);
  if (core != 0U) {
    check_exit(core, online);
    check_move(core);
    check_tlb(core, online);
    check_cap(core, online);
    check_rt_memory(core);
    return;
  }

  uint32_t expected = (online == 32U) ? UINT32_MAX : ((1U << online) - 1U);
  (void)wait_for_mask(&g_ran_mask, expected);
  print_mask("SMP_SCHED_MASK: ", __atomic_load_n(&g_ran_mask, __ATOMIC_ACQUIRE));

  for (uint32_t cpu = 1; cpu < online; ++cpu) {
    hal_ipi_send(cpu, HAL_IPI_NOP);
  }
  (void)wait_for_mask(&g_ping_mask, expected);
  print_mask("SMP_IPI_MASK: ", __atomic_load_n(&g_ping_mask, __ATOMIC_ACQUIRE));

  (void)wait_for_mask(&g_timer_mask, expected);
  print_mask("SMP_TIMER_MASK: ", __atomic_load_n(&g_timer_mask, __ATOMIC_ACQUIRE));

  check_exit(core, online);
  (void)wait_for_mask(&g_exit_mask, expected);
  print_mask("SMP_EXIT_MASK: ", __atomic_load_n(&g_exit_mask, __ATOMIC_ACQUIRE));

  check_move(core);
  (void)wait_for_mask(&g_move_mask, expected);
  print_mask("SMP_MOVE_MASK: ", __atomic_load_n(&g_move_mask, __ATOMIC_ACQUIRE));

  check_tlb(core, online);
  if (SMP_CHECK_HAS_TLB) {
    (void)wait_for_mask(&g_tlb_mask, expected);
    print_mask("SMP_TLB_MASK: ", __atomic_load_n(&g_tlb_mask, __ATOMIC_ACQUIRE));
  }

  check_cap(core, online);
  (void)wait_for_mask(&g_cap_mask, expected);
  print_mask("SMP_CAP_MASK: ", __atomic_load_n(&g_cap_mask, __ATOMIC_ACQUIRE));

  check_rt_memory(core);
#if defined(BHARAT_KMEM_RT_STRICT)
  (void)wait_for_mask(&g_rt_memory_mask, expected);
  print_mask("SMP_RT_MEMORY_MASK: ", __atomic_load_n(&g_rt_memory_mask, __ATOMIC_ACQUIRE));
#endif

  check_user(online);
}
