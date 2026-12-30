/* kmalloc() with objects reserved for real-time threads, on the real rt_pool.c and slab.c */
#include <assert.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "irq/bh_irq.h"
#include "mm.h"
#include "mm/physmap.h"
#include "mm/rt_pool.h"
#include "numa.h"
#include "sched/sched.h"
#include "slab.h"

#define CPUS 4U
#define PAGES 1024U

static uint8_t g_ram[PAGES][PAGE_SIZE] __attribute__((aligned(1U << 16)));
static page_t g_page[PAGES];
static uint32_t g_next;         /* the page allocator only counts up */
static uint32_t g_page_calls;   /* how often anybody asked it */
static bool g_no_pages;
static jmp_buf g_panic;
static _Thread_local uint32_t t_cpu;
static _Thread_local uint32_t t_irqs_off;
static _Thread_local bool t_real_time;
static bool g_in_handler;
static bh_thread_t g_thread;

uint32_t hal_cpu_get_id(void) { return t_cpu; }
void hal_cpu_disable_interrupts(void) { t_irqs_off = 1U; }
void hal_cpu_enable_interrupts(void) { t_irqs_off = 0U; }
hal_irq_state_t hal_irq_save_disable(void) { hal_irq_state_t s = t_irqs_off; t_irqs_off = 1U; return s; }
void hal_irq_restore(hal_irq_state_t state) { t_irqs_off = (uint32_t)state; }
void arch_cpu_relax(void) {}
bool bh_irq_in_hardirq(void) { return g_in_handler; }
bh_thread_t *sched_current_thread(void) { return &g_thread; }
bool sched_is_above_background(const bh_thread_t *thread) { return thread != NULL && t_real_time; }
bool sched_is_real_time(const bh_thread_t *thread) { return thread != NULL && t_real_time; }
void hal_serial_write(const char *text) { (void)text; }
void hal_serial_write_hex(uint64_t value) { (void)value; }
void kernel_panic(const char *text) { (void)text; longjmp(g_panic, 1); }

phys_addr_t mm_alloc_pages_order(int order, uint32_t node, uint32_t flags) {
  (void)node;
  assert(t_irqs_off == 0U);
  __atomic_add_fetch(&g_page_calls, 1U, __ATOMIC_RELAXED);
  if (g_no_pages) return 0U;
  g_next = (g_next + (1U << order) - 1U) & ~((1U << order) - 1U);
  if (g_next + (1U << order) > PAGES) return 0U;
  phys_addr_t phys = (phys_addr_t)(uintptr_t)g_ram[g_next];
  g_page[g_next].flags = flags;
  g_next += 1U << order;
  return phys;
}
phys_addr_t mm_alloc_page(uint32_t node) { return mm_alloc_pages_order(0, node, PAGE_FLAG_KERNEL); }
void mm_free_page(phys_addr_t page) { (void)page; }
page_t *phys_to_page(phys_addr_t page) {
  const uintptr_t offset = (uintptr_t)page - (uintptr_t)g_ram;
  return offset < sizeof(g_ram) ? &g_page[offset / PAGE_SIZE] : NULL;
}
void *physmap_phys_to_virt(phys_addr_t phys) { return (void *)(uintptr_t)phys; }
phys_addr_t physmap_virt_to_phys(const void *virt) { return (phys_addr_t)(uintptr_t)virt; }
void bh_refcount_init(bh_refcount_t *count, uint32_t value) { (void)count; (void)value; }

static bool is_reserved(const void *object) {
  return (phys_to_page((phys_addr_t)(uintptr_t)object)->flags & PAGE_FLAG_RT_POOL) != 0U;
}

static void test_before_the_cpu_starts(void) {
  t_real_time = true;
  void *early = kmalloc(64U);
#if defined(BHARAT_KMEM_RT_STRICT)
  assert(early == NULL); /* rather nothing than shared memory */
#else
  assert(early != NULL && !is_reserved(early));
  kfree(early);
#endif
  t_real_time = false;
}

/* The kernel says so if a CPU cannot have its reserve. */
static void test_reserve(void) {
  g_no_pages = true;
  if (setjmp(g_panic) == 0) {
    rt_pool_reserve();
    assert(!"no panic");
  }
  g_no_pages = false;
}

/* What must not be freed stops the kernel, and changes nothing. */
static void expect_bad_free(void *pointer) {
  if (setjmp(g_panic) == 0) {
    kfree(pointer);
    assert(!"no panic");
  }
}

