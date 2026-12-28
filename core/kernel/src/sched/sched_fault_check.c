#include "sched/sched.h"
#include "sched_internal.h"
#include "time/ktime.h"
#include "capability.h"
#include "console/console_core.h"
#include "hal/hal_boot.h"
#include "hal/hal_pt.h"
#include "mm.h"
#include "mm/physmap.h"
#include "mm/tlb.h"
#include "sched/wait_source.h"

/*
 * Test builds only (BHARAT_SMP_FAULT_TEST). The last CPU stops with interrupts disabled
 * while the others depend on it: threads are moving to and from it, capabilities are
 * shared with it, programs end and a mapping is removed. The others must keep working,
 * must not claim success for what the stopped CPU did not confirm, and must clean up
 * once it continues.
 */
#define FAULT_PROBES 4U
#define FAULT_WAIT_TICKS 20000U
#define FAULT_QUIET_TICKS 2000U
#define FAULT_STOP_LIMIT_NS (40ULL * 1000ULL * BH_KTIME_NS_PER_MS)
#define FAULT_RIGHTS (CAP_RIGHT_DELEGATE | CAP_RIGHT_MEMORY_MAP)
#define FAULT_TAG 0xFA000000U
#if UINTPTR_MAX > UINT32_MAX
#define FAULT_VA (g_kernel_virt_offset + 0x1000300000ULL)
#else
#define FAULT_VA 0xE0100000ULL
#endif

extern address_space_t kernel_space;
extern const virt_addr_t g_kernel_virt_offset;

static uint32_t g_last;             /* the CPU that stops */
static uint32_t g_start;            /* the programs have finished their own checks */
static uint32_t g_ready;            /* CPUs whose table exists */
static uint32_t g_prepared;         /* the last CPU may stop for the first or second time */
static uint32_t g_stopped;
static uint32_t g_continue;
static uint32_t g_served_late;      /* what arrived during the first stop has been handled */
static uint32_t g_remapped;         /* the last CPU may read the new page */
static uint32_t g_last_ok;          /* and found it, and only its own capability */
static uint32_t g_storm;
static uint32_t g_failed_line;
static capability_table_t *g_tables[MAX_CPUS];
static bh_cap_locator_t g_offer;    /* a capability of the last CPU */
static uint32_t g_work[MAX_CPUS];   /* threads that ran while the last CPU stood still */

static uint64_t g_probe_tid[FAULT_PROBES];
static uint32_t g_probe_count;
static uint32_t g_probe_inside[FAULT_PROBES];
static uint32_t g_probe_steps;

static uint32_t get(const uint32_t *value) { return __atomic_load_n(value, __ATOMIC_ACQUIRE); }
static void set(uint32_t *value, uint32_t to) { __atomic_store_n(value, to, __ATOMIC_RELEASE); }

static void say(const char *text) {
  size_t n = 0;
  while (text[n] != '\0') {
    ++n;
  }
  console_write_raw(text, n);
}

static bool failed_at(uint32_t line) {
  uint32_t none = 0U;
  if (__atomic_compare_exchange_n(&g_failed_line, &none, line, false, __ATOMIC_ACQ_REL,
                                  __ATOMIC_ACQUIRE)) {
    char text[] = "SMP_STOP: FAILED_AT_LINE 0000\n";
    for (uint32_t i = 0; i < 4U; ++i, line /= 10U) {
      text[sizeof(text) - 3U - i] = (char)('0' + line % 10U);
    }
    say(text);
  }
  return false;
}
#define EXPECT(condition)                                                                    \
  do {                                                                                       \
    if (!(condition)) {                                                                      \
      return failed_at(__LINE__);                                                            \
    }                                                                                        \
  } while (0)

