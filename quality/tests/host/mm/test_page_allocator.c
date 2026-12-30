/* The page allocator on the real pmm_buddy.c and pmm_pcache.c, with a model of the memory:
 * no page has two owners, none is lost, and blocks join again. */
#include <assert.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pmm_internal.h"

#define PAGES 4096U
#define CPUS 4U

static uint8_t g_ram[PAGES][PAGE_SIZE] __attribute__((aligned(1U << 24)));
static page_t g_page[PAGES];
static uint8_t g_used[PAGES];
static _Thread_local uint32_t t_cpu;
static _Thread_local uint32_t t_irqs_off;
static bool g_in_handler;
static jmp_buf g_panic;
static bool g_expect_panic;

uint32_t hal_cpu_get_id(void) { return t_cpu; }
hal_irq_state_t hal_irq_save_disable(void) { hal_irq_state_t s = t_irqs_off; t_irqs_off = 1U; return s; }
void hal_irq_restore(hal_irq_state_t state) { t_irqs_off = (uint32_t)state; }
void hal_cpu_disable_interrupts(void) { t_irqs_off = 1U; }
void hal_cpu_enable_interrupts(void) { t_irqs_off = 0U; }
void arch_cpu_relax(void) { sched_yield(); }
bool bh_irq_in_hardirq(void) { return g_in_handler; }
bh_thread_t *sched_current_thread(void) { return NULL; }
memory_node_id_t numa_get_current_node(void) { return 0U; }
bool physmap_has_linear_map(void) { return true; }
void *physmap_phys_to_virt(phys_addr_t phys) { return (void *)(uintptr_t)phys; }
void hal_serial_write(const char *text) { (void)text; }
void hal_serial_write_hex(uint64_t value) { (void)value; }
void kernel_panic(const char *text) {
  if (!g_expect_panic) {
    fprintf(stderr, "%s", text);
    abort();
  }
  longjmp(g_panic, 1);
}

static uint32_t index_of(phys_addr_t phys) {
  return (uint32_t)((phys - (phys_addr_t)(uintptr_t)g_ram) / PAGE_SIZE);
}

static void set_up(void) {
  memset(g_page, 0, sizeof(g_page));
  memset(g_used, 0, sizeof(g_used));
  memset(g_pmm_cores, 0, sizeof(g_pmm_cores));
  memset(&numa_zones[0], 0, sizeof(numa_zones[0]));
  pmm_pcache_init_all();
  t_cpu = 0U;
  active_numa_nodes = 1U;
  numa_nodes[0] = (numa_node_t){.start_addr = (phys_addr_t)(uintptr_t)g_ram, .total_pages = PAGES};
  global_pages_ptrs[0] = g_page;
  for (int o = 0; o < MAX_ORDER; ++o) {
    for (int c = 0; c < CONFIG_MM_CACHE_COLORS_DEFAULT; ++c) list_init(&numa_zones[0].free_list[o][c]);
  }
  for (uint32_t i = 0; i < PAGES; ++i) {
    g_page[i].state = PMM_PAGE_STATE_RESERVED;
    list_init(&g_page[i].list);
  }
  for (uint32_t i = 0; i < PAGES; ++i) mark_page_free((phys_addr_t)(uintptr_t)g_ram[i]);
  assert(mm_free_page_count() == PAGES);
}

static phys_addr_t take(int order) {
  phys_addr_t block = mm_alloc_pages_order(order, NUMA_NODE_ANY, PAGE_FLAG_KERNEL);
  assert(t_irqs_off == 0U);
  if (block == 0U) return 0U;
  assert((block & ((PAGE_SIZE << order) - 1U)) == 0U);
  for (uint32_t i = 0; i < (1U << order); ++i) {
    assert(__atomic_exchange_n(&g_used[index_of(block) + i], 1U, __ATOMIC_ACQ_REL) == 0U);
  }
  return block;
}

static void give(phys_addr_t block, int order) {
  for (uint32_t i = 0; i < (1U << order); ++i) {
    assert(__atomic_exchange_n(&g_used[index_of(block) + i], 0U, __ATOMIC_ACQ_REL) == 1U);
  }
  mm_free_page(block);
  assert(t_irqs_off == 0U);
}

