#include "mm/rt_pool.h"

#include "bharat/kernel/ds/bh_bitscan.h"
#include "hal/hal.h"
#include "irq/bh_irq.h"
#include "mm/physmap.h"
#include "numa.h"
#include "panic.h"
#include "sched/sched.h"
#include "spinlock.h"

#define SMALLEST 32U
#define WORDS 4U /* of 32 objects each */

/* 13 pages for each CPU */
static const uint8_t g_pages_of[RT_POOL_SIZES] = {1U, 1U, 1U, 1U, 1U, 2U, 2U, 4U};
_Static_assert(PAGE_SIZE / SMALLEST <= WORDS * 32U, "one page of the smallest objects");
_Static_assert(SMALLEST << (RT_POOL_SIZES - 1U) == PAGE_SIZE, "the largest object is a page");

typedef struct {
    /* Threads of this CPU take, and any CPU gives back. Held for a fixed number of steps, with
     * interrupts disabled. */
    spinlock_t lock;
    uint32_t free[WORDS]; /* 1 = free */
    phys_addr_t base;     /* 0: nothing is reserved */
    uint32_t size;
    rt_pool_state_t state;
} rt_pool_t;

typedef struct {
    rt_pool_t of[RT_POOL_SIZES];
    uint32_t refused; /* what real-time threads of this CPU asked for in vain, strict mode only */
} __attribute__((aligned(64))) rt_pool_cpu_t;

static rt_pool_cpu_t g_pools[MAX_CPUS];

void rt_pool_reserve(void) {
    rt_pool_cpu_t *cpu = &g_pools[hal_cpu_get_id()];
    for (uint32_t i = 0; i < RT_POOL_SIZES; ++i) {
        rt_pool_t *pool = &cpu->of[i];
        if (pool->base != 0U) return;

        int order = 0;
        while ((1U << order) < g_pages_of[i]) ++order;
        const phys_addr_t base = mm_alloc_pages_order(order, NUMA_NODE_ANY, PAGE_FLAG_KERNEL);
        if (base == 0U) kernel_panic("KMEM: no memory for the objects of real-time threads\n");

        for (uint32_t p = 0; p < g_pages_of[i]; ++p) {
            page_t *page = phys_to_page(base + p * PAGE_SIZE);
            page->flags |= PAGE_FLAG_RT_POOL;
            page->object_id = (uintptr_t)pool;
        }
        pool->size = SMALLEST << i;
        const uint32_t objects = (uint32_t)(g_pages_of[i] * PAGE_SIZE / pool->size);
        for (uint32_t n = 0; n < objects; ++n) pool->free[n / 32U] |= 1U << (n % 32U);
        pool->state = (rt_pool_state_t){.objects = objects, .free = objects, .fewest = objects};
        pool->base = base;
    }
}

#if defined(BHARAT_KMEM_RT_STRICT)
#define STRICT true
#else
#define STRICT false
#endif

/* An interrupt handler has no priority of its own and gets nothing. Usually a thread that lends
 * its priority to the one that holds a lock lends it this right as well. In the strict mode only
 * a thread's own class counts, so that nobody else can empty the pools of real-time threads. */
static bool may_take(void) {
    const bh_thread_t *thread = sched_current_thread();
    if (bh_irq_in_hardirq()) return false;
    if (!STRICT) return sched_is_above_background(thread);
    return sched_is_real_time(thread) && thread->memory_setup == 0U;
}

void rt_pool_setup_begin(void) {
    bh_thread_t *thread = sched_current_thread();
    if (thread != NULL) thread->memory_setup++;
}

void rt_pool_setup_end(void) {
    bh_thread_t *thread = sched_current_thread();
    if (thread != NULL) thread->memory_setup--;
}

/* Returns whether that is the last word */
static bool none_reserved(void) {
    if (!STRICT) return false;
    __atomic_fetch_add(&g_pools[hal_cpu_get_id()].refused, 1U, __ATOMIC_RELAXED);
    return true;
}

bool rt_pool_serve(size_t size, void **out) {
    *out = NULL;
    if ((!STRICT && size > PAGE_SIZE) || !may_take()) return false;
    if (size > PAGE_SIZE) return none_reserved();
    uint32_t index = 0;
    while ((SMALLEST << index) < size) ++index;

    hal_irq_state_t irq_state = hal_irq_save_disable(); /* so that the thread stays here */
    rt_pool_t *pool = &g_pools[hal_cpu_get_id()].of[index];
    if (pool->base == 0U) {
        hal_irq_restore(irq_state);
        return none_reserved();
    }
    phys_addr_t paddr = 0U;
    spin_lock(&pool->lock);
    for (uint32_t w = 0; w < WORDS && paddr == 0U; ++w) {
        if (pool->free[w] == 0U) continue;
        const uint32_t bit = bh_ctz_u32(pool->free[w]);
        pool->free[w] &= ~(1U << bit);
        paddr = pool->base + (phys_addr_t)(w * 32U + bit) * pool->size;
    }
    if (paddr == 0U) {
        pool->state.went_empty++;
    } else if (--pool->state.free < pool->state.fewest) {
        pool->state.fewest = pool->state.free;
    }
    spin_unlock(&pool->lock);
    hal_irq_restore(irq_state);
    if (paddr == 0U) return none_reserved();

    void *object = physmap_phys_to_virt(paddr);
    *out = object ? object : (void *)(uintptr_t)paddr;
    return true;
}

bool rt_pool_free(phys_addr_t paddr, bool *ok) {
    const page_t *page = phys_to_page(paddr);
    if (page == NULL || (page->flags & PAGE_FLAG_RT_POOL) == 0U) return false;

    rt_pool_t *pool = (rt_pool_t *)(uintptr_t)page->object_id;
    const uint32_t offset = (uint32_t)(paddr - pool->base);
    const uint32_t n = offset / pool->size;
    const uint32_t bit = 1U << (n % 32U);
    hal_irq_state_t irq_state;
    spin_lock_irqsave(&pool->lock, &irq_state);
    *ok = n * pool->size == offset && (pool->free[n / 32U] & bit) == 0U;
    if (*ok) {
        pool->free[n / 32U] |= bit;
        pool->state.free++;
    }
    spin_unlock_irqrestore(&pool->lock, irq_state);
    return true;
}

rt_pool_state_t rt_pool_state(uint32_t cpu, uint32_t index) {
    rt_pool_t *pool = &g_pools[cpu].of[index];
    hal_irq_state_t irq_state;
    spin_lock_irqsave(&pool->lock, &irq_state);
    rt_pool_state_t state = pool->state;
    spin_unlock_irqrestore(&pool->lock, irq_state);
    return state;
}

uint32_t rt_pool_refused(uint32_t cpu) {
    return __atomic_load_n(&g_pools[cpu].refused, __ATOMIC_RELAXED);
}