#define WAIT_FOR(condition)                                                                  \
  do {                                                                                       \
    uint32_t ticks = 0;                                                                      \
    while (!(condition)) {                                                                   \
      if (++ticks > FAULT_WAIT_TICKS || get(&g_failed_line) != 0U) {                         \
        return failed_at(__LINE__);                                                          \
      }                                                                                      \
      sched_sleep(1U);                                                                       \
    }                                                                                        \
  } while (0)

static uint32_t entries_in_use(capability_table_t *table) {
  uint32_t count = 0;
  spin_lock(&table->lock);
  for (uint32_t i = 0; i < cap_table_slots(table); ++i) {
    count += cap_table_entry(table, i)->in_use != 0U ? 1U : 0U;
  }
  spin_unlock(&table->lock);
  return count;
}

static bool usable(capability_table_t *table, uint32_t cap) {
  return cap_table_lookup(table, cap, CAP_TYPE_MEMORY, CAP_RIGHT_MEMORY_MAP, NULL) == 0;
}

static const process_slot_t *slot_of(const bh_process_t *process) {
  return (const process_slot_t *)(const void *)((const char *)process -
                                                offsetof(process_slot_t, process));
}

/* ---- Pages ---------------------------------------------------------------------- */

#if defined(BHARAT_PROFILE_MPU_ONLY)
static bool map_page(phys_addr_t page) { (void)page; return true; }
static bool reads(uint32_t tag) { (void)tag; return true; }
static kstatus_t unmap_page(void) { return K_OK; }
#else
static bool map_page(phys_addr_t page) {
  return hal_pt_map_range(kernel_space.root_pt, FAULT_VA, page, PAGE_SIZE,
                          HAL_PT_FLAG_READ | HAL_PT_FLAG_WRITE) == 0;
}
static bool reads(uint32_t tag) {
  return *(const volatile uint32_t *)(uintptr_t)FAULT_VA == tag;
}
static kstatus_t unmap_page(void) {
  phys_addr_t page;
  size_t size;
  uint32_t flags;
  if (hal_pt_query_mapping(kernel_space.root_pt, FAULT_VA, &page, &size, &flags) == 0 &&
      hal_pt_unmap_range(kernel_space.root_pt, FAULT_VA, PAGE_SIZE) != 0) {
    return K_ERR_BAD_STATE;
  }
  return (kstatus_t)tlb_invalidate_all(&kernel_space, FAULT_VA, PAGE_SIZE, TLB_INV_RANGE);
}
#endif

/* ---- Threads -------------------------------------------------------------------- */

/* Moves between the first and the last CPU as often as it can. Must never run twice. */
static void moving_probe(void) {
  bh_thread_t *self = sched_current_thread();
  uint32_t index = __atomic_fetch_add(&g_probe_count, 1U, __ATOMIC_ACQ_REL);
  for (uint32_t i = 0; get(&g_storm) != 0U; ++i) {
    if (__atomic_exchange_n(&g_probe_inside[index], 1U, __ATOMIC_ACQ_REL) != 0U) {
      (void)failed_at(__LINE__);
    }
    __atomic_fetch_add(&g_probe_steps, 1U, __ATOMIC_ACQ_REL);
    uint32_t target = sched_current_core_or_panic() == 0U ? g_last : 0U;
    __atomic_store_n(&g_probe_inside[index], 0U, __ATOMIC_RELEASE);
    (void)sched_migrate_task(self, target);
    if ((i + index) % 2U == 0U) {
      bh_thread_yield();
    } else {
      sched_sleep(1U);
    }
  }
}

static uint32_t g_waiting_probe_stops;
static uint32_t g_waiting_probe_cpu; /* where it last ran, plus one */

static void waiting_probe(void) {
  while (get(&g_waiting_probe_stops) == 0U) {
    set(&g_waiting_probe_cpu, sched_current_core_or_panic() + 1U);
    sched_sleep(1U);
  }
}

static uint32_t g_noticed_probe_waits;
static uint32_t g_noticed_probe_went_on;