/* Everything on the free lists, and nothing twice */
static uint32_t listed(void) {
  static uint8_t seen[PAGES];
  uint32_t pages = 0U;
  memset(seen, 0, sizeof(seen));
  for (int o = 0; o < MAX_ORDER; ++o) {
    for (int c = 0; c < CONFIG_MM_CACHE_COLORS_DEFAULT; ++c) {
      list_head_t *head = &numa_zones[0].free_list[o][c];
      size_t count = 0U;
      for (list_head_t *at = head->next; at != head; at = at->next, ++count) {
        const page_t *page = list_entry(at, page_t, list);
        const uint32_t first = (uint32_t)(page - g_page);
        assert(page->order == o && page->state == PMM_PAGE_STATE_FREE);
        for (uint32_t i = 0; i < (1U << o); ++i) {
          assert(seen[first + i] == 0U && g_used[first + i] == 0U);
          seen[first + i] = 1U;
        }
        pages += 1U << o;
      }
      assert(count == numa_zones[0].free_count[o][c]);
    }
  }
  return pages;
}

static void test_blocks_join_again(void) {
  static phys_addr_t blocks[PAGES + 1U];
  set_up();
  uint32_t count = 0U;
  while ((blocks[count] = take(0)) != 0U) ++count;
  assert(count == PAGES && mm_free_page_count() == 0U && listed() == 0U);
  srand(1);
  for (uint32_t i = count; i > 1U; --i) {
    const uint32_t k = (uint32_t)rand() % i;
    const phys_addr_t other = blocks[k];
    blocks[k] = blocks[i - 1U];
    blocks[i - 1U] = other;
  }
  for (uint32_t i = 0; i < count; ++i) give(blocks[i], 0);
  assert(mm_free_page_count() == PAGES);
  /* All pages are free, but this CPU keeps some. Two of the largest blocks need those too. */
  assert(listed() == PAGES - PMM_PCACHE_HIGH);
  phys_addr_t a = take(MAX_ORDER - 1), b = take(MAX_ORDER - 1);
  assert(a != 0U && b != 0U && take(0) == 0U);
  give(a, MAX_ORDER - 1);
  give(b, MAX_ORDER - 1);
  assert(listed() == PAGES);
}

static void test_random(void) {
  static struct { phys_addr_t at; int order; } held[1024];
  set_up();
  memset(held, 0, sizeof(held));
  srand(2);
  for (uint32_t i = 0; i < 400000U; ++i) {
    const uint32_t k = (uint32_t)rand() % 1024U;
    t_cpu = (uint32_t)rand() % CPUS;
    if (held[k].at != 0U) {
      give(held[k].at, held[k].order);
      held[k].at = 0U;
    } else {
      held[k].order = rand() % 4;
      held[k].at = take(held[k].order);
    }
    if (i % 20000U == 0U) (void)listed();
  }
  for (uint32_t k = 0; k < 1024U; ++k) {
    if (held[k].at != 0U) give(held[k].at, held[k].order);
  }
  /* Each CPU takes back what others freed for it and gives away what it keeps */
  for (t_cpu = 0; t_cpu < CPUS; ++t_cpu) {
    while (pmm_drain_remote_frees(t_cpu) != 0U) {
    }
  }
  assert(mm_free_page_count() == PAGES);
  uint32_t kept = 0U;
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) kept += g_pmm_cores[cpu].node_caches[0].count;
  assert(listed() + kept == PAGES);
}

/* What another CPU freed comes back also when nothing else is left */
static void test_remote_pages_are_found(void) {
  static phys_addr_t blocks[PAGES];
  set_up();
  for (uint32_t i = 0; i < PAGES; ++i) assert((blocks[i] = take(0)) != 0U);
  assert(take(0) == 0U);
  t_cpu = 1U;
  pmm_core_set_active(1U, true);
  for (uint32_t i = 0; i < 100U; ++i) give(blocks[i], 0);
  t_cpu = 0U;
  for (uint32_t i = 0; i < 100U; ++i) assert(take(0) != 0U);
  assert(take(0) == 0U);
}

/* One release is one page of work, however many pages the CPU keeps */
static void test_release_is_bounded(void) {
  static phys_addr_t blocks[PAGES];
  set_up();
  for (uint32_t i = 0; i < PAGES; ++i) blocks[i] = take(0);
  for (uint32_t i = 0; i < PAGES; ++i) {
    const uint32_t before = listed();
    give(blocks[i], 0);
    assert(listed() - before <= 1U);
    if (i == 512U) break;
  }
}

