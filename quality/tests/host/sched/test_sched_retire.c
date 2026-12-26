/* Exit path of the real scheduler sources, driven as two CPUs from one thread. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "sched_internal.h"

bool sched_cpu_is_silent(uint32_t cpu) { (void)cpu; return false; }

cpu_local_t g_cpu_locals[MAX_CPUS];
uint32_t g_active_core_count = 2U;
static uint32_t g_cpu;
static thread_slot_t g_threads[2][SCHED_MAX_THREADS];
static sched_remote_cmd_t g_cmd;
static bool g_cmd_available;
static uint32_t g_submitted;
static uint32_t g_destroyed;

uint32_t hal_cpu_get_id(void) { return g_cpu; }
hal_irq_state_t hal_irq_save_disable(void) { return 0; }
void hal_irq_restore(hal_irq_state_t state) { (void)state; }
void kernel_panic(const char *msg) {
  fprintf(stderr, "panic: %s\n", msg);
  assert(0);
  __builtin_trap();
}

void arch_cpu_relax(void) {}
struct rb_node *rb_first(const struct rb_root *root) { (void)root; return NULL; }

sched_rq_t *sched_local_rq(void) { return &g_cpu_locals[g_cpu].runqueue; }
void sched_assert_local_rq(sched_rq_t *rq) { assert(rq == sched_local_rq()); }
bool sched_is_core_admissible(bh_thread_t *t, int cpu) { (void)t; (void)cpu; return true; }
bool sched_read_isolated_snapshot(uint32_t cpu) { (void)cpu; return false; }
kstatus_t sched_read_load_snapshot(uint32_t cpu, sched_load_snapshot_t *out) {
  (void)cpu; (void)out;
  return K_ERR_INVALID_ARG;
}
void sched_invariant_on_enqueue(bh_thread_t *t, uint32_t cpu) { t->enqueued = true; t->owner_cpu = cpu; }
void sched_invariant_on_dequeue(bh_thread_t *t) { assert(t->enqueued); t->enqueued = false; }
void sched_invariant_check_remote_enqueue_path(bh_thread_t *t) { (void)t; }
void sched_cfs_enqueue(sched_rq_t *rq, bh_thread_t *t) { (void)rq; (void)t; }
void sched_cfs_dequeue(sched_rq_t *rq, bh_thread_t *t) { (void)rq; (void)t; }
void sched_edf_enqueue(sched_rq_t *rq, bh_thread_t *t) { (void)rq; (void)t; }
void sched_edf_dequeue(sched_rq_t *rq, bh_thread_t *t) { (void)rq; (void)t; }

/* One entity per CPU is enough here. */
sched_entity_t *sched_allocate_entity(uint32_t core) {
  sched_entity_slot_t *slot = &g_cpu_locals[core].runqueue.entities[0];
  assert(!slot->in_use);
  memset(slot, 0, sizeof(*slot));
  slot->in_use = 1U;
  list_init(&slot->entity.run_node);
  return &slot->entity;
}
void sched_free_entity(uint32_t core, sched_entity_t *entity) {
  sched_entity_slot_t *slot = &g_cpu_locals[core].runqueue.entities[0];
  assert(core == g_cpu && entity == &slot->entity && slot->in_use);
  slot->in_use = 0U;
}
sched_entity_t *sched_find_entity_by_thread(const bh_thread_t *t) {
  sched_entity_slot_t *slot = &g_cpu_locals[t->owner_cpu].runqueue.entities[0];
  return (slot->in_use && slot->entity.tid == t->thread_id) ? &slot->entity : NULL;
}

bool sched_entity_is_moving(const sched_entity_t *entity) { (void)entity; return false; }

sched_remote_cmd_t *sched_allocate_outbound_cmd(void) { return g_cmd_available ? &g_cmd : NULL; }
void sched_remote_cmd_release(sched_remote_cmd_t *cmd) { (void)cmd; }
kstatus_t sched_remote_submit(uint32_t target, const sched_remote_cmd_t *cmd) {
  assert(target == cmd->target_cpu);
  g_submitted++;
  return K_OK;
}
static const bh_thread_t *g_leaving;
static uint32_t g_left_space;
void sched_idle_leave_space(uint32_t core) {
  /* While the thread still belongs to this CPU: its home may free the space right after */
  assert(core == g_cpu && (!g_leaving || g_leaving->owner_cpu == core));
  g_left_space++;
}
kstatus_t thread_destroy(bh_thread_t *t) {
  assert(t->home_core_id == g_cpu);
  g_destroyed++;
  return K_OK;
}