/* Sleeps on the last CPU without end, and so notices only what somebody tells it */
static void noticed_probe(void) {
  wait_set_t set_of_none;
  wait_set_begin(&set_of_none, NULL, 0U);
  set(&g_noticed_probe_waits, 1U);
  kstatus_t ended = wait_set_finish(&set_of_none, WAIT_NO_END);
  if (ended != K_ERR_INTERRUPTED || !__atomic_load_n(&sched_current_thread()->notice, __ATOMIC_ACQUIRE)) {
    (void)failed_at(__LINE__);
  }
  set(&g_noticed_probe_went_on, 1U);
}

static void short_probe(void) {
  __atomic_fetch_add(&g_work[sched_current_core_or_panic()], 1U, __ATOMIC_ACQ_REL);
}

static bh_thread_t *start_probe(void (*entry)(void), uint32_t cpu, uint32_t cpus) {
  bh_thread_t *thread = sched_smp_check_create_probe(entry, cpu);
  if (thread) {
    thread->affinity_mask = cpus;
    if (sched_enqueue(thread, cpu) != 0) {
      return NULL;
    }
  }
  return thread;
}

/* ---- Each CPU's part ------------------------------------------------------------ */

static void stand_still(uint32_t time) {
  hal_irq_state_t irq_state = hal_irq_save_disable();
  bh_kdeadline_t limit = bh_deadline_after_ns(FAULT_STOP_LIMIT_NS);
  set(&g_stopped, time);
  while (get(&g_continue) < time && !bh_deadline_expired(limit)) {
    /* Not arch_cpu_relax(), which may serve other CPUs */
  }
  hal_irq_restore(irq_state);
}

static bool run_last_cpu(uint32_t core) {
  uint32_t offered;
  phys_addr_t page = mm_alloc_page(NUMA_NODE_ANY);
  EXPECT(page != 0U && cap_table_grant(g_tables[core], CAP_TYPE_MEMORY, page, FAULT_RIGHTS,
                                       &offered) == 0);
  EXPECT(bh_cap_transfer_capture(g_tables[core], offered, FAULT_RIGHTS, &g_offer) == K_OK);
  __atomic_fetch_or(&g_ready, 1U << core, __ATOMIC_RELEASE);

  WAIT_FOR(get(&g_prepared) != 0U);
  uint32_t before = entries_in_use(g_tables[core]);
  stand_still(1U);
  /* The share that arrived too late is served, and then taken back */
  WAIT_FOR(get(&g_served_late) != 0U);
  WAIT_FOR(entries_in_use(g_tables[core]) == before);

  EXPECT(reads(FAULT_TAG));
  WAIT_FOR(get(&g_prepared) == 2U);
  stand_still(2U);

  WAIT_FOR(get(&g_remapped) != 0U);
  EXPECT(reads(FAULT_TAG + 1U));
  /* Neither what it was given late nor what was revoked meanwhile */
  WAIT_FOR(entries_in_use(g_tables[core]) == 1U);
  EXPECT(usable(g_tables[core], offered));
  EXPECT(cap_table_revoke(g_tables[core], offered) == 0);
  EXPECT(cap_table_destroy(g_tables[core]) == K_OK);
  mm_free_page(page);
  set(&g_last_ok, 1U);
  return true;
}

/* The CPUs between the first and the last use each other as usual. */
static bool run_other_cpu(uint32_t core) {
  __atomic_fetch_or(&g_ready, 1U << core, __ATOMIC_RELEASE);
  WAIT_FOR(get(&g_stopped) == 2U);
  for (uint32_t i = 0; get(&g_continue) < 2U && get(&g_failed_line) == 0U; ++i) {
    uint32_t next = (core + i) % g_last;
    bh_thread_t *thread = start_probe(short_probe, next, 1U << next);
    EXPECT(thread != NULL);
    uint64_t tid = thread->thread_id;
    /* The first CPU runs nothing else while it waits for an answer to a TLB flush */
    WAIT_FOR(!sched_thread_exists(tid));
  }
  WAIT_FOR(get(&g_last_ok) != 0U);
  EXPECT(entries_in_use(g_tables[core]) == 0U);
  EXPECT(cap_table_destroy(g_tables[core]) == K_OK);
  return true;
}

