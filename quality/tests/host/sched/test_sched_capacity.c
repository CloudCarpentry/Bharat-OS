/*
 * A CPU has one place (scheduler entity) for each of its own threads and those that the kernel
 * starts, and threads of other CPUs take the same places. What happens when none is left: the
 * one that comes too late stays where it is, and nothing is lost or kept.
 */
#define CPUS MAX_SUPPORTED_CORES
#include "sched_host_cpus.h"

#define FULL 1U /* the CPU that has no place left */

typedef struct {
  uint32_t own;      /* threads whose home it is, with those that the kernel starts */
  uint32_t visiting; /* threads of other CPUs */
  uint32_t reserved; /* for threads that are on their way */
} places_t;

static places_t places_of(uint32_t cpu) {
  places_t places = {0};
  for (size_t i = 0; i < SCHED_MAX_LOCAL_ENTITIES; ++i) {
    const sched_entity_slot_t *slot = &rq_of(cpu)->entities[i];
    if (!slot->in_use) continue;
    if (slot->entity.migration_state == SCHED_MIG_TARGET_RESERVED ||
        slot->entity.migration_state == SCHED_MIG_TARGET_PREPARED) {
      places.reserved++;
    } else if (bh_tid_identity_home_cpu(slot->entity.tid) == cpu) {
      places.own++;
    } else {
      places.visiting++;
    }
  }
  return places;
}

/* The list of free places is whole: it has each place that is not in use, once */
static uint32_t free_places(uint32_t cpu) {
  uint32_t listed = 0U, unused = 0U;
  for (uint32_t i = rq_of(cpu)->free_entity_head; i != UINT32_MAX;
       i = rq_of(cpu)->entities[i].next_free) {
    assert(i < SCHED_MAX_LOCAL_ENTITIES && !rq_of(cpu)->entities[i].in_use);
    assert(++listed <= SCHED_MAX_LOCAL_ENTITIES);
  }
  for (size_t i = 0; i < SCHED_MAX_LOCAL_ENTITIES; ++i) unused += !rq_of(cpu)->entities[i].in_use;
  assert(listed == unused);
  return listed;
}

static uint32_t commands_in_use(void) {
  uint32_t count = 0U;
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
    for (size_t i = 0; i < SCHED_CMD_BITMAP_WORDS; ++i) {
      count += (uint32_t)__builtin_popcount(rq_of(cpu)->outbound_alloc_bitmap[i]);
    }
  }
  return count;
}

/* On its CPU, where nothing takes it away */
static bh_thread_t *thread_on(uint32_t cpu) {
  g_cpu = cpu;
  bh_thread_t *t = thread_create(NULL, entry);
  if (t) {
    memset(t->cpu_context, 0x5A, 16);
    t->affinity_mask = 1U << cpu;
  }
  return t;
}

static void send(bh_thread_t *t, uint32_t cpu) {
  g_cpu = t->owner_cpu;
  assert(sched_set_affinity(t->thread_id, 1U << cpu) == 0);
}

static void end(bh_thread_t *t) {
  const uint64_t tid = t->thread_id;
  g_cpu = t->owner_cpu;
  assert(sched_terminate_tid(tid) == K_OK);
  run_all(5U);
  assert(!sched_thread_exists(tid) && entities_of(tid) == 0U);
}

static bh_thread_t *g_visitors[SCHED_MAX_LOCAL_ENTITIES];
static uint32_t g_visitor_count;

/* Threads of the other CPUs, in turn, until `left` places are free there */
static void fill_with_visitors(uint32_t left) {
  g_visitor_count = 0U;
  uint32_t from = 0U;
  while (free_places(FULL) > left) {
    bh_thread_t *batch[32];
    uint32_t count = 0U;
    for (; count < 32U && free_places(FULL) - count > left; from = (from + 1U) % CPUS) {
      if (from == FULL) continue;
      batch[count] = thread_on(from);
      if (batch[count]) send(batch[count++], FULL);
    }
    assert(count > 0U);
    run_all(12U);
    for (uint32_t i = 0; i < count; ++i) {
      assert_settled_on(batch[i], FULL);
      g_visitors[g_visitor_count++] = batch[i];
    }
  }
  assert(places_of(FULL).visiting == g_visitor_count && free_places(FULL) == left);
  assert(commands_in_use() == 0U);
}

static void fill_with_own(uint32_t left) {
  while (free_places(FULL) > left) assert(thread_on(FULL));
}

/* One other CPU has fewer threads than there are places, so the CPU's own fill the rest */
#define VISITORS_LEFT (CPUS > 2U ? 0U : SCHED_MAX_LOCAL_ENTITIES / 4U)

/* With small tables, two CPUs have hardly more threads than one of them has places */
#define FEW_THREADS (CPUS * SCHED_MAX_THREADS <= SCHED_MAX_LOCAL_ENTITIES)

static void fill(void) {
  fill_with_visitors(VISITORS_LEFT);
  fill_with_own(0U);
  assert(free_places(FULL) == 0U);
}

