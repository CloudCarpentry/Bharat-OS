/* kmalloc() with a stock of free objects on each CPU, on the real slab.c */
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "hal/hal_cpu.h"
#include "mm.h"
#include "mm/physmap.h"
#include "slab.h"

#define CPUS 4U
#define ARENA_PAGES 2048U
#define CLASS_PAGES KCACHE_MAX_PAGES

static uint8_t g_arena[ARENA_PAGES][PAGE_SIZE] __attribute__((aligned(4096)));
static uint32_t g_pages;
static uint32_t g_page_frees;
static uint32_t g_limit = ARENA_PAGES;
static _Thread_local uint32_t t_cpu;
static _Thread_local uint32_t t_irqs_off;

uint32_t hal_cpu_get_id(void) { return t_cpu; }
void hal_cpu_disable_interrupts(void) { t_irqs_off = 1U; }
void hal_cpu_enable_interrupts(void) { t_irqs_off = 0U; }
hal_irq_state_t hal_irq_save_disable(void) {
  hal_irq_state_t state = t_irqs_off;
  t_irqs_off = 1U;
  return state;
}
void hal_irq_restore(hal_irq_state_t state) { t_irqs_off = (uint32_t)state; }
void arch_cpu_relax(void) {}

phys_addr_t mm_alloc_page(uint32_t node) {
  (void)node;
  assert(t_irqs_off == 0U); /* it may take long */
  uint32_t page = __atomic_fetch_add(&g_pages, 1U, __ATOMIC_RELAXED);
  return page < g_limit ? (phys_addr_t)(uintptr_t)g_arena[page] : 0U;
}
phys_addr_t mm_alloc_pages_order(int order, uint32_t node, uint32_t flags) {
  (void)order; (void)node; (void)flags;
  return 0U;
}
void mm_free_page(phys_addr_t page) { (void)page; __atomic_add_fetch(&g_page_frees, 1U, __ATOMIC_RELAXED); }
page_t *phys_to_page(phys_addr_t page) { (void)page; return NULL; }
void *physmap_phys_to_virt(phys_addr_t phys) { return (void *)(uintptr_t)phys; }
phys_addr_t physmap_virt_to_phys(const void *virt) { return (phys_addr_t)(uintptr_t)virt; }
void bh_refcount_init(bh_refcount_t *count, uint32_t value) { (void)count; (void)value; }
address_space_t *mm_create_address_space(void) { return NULL; }

static void test_free_on_another_cpu(void) {
  /* Whoever frees an object keeps it, and the first CPU does not get it back. */
  t_cpu = 0U;
  void *a = kmalloc(64U);
  assert(a != NULL);
  t_cpu = 1U;
  kfree(a);
  assert(kmalloc(64U) == a);
  kfree(a);
  t_cpu = 0U;
  void *b = kmalloc(64U);
  assert(b != NULL && b != a);
  kfree(b);
}

static void test_double_free_does_no_harm(void) {
  t_cpu = 0U;
  void *a = kmalloc(32U);
  kfree(a);
  kfree(a);
  t_cpu = 1U;
  kfree(a); /* also not on another CPU */
  void *there = kmalloc(32U);
  t_cpu = 0U;
  void *b = kmalloc(32U);
  void *c = kmalloc(32U);
  assert(b != NULL && c != NULL && there != NULL);
  assert(b != c && there != b && there != c);
  kfree(b);
  kfree(c);
  kfree(there);

  /* One that went back to the shared cache */
  void *many[64];
  for (uint32_t i = 0; i < 64U; ++i) {
    many[i] = kmalloc(32U);
  }
  for (uint32_t i = 0; i < 64U; ++i) {
    kfree(many[i]);
  }
  for (uint32_t i = 0; i < 64U; ++i) {
    kfree(many[i]);
  }
  for (uint32_t i = 0; i < 64U; ++i) {
    many[i] = kmalloc(32U);
    for (uint32_t k = 0; k < i; ++k) {
      assert(many[k] != many[i]);
    }
  }
  for (uint32_t i = 0; i < 64U; ++i) {
    kfree(many[i]);
  }
}

/* Everything can be allocated, freed on another CPU, and allocated again. A stock may hold
 * back only its own few objects. */
static void test_nothing_is_lost(size_t size, uint32_t held_back) {
  static void *all[CLASS_PAGES * 128U];
  const uint32_t total = CLASS_PAGES * (uint32_t)(PAGE_SIZE / size);
  for (uint32_t round = 0; round < 6U; ++round) {
    t_cpu = round % CPUS;
    uint32_t count = 0;
    void *object;
    while ((object = kmalloc(size)) != NULL) {
      assert(count < total && ((uintptr_t)object % size) == 0U);
      memset(object, 0xA5, size);
      all[count++] = object;
    }
    assert(count + held_back * (CPUS - 1U) >= total);
    t_cpu = (round + 1U) % CPUS;
    for (uint32_t i = 0; i < count; ++i) {
      kfree(all[i]);
    }
  }
}

#define SLOTS 256U
#define ROUNDS 200000U
static void *g_exchange[SLOTS];

/* Objects are handed from CPU to CPU all the time. Each carries its address, and nobody
 * else may write to it while somebody has it. */
static void *worker(void *arg) {
  t_cpu = (uint32_t)(uintptr_t)arg;
  uint32_t random = 12345U + t_cpu;
  for (uint32_t i = 0; i < ROUNDS; ++i) {
    random = random * 1664525U + 1013904223U;
    size_t size = 32U << ((random >> 8) % 5U);
    uintptr_t *object = kmalloc(size);
    if (object != NULL) {
      object[0] = (uintptr_t)object;
      object[1] = (uintptr_t)object ^ t_cpu;
      assert(object[0] == (uintptr_t)object && object[1] == ((uintptr_t)object ^ t_cpu));
    }
    object = __atomic_exchange_n(&g_exchange[(random >> 16) % SLOTS], object, __ATOMIC_ACQ_REL);
    if (object != NULL) {
      assert(object[0] == (uintptr_t)object && (object[1] ^ (uintptr_t)object) < CPUS);
      object[0] = 0U;
      kfree(object);
    }
  }
  return NULL;
}

static void test_cpus_exchange_objects(void) {
  pthread_t threads[CPUS];
  for (uint32_t i = 0; i < CPUS; ++i) {
    assert(pthread_create(&threads[i], NULL, worker, (void *)(uintptr_t)i) == 0);
  }
  for (uint32_t i = 0; i < CPUS; ++i) {
    assert(pthread_join(threads[i], NULL) == 0);
  }
  for (uint32_t i = 0; i < SLOTS; ++i) {
    kfree(g_exchange[i]);
  }
}

static void test_no_memory(void) {
  t_cpu = 0U;
  g_limit = 0U;
  while (kmalloc(2048U) != NULL) {
  }
  assert(kmalloc(2048U) == NULL && t_irqs_off == 0U);
  g_limit = ARENA_PAGES;
}

int main(void) {
  test_free_on_another_cpu();
  test_double_free_does_no_harm();
  test_cpus_exchange_objects();
  test_nothing_is_lost(32U, 16U);
  test_nothing_is_lost(64U, 16U);
  test_nothing_is_lost(256U, 16U);
  test_nothing_is_lost(512U, 0U);
  test_no_memory();
  printf("test_slab_stock passed\n");
  return 0;
}
