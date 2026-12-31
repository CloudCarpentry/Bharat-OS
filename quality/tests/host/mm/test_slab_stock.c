/* kmalloc() with a stock of free objects on each CPU, on the real slab.c */
#include <assert.h>
#include <pthread.h>
#include <setjmp.h>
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
static page_t g_page[ARENA_PAGES];
static uint32_t g_pages;
static pthread_mutex_t g_page_lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *g_free_pages[ARENA_PAGES];
static uint32_t g_returned; /* how many there are of them */
static int g_order; /* of the last block of pages */
static uint8_t *g_block; /* the next one, or NULL: there is none */
static uint32_t g_page_frees;
static uint32_t g_limit = ARENA_PAGES;
static jmp_buf g_panic;
static _Thread_local uint32_t t_cpu;
static _Thread_local uint32_t t_irqs_off;

uint32_t hal_cpu_get_id(void) { return t_cpu; }
void hal_cpu_disable_interrupts(void) { t_irqs_off = 1U; }
void hal_cpu_enable_interrupts(void) { t_irqs_off = 0U; }
static uint32_t g_locks; /* more or less, and only of one CPU */
hal_irq_state_t hal_irq_save_disable(void) {
  ++g_locks;
  hal_irq_state_t state = t_irqs_off;
  t_irqs_off = 1U;
  return state;
}
void hal_irq_restore(hal_irq_state_t state) { t_irqs_off = (uint32_t)state; }
void arch_cpu_relax(void) {}
void hal_serial_write(const char *text) { (void)text; }
void hal_serial_write_hex(uint64_t value) { (void)value; }
void kernel_panic(const char *text) { (void)text; assert(t_irqs_off == 0U); longjmp(g_panic, 1); }

phys_addr_t mm_alloc_page(uint32_t node) {
  (void)node;
  assert(t_irqs_off == 0U); /* it may take long */
  if (g_limit == 0U) return 0U;
  pthread_mutex_lock(&g_page_lock);
  uint8_t *page = g_returned != 0U ? g_free_pages[--g_returned]
                  : g_pages < g_limit ? g_arena[g_pages++] : NULL;
  pthread_mutex_unlock(&g_page_lock);
  if (page == NULL) return 0U;
  phys_to_page((phys_addr_t)(uintptr_t)page)->flags = PAGE_FLAG_KERNEL;
  return (phys_addr_t)(uintptr_t)page;
}
phys_addr_t mm_alloc_pages_order(int order, uint32_t node, uint32_t flags) {
  (void)node;
  g_order = order;
  if (g_block == NULL) return 0U;
  phys_addr_t block = (phys_addr_t)(uintptr_t)g_block;
  phys_to_page(block)->flags = flags;
  return block;
}
void mm_free_page(phys_addr_t page) {
  assert(t_irqs_off == 0U && (phys_to_page(page)->flags & PAGE_FLAG_SLAB) == 0U);
  phys_to_page(page)->flags = 0U;
  memset((void *)(uintptr_t)page, 0xAA, PAGE_SIZE); /* nobody may use it any more */
  pthread_mutex_lock(&g_page_lock);
  g_free_pages[g_returned++] = (uint8_t *)(uintptr_t)page;
  ++g_page_frees;
  pthread_mutex_unlock(&g_page_lock);
}
page_t *phys_to_page(phys_addr_t page) {
  const uintptr_t offset = (uintptr_t)page - (uintptr_t)g_arena;
  return offset < sizeof(g_arena) ? &g_page[offset / PAGE_SIZE] : NULL;
}
void *physmap_phys_to_virt(phys_addr_t phys) { return (void *)(uintptr_t)phys; }
phys_addr_t physmap_virt_to_phys(const void *virt) { return (phys_addr_t)(uintptr_t)virt; }
void bh_refcount_init(bh_refcount_t *count, uint32_t value) { (void)count; (void)value; }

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