static thread_slot_t *reset_with_thread(uint32_t home) {
  memset(g_cpu_locals, 0, sizeof(g_cpu_locals));
  memset(g_threads, 0, sizeof(g_threads));
  memset(&g_cmd, 0, sizeof(g_cmd));
  g_submitted = 0U;
  g_destroyed = 0U;
  g_cmd_available = true;
  for (uint32_t cpu = 0; cpu < 2U; ++cpu) {
    sched_rq_t *rq = &g_cpu_locals[cpu].runqueue;
    rq->policy = SCHED_POLICY_PRIORITY;
    rq->threads = g_threads[cpu];
    rq->reap_head = rq->reap_tail = UINT32_MAX;
    list_init(&rq->sleeping_list);
    list_init(&rq->blocked_list);
    list_init(&rq->retired_list);
    for (uint32_t p = 0; p < MAX_PRIORITY_LEVELS; ++p) {
      list_init(&rq->ready_queue[p]);
    }
  }
  thread_slot_t *slot = &g_threads[home][3];
  slot->in_use = 1U;
  slot->thread.thread_id = (1ULL << 32) | ((uint64_t)home << 16) | 3U;
  slot->thread.home_core_id = home;
  slot->thread.owner_cpu = home;
  slot->thread.priority = 1U;
  slot->thread.cpu_context = &slot->context;
  list_init(&slot->wait_node);
  return slot;
}

static void test_detach_removes_ready_thread(void) {
  thread_slot_t *slot = reset_with_thread(0U);
  sched_rq_t *rq = &g_cpu_locals[0].runqueue;
  g_cpu = 0U;
  assert(sched_enqueue(&slot->thread, 0U) == 0);
  assert(rq->runnable_count == 1U && !list_empty(&rq->ready_queue[1]));

  sched_detach_thread_from_queues(slot);
  assert(rq->runnable_count == 0U);
  assert(list_empty(&rq->ready_queue[1]));
  assert(rq->ready_bitmap == 0U);
}

static void test_foreign_thread_goes_home(void) {
  thread_slot_t *slot = reset_with_thread(0U);
  g_cpu = 1U;
  assert(sched_enqueue(&slot->thread, 1U) == 0);
  sched_entity_t *entity = sched_find_entity_by_thread(&slot->thread);
  assert(slot->thread.cpu_context == &entity->context);
  memset(&entity->context, 0x5A, sizeof(entity->context));

  slot->thread.state = THREAD_STATE_TERMINATED;
  sched_detach_thread_from_queues(slot);
  sched_retire_thread(slot);

  /* No command slot: the thread must stay owned here, not leak. */
  g_cmd_available = false;
  sched_reap_terminated_threads();
  assert(g_submitted == 0U && slot->thread.owner_cpu == 1U);
  assert(!list_empty(&g_cpu_locals[1].runqueue.retired_list));

  g_cmd_available = true;
  g_left_space = 0U;
  g_leaving = &slot->thread;
  sched_reap_terminated_threads();
  g_leaving = NULL;
  assert(g_left_space == 1U);
  assert(g_submitted == 1U && g_cmd.type == SCHED_REMOTE_REAP && g_cmd.target_cpu == 0U);
  assert(list_empty(&g_cpu_locals[1].runqueue.retired_list));
  assert(g_cpu_locals[1].runqueue.entities[0].in_use == 0U);
  assert(slot->thread.owner_cpu == 0U && g_destroyed == 0U);
  assert(slot->thread.cpu_context == &slot->context);
  assert(((unsigned char *)&slot->context)[0] == 0x5A);

  g_cpu = 0U;
  assert(sched_enqueue_reap(slot) == 0);
  sched_reap_terminated_threads();
  assert(g_destroyed == 1U);
}

static void test_terminated_thread_is_not_queued(void) {
  thread_slot_t *slot = reset_with_thread(0U);
  g_cpu = 0U;
  slot->thread.state = THREAD_STATE_TERMINATED;
  assert(sched_enqueue(&slot->thread, 0U) != 0);
  assert(sched_enqueue(&slot->thread, 1U) != 0);
  assert(g_submitted == 0U && g_cpu_locals[0].runqueue.runnable_count == 0U);
}

int main(void) {
  test_detach_removes_ready_thread();
  test_foreign_thread_goes_home();
  test_terminated_thread_is_not_queued();
  printf("test_sched_retire passed\n");
  return 0;
}