/* Programs that still check something would report the stop as their own failure. Some of
 * them mostly wait, but each check starts new programs all the time. */
static bool wait_until_programs_are_quiet(uint32_t online) {
  uint32_t before;
  uint32_t now = 0U;
  uint64_t created;
  uint32_t tries = 0U;
  do {
    before = now;
    now = 0U;
    created = sched_processes_created();
    sched_sleep(FAULT_QUIET_TICKS);
    for (uint32_t cpu = 0; cpu < online; ++cpu) {
      now += (uint32_t)__atomic_load_n(&g_cpu_locals[cpu].runqueue.user_ticks,
                                       __ATOMIC_RELAXED);
    }
    EXPECT(++tries < 30U);
  } while (now - before > FAULT_QUIET_TICKS / 20U || created != sched_processes_created());
  return true;
}

/* A short stop, so that a late request is still served instead of having expired. */
static bool share_with_a_slow_cpu(uint32_t root) {
  uint32_t copy = 0U;
  set(&g_prepared, 1U);
  WAIT_FOR(get(&g_stopped) == 1U);
  EXPECT(cap_table_delegate(g_tables[0], g_tables[g_last], root, FAULT_RIGHTS, &copy) != 0);
  EXPECT(copy == 0U);
  set(&g_continue, 1U);
  /* Requests keep their order, so once this one is answered the late one was served */
  uint32_t marker;
  EXPECT(cap_table_delegate(g_tables[0], g_tables[0], root, FAULT_RIGHTS, &marker) == 0);
  WAIT_FOR(cap_table_delegate(g_tables[0], g_tables[g_last], marker, FAULT_RIGHTS, &copy) == 0);
  WAIT_FOR(cap_table_revoke(g_tables[0], marker) == 0);
  set(&g_served_late, 1U);
  return true;
}