/* The CPU has thread slots left, but visitors have its places */
static void test_own_threads_next_to_visitors(void) {
  reset();
  fill();
  const places_t before = places_of(FULL);
  assert(before.own + before.visiting == SCHED_MAX_LOCAL_ENTITIES && before.reserved == 0U);
  assert(before.own < SCHED_MAX_THREADS);
  for (uint32_t i = 0; i < 2U * SCHED_MAX_THREADS; ++i) {
    assert(!thread_on(FULL)); /* more often than there are slots: none is lost */
  }
  assert(places_of(FULL).own == before.own);

  end(g_visitors[0]);
  bh_thread_t *own = thread_on(FULL);
  assert(own && !thread_on(FULL));
  run_all(3U);
  assert_settled_on(own, FULL);
  assert(places_of(FULL).own == before.own + 1U);
  assert(places_of(FULL).visiting == before.visiting - 1U);
}

/* Refused while it may stay, and while it may not */
static void test_no_place_for_a_visitor(void) {
  reset();
  bh_thread_t *t = thread_on(0U);
  t->affinity_mask = (1U << 0U) | (1U << FULL);
  fill();
  const places_t before = places_of(FULL);
  g_cpu = 0U;
  assert(sched_migrate_tid(t->thread_id, FULL) == K_ERR_IN_PROGRESS);
  run_all(10U);
  assert_settled_on(t, 0U);
  assert(rq_of(0U)->current_thread == t); /* and goes on there */
  assert(commands_in_use() == 0U);

  send(t, FULL);
  run_all(50U);
  assert(t->owner_cpu == 0U && entities_of(t->thread_id) == 1U);
  assert(rq_of(0U)->current_thread != t);
  assert(commands_in_use() <= 1U); /* however long it waits */
  assert(memcmp(&before, &(places_t){places_of(FULL).own, places_of(FULL).visiting,
                                     places_of(FULL).reserved}, sizeof(before)) == 0);
  end(g_visitors[0]);
  run_all(10U);
  assert_settled_on(t, FULL);
  assert(free_places(FULL) == 0U && commands_in_use() == 0U);

  /* Ended while it waits for a place */
  reset();
  t = thread_on(0U);
  fill();
  send(t, FULL);
  run_all(10U);
  end(t);
  run_all(5U);
  assert(commands_in_use() == 0U && places_of(FULL).reserved == 0U);
}

/* A program away from home enters the kernel. Its place at home is taken meanwhile. */
static void test_return_to_a_full_home(void) {
  reset();
  bh_thread_t *t = thread_on(FULL);
  t->first_user_entry_valid = 1U;
  send(t, 0U);
  run_all(12U);
  assert_settled_on(t, 0U);
  fill();

  g_cpu = 0U;
  assert(sched_current_thread() == t);
  t->kernel_work = true;
  t->kernel_cpu = FULL;
  assert(sched_migrate_tid(t->thread_id, FULL) == K_ERR_IN_PROGRESS);
  for (uint32_t i = 0; i < 20U; ++i) {
    run_all(5U);
    assert(t->owner_cpu == 0U && entities_of(t->thread_id) == 1U && commands_in_use() <= 1U);
    g_cpu = 0U; /* sched_go_to_kernel_cpu() asks again each time that it runs */
    if (sched_current_thread() == t) (void)sched_migrate_tid(t->thread_id, FULL);
  }
  end(g_visitors[0]);
  g_cpu = 0U;
  if (t->owner_cpu == 0U) (void)sched_migrate_tid(t->thread_id, FULL);
  run_all(10U);
  assert_settled_on(t, FULL);
  assert(free_places(FULL) == 0U && commands_in_use() == 0U);
}

/* More threads come at once than there are places */
static void test_many_come_at_once(uint32_t left) {
  enum { COMING = 16 };
  reset();
  bh_thread_t *t[COMING];
  for (uint32_t i = 0; i < COMING; ++i) {
    const uint32_t cpu = i % (CPUS - 1U);
    t[i] = thread_on(cpu < FULL ? cpu : cpu + 1U);
    assert(t[i]);
  }
  if (CPUS > 2U) {
    fill_with_visitors(left);
  } else {
    fill_with_visitors(VISITORS_LEFT);
    fill_with_own(left);
  }
  const uint32_t before = places_of(FULL).visiting;
  for (uint32_t i = 0; i < COMING; ++i) send(t[i], FULL);
  for (uint32_t round = 0; round < 60U; ++round) {
    run_all(1U);
    const places_t now = places_of(FULL);
    assert(now.own + now.visiting + now.reserved + free_places(FULL) == SCHED_MAX_LOCAL_ENTITIES);
  }
  uint32_t arrived = 0U;
  for (uint32_t i = 0; i < COMING; ++i) {
    assert(entities_of(t[i]->thread_id) == 1U);
    arrived += t[i]->owner_cpu == FULL;
  }
  assert(arrived == left && places_of(FULL).visiting == before + left);
  assert(places_of(FULL).reserved == 0U && free_places(FULL) == 0U);

  /* Each that leaves makes room for one that waits */
  for (uint32_t i = 0; i < COMING - left; ++i) end(g_visitors[i]);
  run_all(20U);
  for (uint32_t i = 0; i < COMING; ++i) assert_settled_on(t[i], FULL);
  assert(free_places(FULL) == 0U && commands_in_use() == 0U);
}