static void expect_bad_free(void *pointer) {
  if (setjmp(g_panic) == 0) {
    kfree(pointer);
    assert(!"no panic");
  }
}

static void expect_bad_cache_free(kcache_t *cache, void *pointer) {
  if (setjmp(g_panic) == 0) {
    kcache_free(cache, pointer);
    assert(!"no panic");
  }
}

/* A second release stops the kernel, and nothing has changed before */
static void test_double_free(void) {
  t_cpu = 0U;
  void *a = kmalloc(32U);
  kfree(a);
  expect_bad_free(a);
  t_cpu = 1U;
  expect_bad_free(a); /* also on another CPU */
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
    expect_bad_free(many[i]);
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

/* Only the start of what kmalloc() gave out may be freed. */
static void test_wrong_pointers(void) {
  t_cpu = 0U;
  for (size_t size = 32U; size <= 2048U; size *= 2U) {
    uint8_t *object = kmalloc(size);
    assert(object != NULL);
    expect_bad_free(object + 1);
    expect_bad_free(object + size / 2U);
    expect_bad_free(object + size - 1U);
    kfree(object);
    expect_bad_free(object);
  }
  static uint8_t outside[64];
  expect_bad_free(outside);
  expect_bad_free(g_arena[ARENA_PAGES - 1U]); /* a page of somebody else */

  g_block = g_arena[ARENA_PAGES - 4U];
  uint8_t *block = kmalloc(3U * PAGE_SIZE);
  assert(block == g_block);
  g_block = NULL;
  const uint32_t frees = g_page_frees;
  expect_bad_free(block + 16);
  expect_bad_free(block + PAGE_SIZE);
  assert(g_page_frees == frees);
  kfree(block);
  assert(g_page_frees == frees + 1U);
  expect_bad_free(block);
  assert(g_page_frees == frees + 1U);

  static kcache_t cache;
  cache.object_size = 48U;
  cache.objs_per_page = PAGE_SIZE / 48U;
  uint8_t *object = kcache_alloc(&cache);
  void *other = kmalloc(1024U);
  expect_bad_cache_free(&cache, object + 16);
  expect_bad_cache_free(&cache, object + 85U * 48U); /* behind the last one of the page */
  expect_bad_cache_free(&cache, other);
  kcache_free(&cache, object);
  expect_bad_cache_free(&cache, object);
  kfree(other);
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
    if (i % 512U == 0U) { /* now and then nearly everything is free */
      for (uint32_t k = 0; k < SLOTS; ++k) {
        kfree(__atomic_exchange_n(&g_exchange[k], NULL, __ATOMIC_ACQ_REL));
      }
      kmem_return_stock();
    }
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

static uint32_t g_stop;
static uint32_t g_returned_meanwhile;

/* The housekeeping of each CPU runs on that CPU, between other work. Here it has one of its own,
 * whose stock is always empty, and the workers return their stocks themselves. */
static void *housekeeper(void *arg) {
  (void)arg;
  t_cpu = CPUS;
  while (__atomic_load_n(&g_stop, __ATOMIC_RELAXED) == 0U) {
    g_returned_meanwhile += kmem_return_pages();
  }
  return NULL;
}

static void test_cpus_exchange_objects(void) {
  pthread_t threads[CPUS];
  pthread_t keeper;
  assert(pthread_create(&keeper, NULL, housekeeper, NULL) == 0);
  for (uint32_t i = 0; i < CPUS; ++i) {
    assert(pthread_create(&threads[i], NULL, worker, (void *)(uintptr_t)i) == 0);
  }
  for (uint32_t i = 0; i < CPUS; ++i) {
    assert(pthread_join(threads[i], NULL) == 0);
  }
  __atomic_store_n(&g_stop, 1U, __ATOMIC_RELAXED);
  assert(pthread_join(keeper, NULL) == 0);
  assert(g_returned_meanwhile != 0U);
  for (uint32_t i = 0; i < SLOTS; ++i) {
    kfree(g_exchange[i]);
  }
}

static uint32_t pages_out(void) { return g_pages - g_returned; }

/* After a burst each cache keeps one empty page. A page goes only if it was empty twice in a row,
 * and never while somebody has one of its objects, or a CPU keeps one. */
static void test_empty_pages_go_back(void) {
  static void *objects[CLASS_PAGES * 128U];
  for (t_cpu = 0U; t_cpu < CPUS; ++t_cpu) kmem_return_stock();
  t_cpu = 0U;
  (void)kmem_return_pages();
  (void)kmem_return_pages();
  assert(kmem_return_pages() == 0U);
  const uint32_t before = pages_out();

  for (size_t size = 32U; size <= 2048U; size *= 2U) {
    const uint32_t per_page = (uint32_t)(PAGE_SIZE / size);
    const uint32_t count = 8U * per_page;
    for (uint32_t i = 0; i < count; ++i) {
      objects[i] = kmalloc(size);
      assert(objects[i] != NULL);
      memset(objects[i], 0x5A, size);
    }
    assert(pages_out() >= before + 7U);
    for (uint32_t i = 1U; i < count; ++i) {
      if (i != count / 2U) kfree(objects[i]);
    }
    kmem_return_stock();
    assert(kmem_return_pages() == 0U); /* seen empty for the first time */
    const uint32_t gone = kmem_return_pages();
    assert(gone >= 5U && kmem_return_pages() == 0U);
    for (size_t b = 0; b < size; ++b) {
      assert(((uint8_t *)objects[0])[b] == 0x5A && ((uint8_t *)objects[count / 2U])[b] == 0x5A);
    }

    /* A second release is still seen after the page has gone */
    uint32_t seen = 0U;
    for (uint32_t i = 1U; i < count; ++i) {
      const page_t *page = phys_to_page((phys_addr_t)(uintptr_t)objects[i]);
      if ((page->flags & PAGE_FLAG_SLAB) != 0U) continue;
      expect_bad_free(objects[i]);
      ++seen;
    }
    assert(seen == gone * per_page);
    kfree(objects[0]);
    kfree(objects[count / 2U]);

    /* A page in use again in between stays */
    kmem_return_stock();
    (void)kmem_return_pages();
    for (uint32_t i = 0; i < count; ++i) objects[i] = kmalloc(size);
    assert(kmem_return_pages() == 0U);
    for (uint32_t i = 0; i < count; ++i) kfree(objects[i]);
    kmem_return_stock();
    assert(kmem_return_pages() == 0U);
    (void)kmem_return_pages();
    assert(pages_out() <= before + 1U && kmem_return_pages() == 0U);
  }

  /* What another CPU keeps holds its page, until that CPU returns it */
  for (uint32_t i = 0; i < 128U; ++i) objects[i] = kmalloc(256U);
  t_cpu = 1U;
  for (uint32_t i = 0; i < 128U; i += 16U) kfree(objects[i]); /* 8 pages, one of each */
  t_cpu = 0U;
  for (uint32_t i = 0; i < 128U; ++i) {
    if (i % 16U != 0U) kfree(objects[i]);
  }
  kmem_return_stock();
  (void)kmem_return_pages();
  assert(kmem_return_pages() == 0U);
  t_cpu = 1U;
  kmem_return_stock();
  t_cpu = 0U;
  (void)kmem_return_pages();
  assert(kmem_return_pages() >= 6U);

  /* Also the pages of a cache with a size of its own */
  kcache_t *cache = kcache_create("test", 240U);
  assert(cache != NULL);
  for (uint32_t i = 0; i < 5U * 17U; ++i) objects[i] = kcache_alloc(cache);
  assert(cache->num_pages == 5U);
  for (uint32_t i = 0; i < 5U * 17U; ++i) kcache_free(cache, objects[i]);
  (void)kmem_return_pages();
  assert(kmem_return_pages() == 4U && cache->num_pages == 1U);
  assert(kcache_alloc(cache) == objects[0]);

  /* It is asked for every second, so it must not look at places without a page */
  for (uint32_t i = 0; i < 17U; ++i) objects[i] = kcache_alloc(cache);
  assert(cache->num_pages == 2U);
  g_locks = 0U;
  (void)kmem_return_pages();
  assert(g_locks == 2U); /* the other caches have one page at most */
}

static void test_no_memory(void) {
  t_cpu = 0U;
  g_limit = 0U;
  while (kmalloc(2048U) != NULL) {
  }
  assert(kmalloc(2048U) == NULL && t_irqs_off == 0U);
  g_limit = ARENA_PAGES;
}

/* A cache gives away the lowest free object, every object of a page, and nothing behind it.
 * The sizes leave the last word of the bitmap full, nearly empty and partly used. */
static void test_cache_takes_lowest_free(void) {
  static const size_t sizes[] = {32U, 48U, 64U, 112U, 128U, 240U, 1360U, 2048U, 4096U};
  static kcache_t cache;
  static void *objects[2U * KCACHE_MAX_OBJS_PER_PAGE];
  t_cpu = 0U;
  for (uint32_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); ++s) {
    const uint32_t per_page = (uint32_t)(PAGE_SIZE / sizes[s]);
    memset(&cache, 0, sizeof(cache));
    cache.object_size = sizes[s];
    cache.objs_per_page = per_page;
    for (uint32_t i = 0; i < 2U * per_page; ++i) {
      objects[i] = kcache_alloc(&cache);
      assert(cache.num_pages == i / per_page + 1U);
      assert((uintptr_t)objects[i] == cache.pages[i / per_page] + (i % per_page) * sizes[s]);
    }
    /* The last object of the first page, then one before it */
    void *last = objects[per_page - 1U];
    void *middle = objects[per_page / 2U];
    kcache_free(&cache, objects[2U * per_page - 1U]);
    kcache_free(&cache, last);
    assert(kcache_alloc(&cache) == last);
    if (middle != last) {
      kcache_free(&cache, last);
      kcache_free(&cache, middle);
      assert(kcache_alloc(&cache) == middle && kcache_alloc(&cache) == last);
    }
    assert(kcache_alloc(&cache) == objects[2U * per_page - 1U] && cache.num_pages == 2U);
  }
}

/* A size that no block can have fails, and does not count up to it. */
static void test_sizes(void) {
  t_cpu = 0U;
  g_order = -1;
  assert(kmalloc(2049U) == NULL && g_order == 0);
  assert(kmalloc(PAGE_SIZE) == NULL && g_order == 0);
  assert(kmalloc(PAGE_SIZE + 1U) == NULL && g_order == 1);
  assert(kmalloc((size_t)PAGE_SIZE << (KMALLOC_MAX_ORDER - 1)) == NULL && g_order == KMALLOC_MAX_ORDER - 1);
  g_order = -1;
  assert(kmalloc(((size_t)PAGE_SIZE << (KMALLOC_MAX_ORDER - 1)) + 1U) == NULL && g_order == -1);
  assert(kmalloc((size_t)-1) == NULL && kzalloc((size_t)-1 / 2U + 2U) == NULL && g_order == -1);
  void *none = kmalloc(0U);
  assert(none != NULL);
  kfree(none);
}

int main(void) {
  test_sizes();
  test_free_on_another_cpu();
  test_double_free();
  test_wrong_pointers();
  test_cpus_exchange_objects();
  test_cache_takes_lowest_free();
  test_nothing_is_lost(32U, 16U);
  test_nothing_is_lost(64U, 16U);
  test_nothing_is_lost(256U, 16U);
  test_nothing_is_lost(512U, 0U);
  test_empty_pages_go_back();
  test_no_memory();
  printf("test_slab_stock passed\n");
  return 0;
}