static void test_every_size(void) {
  static uint8_t *objects[256];
  t_real_time = true;
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
    t_cpu = cpu;
    rt_pool_reserve();
    rt_pool_reserve(); /* only once */
    for (uint32_t index = 0; index < RT_POOL_SIZES; ++index) {
      const uint32_t size = 32U << index;
      const uint32_t count = rt_pool_state(cpu, index).objects;
      static const uint16_t expected[][RT_POOL_SIZES] = BHARAT_CONFIG_KMEM_RT_OBJECTS;
      const uint32_t groups = sizeof(expected) / sizeof(expected[0]);
      assert(count == expected[cpu < groups ? cpu : groups - 1U][index]);
      const uint32_t calls = g_page_calls;
      for (uint32_t i = 0; i < count; ++i) {
        objects[i] = kmalloc(i % 2U == 0U ? size : size / 2U + 1U);
        assert(objects[i] != NULL && is_reserved(objects[i]));
        assert((uintptr_t)objects[i] % size == 0U);
        memset(objects[i], (int)i, size);
      }
      assert(g_page_calls == calls); /* nothing depends on the page allocator */
      assert(rt_pool_state(cpu, index).free == 0U && rt_pool_state(cpu, index).went_empty == 0U);

      /* The pool counts that there is no more. Only the strict mode refuses it. */
      const uint32_t refused = rt_pool_refused(cpu);
      void *more = kmalloc(size);
      assert(rt_pool_state(cpu, index).went_empty == 1U);
#if defined(BHARAT_KMEM_RT_STRICT)
      assert(more == NULL && rt_pool_refused(cpu) == refused + 1U && g_page_calls == calls);
#else
      assert(more != NULL && !is_reserved(more) && rt_pool_refused(cpu) == refused);
      kfree(more);
#endif

      for (uint32_t i = 0; i < count; ++i) {
        for (uint32_t k = 0; k < size; ++k) assert(objects[i][k] == (uint8_t)i);
      }
      /* Another CPU frees, and it goes back to where it was */
      t_cpu = (cpu + 1U) % CPUS;
      for (uint32_t i = 0; i < count; ++i) {
        expect_bad_free(objects[i] + 1);
        expect_bad_free(objects[i] + size / 2U);
        kfree(objects[i]);
        expect_bad_free(objects[i]);
      }
      t_cpu = cpu;
      const rt_pool_state_t state = rt_pool_state(cpu, index);
      assert(state.free == count && state.fewest == 0U);
    }
  }
  t_cpu = 0U;
  t_real_time = false;
}

/* Other threads use up everything that they can get, and get nothing of the reserve. */
static void test_others_cannot_take_it(void) {
  static void *objects[PAGES * 128U];
  uint32_t count = 0U;
  for (size_t size = 32U; size <= PAGE_SIZE; size *= 2U) {
    void *object;
    while ((object = kmalloc(size)) != NULL) {
      assert(!is_reserved(object));
      objects[count++] = object;
    }
  }
  t_real_time = true;
  const uint32_t calls = g_page_calls;
  for (size_t size = 32U; size <= PAGE_SIZE; size *= 2U) {
    uint32_t index = 0U;
    while ((32U << index) < size) ++index;
    if (rt_pool_state(0U, index).objects == 0U) continue;
    void *object = kmalloc(size);
    assert(object != NULL && is_reserved(object));
    kfree(object);
  }
  assert(g_page_calls == calls);

  /* Not in the handler of an interrupt, which may have come during any thread */
  g_in_handler = true;
  assert(kmalloc(PAGE_SIZE) == NULL);
  g_in_handler = false;
  assert(kmalloc(PAGE_SIZE + 1U) == NULL);
  t_real_time = false;
  while (count != 0U) kfree(objects[--count]);
}

#if defined(BHARAT_KMEM_RT_REPORT)
static char g_console[4096];
static size_t g_printed;

void console_write_raw(const char *text, size_t length) {
  assert(g_printed + length < sizeof(g_console));
  memcpy(&g_console[g_printed], text, length);
  g_printed += length;
  g_console[g_printed] = '\0';
}

static void expect_report(const char *text) {
  g_printed = 0U;
  g_console[0] = '\0';
  rt_pool_report();
  assert(strcmp(g_console, text) == 0);
}