/* The last place is reserved, and then the move is given up after each number of steps */
static void test_last_place_is_given_back(void) {
  for (uint32_t passes = 0; passes < 12U; ++passes) {
    reset();
    bh_thread_t *t = thread_on(0U);
    fill_with_visitors(CPUS > 2U ? 1U : VISITORS_LEFT);
    fill_with_own(1U);
    send(t, FULL);
    for (uint32_t i = 0; i < passes; ++i) tick(i % 2U);
    end(t);
    run_all(10U);
    assert(free_places(FULL) == 1U && places_of(FULL).reserved == 0U && commands_in_use() == 0U);
    bh_thread_t *next = thread_on(0U);
    send(next, FULL);
    run_all(12U);
    assert_settled_on(next, FULL);
  }
}

/* A real-time thread that has its place keeps it while it sleeps, however many others come, and
 * runs first when it wakes. One that has none yet is refused, although the CPU has time for it:
 * admission counts time and no places (docs/reviews/BH-KDS-001D-CPU-LOCAL-STORAGE.md). */
static void test_real_time_next_to_visitors(void) {
  reset();
  bh_thread_t *rt = thread_on(FULL);
  assert(sched_admission_rms(rt, 1U, 10U) == 0);
  const uint32_t priority = rt->priority;
  run_all(2U);
  g_cpu = FULL;
  assert(sched_current_thread() == rt);
  const uint64_t begin = g_now;
  sched_sleep(20U);
  assert(sched_current_thread() != rt && entities_of(rt->thread_id) == 1U);
  fill();
  assert(g_now - begin > 20U * BH_KTIME_NS_PER_MS); /* it has woken meanwhile */
  g_cpu = FULL;
  sched_on_timer_tick(); /* the only thing that happens, so it takes the CPU here at the latest */
  assert(rq_of(FULL)->current_thread == rt && rt->priority == priority);
  assert_settled_on(rt, FULL);

  /* Its own place at home does not help one that comes from elsewhere, or is new */
  g_cpu = FULL;
  bh_thread_t *late = thread_create_detached(NULL, entry);
  assert(late);
  const uint64_t used = rq_of(FULL)->rt_budget_used;
  assert(sched_admission_rms(late, 1U, 10U) == 0);
  assert(rq_of(FULL)->rt_budget_used > used);
  assert(sched_enqueue(late, FULL) != 0 && entities_of(late->thread_id) == 0U);
  end(g_visitors[0]);
  g_cpu = FULL;
  assert(sched_enqueue(late, FULL) == 0 && entities_of(late->thread_id) == 1U);
}

/* Each CPU sends to the next one, and all are full but for one place */
static void test_all_exchange_at_once(void) {
  reset();
  bh_thread_t *t[CPUS];
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
    t[cpu] = thread_on(cpu);
    while (free_places(cpu) > 1U) {
      if (!thread_on(cpu)) break;
    }
  }
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) send(t[cpu], (cpu + 1U) % CPUS);
  run_all(30U);
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
    assert_settled_on(t[cpu], (cpu + 1U) % CPUS);
    assert(places_of(cpu).visiting == 1U && places_of(cpu).reserved == 0U);
    (void)free_places(cpu);
  }
  assert(commands_in_use() == 0U);
}

static void test_all_threads_on_one_cpu(void) {
  reset();
  bh_thread_t *t, *last = NULL;
  uint32_t threads = 0U;
  while ((t = thread_on(0U)) != NULL) {
    last = t;
    send(t, FULL);
    if (++threads % 32U == 0U) run_all(12U);
  }
  run_all(12U);
  assert_settled_on(last, FULL);
  assert(threads == SCHED_MAX_THREADS && places_of(FULL).visiting == threads);
  while (thread_on(FULL)) ++threads;
  run_all(3U);
  /* The kernel's own thread there has a place too */
  assert(threads >= CPUS * SCHED_MAX_THREADS - SCHED_BOOTSTRAP_THREAD_TYPES);
  assert(threads == CPUS * SCHED_MAX_THREADS || free_places(FULL) == 0U);
  assert(commands_in_use() == 0U);
}

int main(void) {
  if (FEW_THREADS) {
    test_all_threads_on_one_cpu();
    printf("test_sched_capacity passed: all threads of %u CPUs in %zu places\n", (unsigned)CPUS,
           (size_t)SCHED_MAX_LOCAL_ENTITIES);
    return 0;
  }
  test_own_threads_next_to_visitors();
  test_no_place_for_a_visitor();
  test_return_to_a_full_home();
  test_many_come_at_once(0U);
  test_many_come_at_once(1U);
  test_many_come_at_once(5U);
  test_last_place_is_given_back();
  test_real_time_next_to_visitors();
  test_all_exchange_at_once();
  printf("test_sched_capacity passed: %u CPUs, %zu places each\n", (unsigned)CPUS,
         (size_t)SCHED_MAX_LOCAL_ENTITIES);
  return 0;
}