static bool run_first_cpu(uint32_t online) {
  phys_addr_t pages[2] = {mm_alloc_page(NUMA_NODE_ANY), mm_alloc_page(NUMA_NODE_ANY)};
  EXPECT(pages[0] != 0U && pages[1] != 0U);
  for (uint32_t i = 0; i < 2U; ++i) {
    *(volatile uint32_t *)physmap_phys_to_virt(pages[i]) = FAULT_TAG + i;
  }
  EXPECT(map_page(pages[0]) && reads(FAULT_TAG));
  WAIT_FOR(get(&g_ready) == ((1U << online) - 2U));

  /* A capability with a copy on every other CPU, and a program that shared one */
  uint32_t root;
  uint32_t second_root;
  uint32_t copy;
  uint32_t near_copy = 0U;
  uint32_t programs_cap;
  EXPECT(cap_table_grant(g_tables[0], CAP_TYPE_MEMORY, pages[0], FAULT_RIGHTS, &root) == 0);
  EXPECT(cap_table_grant(g_tables[0], CAP_TYPE_MEMORY, pages[1], FAULT_RIGHTS,
                         &second_root) == 0);
  EXPECT(cap_table_delegate(g_tables[0], g_tables[g_last], root, FAULT_RIGHTS, &copy) == 0);
  EXPECT(cap_table_delegate(g_tables[0], g_tables[1], root, FAULT_RIGHTS, &near_copy) == 0);
  bh_process_t *sharer = process_create("fault-sharer");
  EXPECT(sharer != NULL);
  EXPECT(cap_table_grant(sharer->security_sandbox_ctx, CAP_TYPE_MEMORY, pages[1], FAULT_RIGHTS,
                         &programs_cap) == 0);
  EXPECT(cap_table_delegate(sharer->security_sandbox_ctx, g_tables[g_last], programs_cap,
                            FAULT_RIGHTS, &copy) == 0);

  set(&g_storm, 1U);
  for (uint32_t i = 0; i < FAULT_PROBES; ++i) {
    bh_thread_t *thread = start_probe(moving_probe, 0U, 1U | (1U << g_last));
    EXPECT(thread != NULL);
    g_probe_tid[i] = thread->thread_id;
  }
  bh_thread_t *waiting = start_probe(waiting_probe, 0U, 1U | (1U << g_last));
  EXPECT(waiting != NULL);
  uint64_t waiting_tid = waiting->thread_id;
  bh_thread_t *noticed = start_probe(noticed_probe, g_last, 1U << g_last);
  EXPECT(noticed != NULL);
  uint64_t noticed_tid = noticed->thread_id;
  WAIT_FOR(get(&g_probe_steps) > 40U && get(&g_waiting_probe_cpu) == 1U);
  WAIT_FOR(get(&g_noticed_probe_waits) != 0U && noticed->wait_asleep);

  if (!share_with_a_slow_cpu(second_root)) {
    return false;
  }

  set(&g_prepared, 2U);
  WAIT_FOR(get(&g_stopped) == 2U);
  say("SMP_STOP: CPU_STOPPED\n");

  int moved = sched_migrate_tid(waiting_tid, g_last);
  EXPECT(moved == K_ERR_IN_PROGRESS);

  /* Nor does the CPU stand still that tells a thread there about something */
  uint64_t told = sched_get_ticks();
  thread_notify(noticed);
  thread_notify(noticed);
  EXPECT(sched_get_ticks() - told < 100U);

  /* Whether the other CPU can be reached without its help depends on the hardware. If
   * not, the old page has to be kept. */
  kstatus_t unmapped = unmap_page();
  if (unmapped != K_OK) {
    say("SMP_STOP: FLUSH_REFUSED\n");
  }

  /* A share that nobody confirms has not happened */
  uint32_t late = 0U;
  EXPECT(cap_table_delegate(g_tables[0], g_tables[g_last], root, FAULT_RIGHTS, &late) != 0);
  EXPECT(late == 0U);

  /* A program ends while a capability is on its way to it. Another one gets its slot. */
  bh_process_t *receiver = process_create("fault-receiver");
  EXPECT(receiver != NULL);
  uint64_t receiver_id = receiver->process_id;
  EXPECT(bh_cap_transfer_install(&g_offer, receiver->security_sandbox_ctx, FAULT_RIGHTS,
                                 &late) != K_OK);
  EXPECT(late == 0U && process_destroy(receiver) == K_OK);
  bh_process_t *successor = process_create("fault-successor");
  EXPECT(successor != NULL && successor == receiver && successor->process_id != receiver_id);
  uint32_t successors_caps = entries_in_use(successor->security_sandbox_ctx);

  /* A program that shared a capability with the stopped CPU keeps its slot */
  EXPECT(process_destroy(sharer) == K_OK);
  EXPECT(slot_of(sharer)->in_use != 0U && slot_of(sharer)->ended);

  /* A revoke cannot be complete, but takes away what it can reach */
  EXPECT(cap_table_revoke(g_tables[0], root) != 0);
  EXPECT(!usable(g_tables[1], near_copy) && !usable(g_tables[0], root));

  WAIT_FOR(sched_cpu_is_silent(g_last));
  EXPECT(sched_migrate_tid(waiting_tid, g_last) != 0);
  WAIT_FOR(__atomic_load_n(&waiting->migration_state, __ATOMIC_ACQUIRE) == SCHED_MIG_NONE);
  EXPECT(sched_migrate_tid(waiting_tid, g_last) == K_ERR_DEV_OFFLINE);
  set(&g_waiting_probe_cpu, 0U);
  WAIT_FOR(get(&g_waiting_probe_cpu) == 1U);

  /* Nobody waits for the stopped CPU any more */
  uint64_t before = sched_get_ticks();
  for (uint32_t i = 0; i < 10U; ++i) {
    EXPECT(cap_table_delegate(g_tables[0], g_tables[g_last], second_root, FAULT_RIGHTS,
                              &late) != 0);
  }
  EXPECT(sched_get_ticks() - before < 500U);
  for (uint32_t cpu = 0; cpu < g_last; ++cpu) {
    uint32_t done = get(&g_work[cpu]);
    WAIT_FOR(get(&g_work[cpu]) > done + 10U);
  }
  EXPECT(get(&g_failed_line) == 0U && get(&g_noticed_probe_went_on) == 0U);
  say("SMP_STOP: OTHERS_CONTINUE\n");

  set(&g_continue, 2U);
  WAIT_FOR(get(&g_noticed_probe_went_on) != 0U);
  EXPECT(sched_smp_check_wait_until_freed(noticed_tid));
  WAIT_FOR(!sched_cpu_is_silent(g_last));
  WAIT_FOR(unmapped == K_OK || (unmapped = unmap_page()) == K_OK);
  EXPECT(map_page(pages[1]));
  set(&g_remapped, 1U);

  WAIT_FOR(cap_table_revoke(g_tables[0], root) == 0);
  WAIT_FOR(slot_of(sharer)->in_use == 0U);
  WAIT_FOR(get(&g_last_ok) != 0U);
  EXPECT(entries_in_use(successor->security_sandbox_ctx) == successors_caps);
  EXPECT(process_destroy(successor) == K_OK);

  /* The thread that was taken back can move now */
  WAIT_FOR(sched_migrate_tid(waiting_tid, g_last) != K_ERR_DEV_OFFLINE);
  WAIT_FOR(get(&g_waiting_probe_cpu) == g_last + 1U);
  set(&g_waiting_probe_stops, 1U);
  EXPECT(sched_smp_check_wait_until_freed(waiting_tid));
  uint32_t steps = get(&g_probe_steps);
  WAIT_FOR(get(&g_probe_steps) > steps + 40U);
  set(&g_storm, 0U);
  for (uint32_t i = 0; i < FAULT_PROBES; ++i) {
    EXPECT(sched_smp_check_wait_until_freed(g_probe_tid[i]));
  }

  EXPECT(cap_table_revoke(g_tables[0], second_root) == 0);
  EXPECT(entries_in_use(g_tables[0]) == 0U && cap_table_destroy(g_tables[0]) == K_OK);
  EXPECT(unmap_page() == K_OK);
  mm_free_page(pages[0]);
  mm_free_page(pages[1]);
  EXPECT(get(&g_failed_line) == 0U);
  say("SMP_STOP: RECOVERED\n");
  return true;
}

static void fault_check_thread(void) {
  uint32_t core = sched_current_core_or_panic();
  uint32_t online = bh_smp_get_online_core_count();
  if (core == 0U) {
    set(&g_start, wait_until_programs_are_quiet(online) ? 1U : 0U);
  }
  while (get(&g_start) == 0U && get(&g_failed_line) == 0U) {
    sched_sleep(1U);
  }
  g_tables[core] = cap_table_create();
  if (g_tables[core] == NULL) {
    (void)failed_at(__LINE__);
  } else if (core == 0U) {
    (void)run_first_cpu(online);
  } else if (core == online - 1U) {
    (void)run_last_cpu(core);
  } else {
    (void)run_other_cpu(core);
  }
}

/* Called by each CPU's monitor thread, which has to stay free for its own clean-up. */
void sched_fault_check_start(uint32_t core) {
  static bool started[MAX_SUPPORTED_CORES];
  uint32_t online = bh_smp_get_online_core_count();
  if (started[core] || online < 3U || online > 31U) {
    return;
  }
  started[core] = true;
  g_last = online - 1U;
  if (start_probe(fault_check_thread, core, 1U << core) == NULL) {
    (void)failed_at(__LINE__);
  }
}