/* The line tells the peak, and comes again only if something has changed. */
static void test_report(void) {
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) rt_pool_restart_counts(cpu);
  expect_report("KMEM_RT: cpu 0 used 0/128 0/0 0/32 0/256 0/8 0/4 0/2 0/1 refused 0\n"
                "KMEM_RT: cpu 1 used 0/256 0/64 0/64 0/0 0/16 0/8 0/4 0/8 refused 0\n"
                "KMEM_RT: cpu 2 used 0/256 0/64 0/64 0/0 0/16 0/8 0/4 0/8 refused 0\n"
                "KMEM_RT: cpu 3 used 0/256 0/64 0/64 0/0 0/16 0/8 0/4 0/8 refused 0\n");
  expect_report("");
  t_real_time = true;
  void *first = kmalloc(200U);
  void *second = kmalloc(256U);
  void *third = kmalloc(PAGE_SIZE);
  assert(first != NULL && second != NULL && third != NULL && kmalloc(PAGE_SIZE) == NULL);
  assert(kmalloc(64U) == NULL && kmalloc(PAGE_SIZE + 1U) == NULL);
  kfree(first);
  kfree(second);
  kfree(third);
  t_real_time = false;
  const char *line = "KMEM_RT: cpu 0 used 0/128 0/0+1 0/32 2/256 0/8 0/4 0/2 1/1+1 refused 3\n";
  expect_report(line);
  expect_report("");
  rt_pool_restart_counts(0U);
}
#endif

#if defined(BHARAT_KMEM_RT_STRICT)
/* A real-time thread gets nothing of the shared memory, unless it sets something up. */
static void test_strict(void) {
  t_real_time = true;
  const uint32_t refused = rt_pool_refused(0U);
  const uint32_t calls = g_page_calls;
  assert(kmalloc(PAGE_SIZE + 1U) == NULL && rt_pool_refused(0U) == refused + 1U);
  assert(kmalloc(~(size_t)0) == NULL && rt_pool_refused(0U) == refused + 2U);
  assert(g_page_calls == calls);

  rt_pool_setup_begin();
  rt_pool_setup_begin();
  rt_pool_setup_end();
  void *block = kmalloc(4U * PAGE_SIZE);
  void *object = kmalloc(32U);
  rt_pool_setup_end();
  assert(block != NULL && object != NULL && !is_reserved(object));
  assert(rt_pool_refused(0U) == refused + 2U);
  void *reserved = kmalloc(32U);
  assert(is_reserved(reserved));
  kfree(reserved);
  kfree(object);
  kfree(block);

  /* A handler is not the thread that it interrupted */
  g_in_handler = true;
  object = kmalloc(64U);
  g_in_handler = false;
  assert(object != NULL && !is_reserved(object));
  kfree(object);
  t_real_time = false;
}
#endif

#define SLOTS 64U
static uintptr_t *g_exchange[SLOTS];

static void *worker(void *arg) {
  t_cpu = (uint32_t)(uintptr_t)arg;
  t_real_time = true;
  uint32_t random = 12345U + t_cpu;
  for (uint32_t i = 0; i < 100000U; ++i) {
    random = random * 1664525U + 1013904223U;
    uintptr_t *object = kmalloc(32U << ((random >> 8) % 6U));
    if (object != NULL) object[0] = (uintptr_t)object;
    object = __atomic_exchange_n(&g_exchange[(random >> 16) % SLOTS], object, __ATOMIC_ACQ_REL);
    if (object != NULL) {
      assert(object[0] == (uintptr_t)object);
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
  for (uint32_t i = 0; i < CPUS; ++i) assert(pthread_join(threads[i], NULL) == 0);
  for (uint32_t i = 0; i < SLOTS; ++i) kfree(g_exchange[i]);
  for (uint32_t cpu = 0; cpu < CPUS; ++cpu) {
    for (uint32_t index = 0; index < RT_POOL_SIZES; ++index) {
      const rt_pool_state_t state = rt_pool_state(cpu, index);
      assert(state.free == state.objects);
    }
  }
}

int main(void) {
  test_before_the_cpu_starts();
  test_reserve();
  test_every_size();
#if defined(BHARAT_KMEM_RT_STRICT)
  test_strict();
#endif
#if defined(BHARAT_KMEM_RT_REPORT)
  test_report();
#endif
  test_others_cannot_take_it();
  test_cpus_exchange_objects();
  printf("test_rt_pool passed\n");
  return 0;
}