static void test_parts_of_blocks(void) {
  set_up();
  for (uint32_t round = 0; round < 3U; ++round) {
    for (uint32_t pages = 1; pages <= 40U; ++pages) {
      phys_addr_t phys;
      void *virt;
      assert(mm_alloc_dma_pages(pages * PAGE_SIZE, 0U, 0U, &phys, &virt) == 0);
      assert(mm_free_page_count() == PAGES - pages);
      assert(mm_free_dma_pages(phys, virt, pages * PAGE_SIZE) == 0);
      assert(mm_free_page_count() == PAGES);
      assert(mm_free_dma_pages(phys, virt, pages * PAGE_SIZE) == -1);
    }
  }
}

static void expect_panic(phys_addr_t page) {
  g_expect_panic = true;
  if (setjmp(g_panic) == 0) {
    mm_free_page(page);
    assert(!"no panic");
  }
  g_expect_panic = false;
}

static void test_misuse(void) {
  set_up();
  assert(mm_alloc_pages_order(-1, NUMA_NODE_ANY, 0U) == 0U);
  assert(mm_alloc_pages_order(MAX_ORDER, NUMA_NODE_ANY, 0U) == 0U);
  assert(mm_alloc_pages_order(1000, NUMA_NODE_ANY, 0U) == 0U);

  /* Twice, while this CPU keeps it, while it waits for its owner, and in the zone */
  phys_addr_t page = take(0);
  give(page, 0);
  expect_panic(page);
  page = take(0);
  t_cpu = 1U;
  give(page, 0);
  expect_panic(page);
  t_cpu = 0U;
  page = take(3);
  give(page, 3);
  expect_panic(page);

  /* An interrupt handler gets and returns what its CPU keeps, and nothing that needs a lock */
  page = take(0);
  const phys_addr_t block = take(1);
  give(take(0), 0);
  assert(g_pmm_cores[0].node_caches[0].count != 0U);
  g_in_handler = true;
  while (g_pmm_cores[0].node_caches[0].count != 0U) assert(mm_alloc_page(NUMA_NODE_ANY) != 0U);
  assert(mm_alloc_page(NUMA_NODE_ANY) == 0U);
  assert(mm_alloc_pages_order(1, NUMA_NODE_ANY, 0U) == 0U);
  mm_free_page(page);
  assert(g_pmm_cores[0].node_caches[0].count == 1U);
  expect_panic(block);
  g_in_handler = false;
}

#define SLOTS 256U
static struct { pthread_mutex_t lock; phys_addr_t at; int order; } g_slot[SLOTS];

static void *worker(void *arg) {
  t_cpu = (uint32_t)(uintptr_t)arg;
  unsigned int seed = t_cpu + 1U;
  for (uint32_t i = 0; i < 100000U; ++i) {
    const uint32_t k = (uint32_t)rand_r(&seed) % SLOTS;
    const int order = rand_r(&seed) % 4 == 0 ? rand_r(&seed) % 4 : 0;
    const phys_addr_t mine = take(order);
    if (mine != 0U) *(uint64_t *)(uintptr_t)mine = mine;
    pthread_mutex_lock(&g_slot[k].lock);
    const phys_addr_t other = g_slot[k].at;
    const int other_order = g_slot[k].order;
    g_slot[k].at = mine;
    g_slot[k].order = order;
    pthread_mutex_unlock(&g_slot[k].lock);
    if (other != 0U) {
      assert(*(uint64_t *)(uintptr_t)other == other);
      give(other, other_order);
    }
  }
  return NULL;
}

static void test_cpus_exchange_pages(void) {
  pthread_t threads[CPUS];
  set_up();
  for (uint32_t i = 0; i < SLOTS; ++i) pthread_mutex_init(&g_slot[i].lock, NULL);
  for (uint32_t i = 0; i < CPUS; ++i) {
    assert(pthread_create(&threads[i], NULL, worker, (void *)(uintptr_t)i) == 0);
  }
  for (uint32_t i = 0; i < CPUS; ++i) assert(pthread_join(threads[i], NULL) == 0);
  for (uint32_t i = 0; i < SLOTS; ++i) {
    if (g_slot[i].at != 0U) give(g_slot[i].at, g_slot[i].order);
  }
  for (t_cpu = 0; t_cpu < CPUS; ++t_cpu) {
    while (pmm_drain_remote_frees(t_cpu) != 0U) {
    }
  }
  t_cpu = 0U;
  assert(mm_free_page_count() == PAGES);
  (void)listed();
}

int main(void) {
  test_blocks_join_again();
  test_random();
  test_remote_pages_are_found();
  test_release_is_bounded();
  test_parts_of_blocks();
  test_misuse();
  test_cpus_exchange_pages();
  printf("test_page_allocator passed\n");
  return 0;
}
