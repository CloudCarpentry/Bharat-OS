/** @file slab.c \brief SLAB memory allocator implementation. */

#include "slab.h"
#include "mm.h"
#include "numa.h"
#include "mm/physmap.h"
#include "bharat/cpu_local.h"
#include "bharat/kernel/ds/bh_bitscan.h"
#include "hal/hal.h"
#include "mm/rt_pool.h"
#include "panic.h"
#include "spinlock.h"
#include <stdbool.h>
#include <stddef.h>
#include "lib/base/string.h"

#define NUM_SLAB_SIZES 7
#define SLAB_SIZE(index) ((size_t)SLAB_MIN_OBJECT_SIZE << (index)) /* 32 to 2048 */
#define SLAB_MAX_SIZE SLAB_SIZE(NUM_SLAB_SIZES - 1)

static kcache_t slab_caches[NUM_SLAB_SIZES];
static int slab_initialized = 0;
static kcache_t *g_created; /* by kcache_create(), which nothing undoes */

/* The caches are shared by all CPUs, and every CPU keeps some free kmalloc() objects of its
 * own in front of them. An object belongs to whoever frees it, wherever it was allocated, so
 * no CPU ever waits for another one's stock.
 *
 * No operation searches: the page of an object names its cache (page_t), and a cache has a bit
 * for each page with a free object. What is left are at most KCACHE_BITMAP_WORDS_PER_PAGE words
 * for each object, under the lock and with interrupts disabled. */
#define STOCK_SIZES 4U /* larger objects are rare, and a stock would hold back whole pages */
#define STOCK_MAX   16U
#define STOCK_BATCH (STOCK_MAX / 2U)
_Static_assert(KCACHE_MAX_PAGES <= 256 && KCACHE_MAX_OBJS_PER_PAGE <= 256, "slab_ref_t");

typedef uint16_t slab_ref_t; /* page of the cache << 8 | object in the page */

typedef struct {
    uint32_t count[STOCK_SIZES];
    slab_ref_t objects[STOCK_SIZES][STOCK_MAX];
} __attribute__((aligned(64))) slab_stock_t;

/* Only its own CPU uses a stock, with interrupts disabled. */
static slab_stock_t g_stock[MAX_CPUS];
/* 1 = in a stock. The shared bitmap counts such an object as allocated. */
static uint32_t g_stocked[STOCK_SIZES][KCACHE_MAX_PAGES][KCACHE_BITMAP_WORDS_PER_PAGE];

static void kcache_init(kcache_t *cache, const char *name, size_t size) {
    memset(cache, 0, sizeof(*cache));
    cache->name = name;
    cache->object_size = size;
    cache->objs_per_page = (uint32_t)(PAGE_SIZE / size);
    spin_lock_init(&cache->lock);
}

static void init_slab(void) {
    if (slab_initialized) return;
    for (uint32_t i = 0; i < NUM_SLAB_SIZES; i++) {
        kcache_init(&slab_caches[i], "kmalloc_slab", SLAB_SIZE(i));
        slab_caches[i].has_stock = i < STOCK_SIZES;
    }
    slab_initialized = 1;
}

// Custom kcache implementation
kcache_t* kcache_create(const char* name, size_t size) {
    if (size > PAGE_SIZE) return NULL;
    if (size < SLAB_MIN_OBJECT_SIZE) {
        size = SLAB_MIN_OBJECT_SIZE;
    } else {
        size = (size + 15) & ~(size_t)15;
    }

    kcache_t* c = (kcache_t*)kmalloc(sizeof(kcache_t));
    if (!c) return NULL;
    kcache_init(c, name, size);
    c->next = __atomic_load_n(&g_created, __ATOMIC_RELAXED);
    while (!__atomic_compare_exchange_n(&g_created, &c->next, c, false, __ATOMIC_RELEASE,
                                        __ATOMIC_RELAXED)) {
    }
    return c;
}

static void *slab_object(const kcache_t *cache, slab_ref_t ref) {
    phys_addr_t paddr = cache->pages[ref >> 8] + (ref & 0xFFU) * cache->object_size;
    void *vptr = physmap_phys_to_virt(paddr);
    return vptr ? vptr : (void *)(uintptr_t)paddr;
}

/* The cache of the object that starts here, or NULL if none does. A page stays
 * with its cache as long as one of its objects is in use, so this needs no lock. */
static kcache_t *kcache_find(phys_addr_t paddr, slab_ref_t *out) {
    const page_t *page = phys_to_page(paddr);
    if (!page || (page->flags & PAGE_FLAG_SLAB) == 0U) return NULL;
    kcache_t *cache = (kcache_t *)(uintptr_t)page->object_id;
    const uint32_t offset = (uint32_t)(paddr & (PAGE_SIZE - 1U));
    const uint32_t size = (uint32_t)cache->object_size;
    const uint32_t index = offset / size;
    if (index * size != offset || index >= cache->objs_per_page) return NULL;
    *out = (slab_ref_t)((page->reserved << 8) | index);
    return cache;
}

/* Somebody still uses what is freed here, or will be given it twice. To go on would let one
 * program change the kernel's objects of another. */
static void bad_free(const void *ptr, const void *caller) {
    hal_serial_write("KMEM: bad free of ");
    hal_serial_write_hex((uintptr_t)ptr);
    hal_serial_write(" from PC: ");
    hal_serial_write_hex((uintptr_t)caller);
    hal_serial_write("\n");
    kernel_panic("KMEM: freed twice, or not the start of an allocation\n");
}

/* Caller holds the lock of the cache. Takes the lowest free objects. */
static uint32_t kcache_take_locked(kcache_t *cache, slab_ref_t *out, uint32_t wanted) {
    uint32_t taken = 0;
    for (uint32_t w = 0; w < KCACHE_PAGE_WORDS; w++) {
        while (cache->pages_with_free[w] != 0U && taken < wanted) {
            const uint32_t p = w * 32U + bh_ctz_u32(cache->pages_with_free[w]);
            bool left = false;
            for (uint32_t first = 0; first < cache->objs_per_page; first += 32u) {
                uint32_t *word = &cache->free_bitmap[p][first / 32u];
                const uint32_t objects = cache->objs_per_page - first;
                const uint32_t used = *word;
                uint32_t free = ~used & (objects < 32u ? (1U << objects) - 1U : UINT32_MAX);
                if (free == 0U) continue;

                uint32_t took = 0U;
                while (free != 0U && taken < wanted) {
                    const uint32_t bit = bh_ctz_u32(free);
                    free &= free - 1U;
                    took |= 1U << bit;
                    out[taken++] = (slab_ref_t)((p << 8) | (first + bit));
                }
                /* stock_free() reads the word without the lock */
                __atomic_store_n(word, used | took, __ATOMIC_RELAXED);
                left = left || free != 0U;
                if (left) break;
            }
            if (!left) cache->pages_with_free[w] &= ~(1U << (p % 32U));
        }
    }
    return taken;
}

/* Returns how many of the wanted objects it got. */
static uint32_t kcache_take(kcache_t *cache, slab_ref_t *out, uint32_t wanted) {
    hal_irq_state_t irq_state;
    spin_lock_irqsave(&cache->lock, &irq_state);
    uint32_t taken = kcache_take_locked(cache, out, wanted);
    bool full = cache->num_pages >= KCACHE_MAX_PAGES;
    spin_unlock_irqrestore(&cache->lock, irq_state);
    if (taken != 0U || full) return taken; // simple limitation

    // Not under the lock, because the page allocator takes its own locks
    phys_addr_t paddr = mm_alloc_page(NUMA_NODE_ANY);
    page_t *page = paddr ? phys_to_page(paddr) : NULL;
    if (!page) return 0U;

    spin_lock_irqsave(&cache->lock, &irq_state);
    bool added = cache->num_pages < KCACHE_MAX_PAGES;
    if (added) {
        uint32_t w = 0U;
        while (cache->pages_used[w] == UINT32_MAX) w++;
        const uint32_t p = w * 32U + bh_ctz_u32(~cache->pages_used[w]);
        cache->pages_used[w] |= 1U << (p % 32U);
        cache->pages_empty[w] &= ~(1U << (p % 32U));
        __atomic_store_n(&cache->num_pages, cache->num_pages + 1U, __ATOMIC_RELAXED);
        cache->pages[p] = paddr;
        cache->pages_with_free[p / 32U] |= 1U << (p % 32U);
        page->object_id = (uintptr_t)cache;
        page->reserved = (uint16_t)p;
        page->flags |= PAGE_FLAG_SLAB;
    }
    taken = kcache_take_locked(cache, out, wanted);
    spin_unlock_irqrestore(&cache->lock, irq_state);

    if (!added) mm_free_page(paddr);
    return taken;
}

/* False if one of them was free already */
static bool kcache_put(kcache_t *cache, const slab_ref_t *refs, uint32_t count) {
    bool ok = true;
    hal_irq_state_t irq_state;
    spin_lock_irqsave(&cache->lock, &irq_state);
    for (uint32_t k = 0; k < count; k++) {
        const uint32_t i = refs[k] & 0xFFU;
        const uint32_t p = refs[k] >> 8;
        const uint32_t bit = 1U << (i % 32u);
        uint32_t *word = &cache->free_bitmap[p][i / 32u];
        if ((*word & bit) == 0U) {
            ok = false;
            continue;
        }
        __atomic_store_n(word, *word & ~bit, __ATOMIC_RELAXED);
        cache->pages_with_free[p / 32U] |= 1U << (p % 32U);
    }
    spin_unlock_irqrestore(&cache->lock, irq_state);
    return ok;
}

void* kcache_alloc(kcache_t* cache) {
    if (!cache || cache->object_size == 0) return NULL;
    slab_ref_t ref;
    return kcache_take(cache, &ref, 1U) != 0U ? slab_object(cache, ref) : NULL;
}

void kcache_free(kcache_t* cache, void* obj) {
    if (!cache || !obj) return;
    phys_addr_t paddr = physmap_virt_to_phys(obj);
    if (!paddr) paddr = (phys_addr_t)(uintptr_t)obj;

    slab_ref_t ref;
    if (kcache_find(paddr, &ref) != cache || !kcache_put(cache, &ref, 1U)) {
        bad_free(obj, __builtin_return_address(0));
    }
}

static uint32_t *stocked_word(uint32_t size, slab_ref_t ref) {
    return &g_stocked[size][ref >> 8][(ref & 0xFFU) / 32u];
}

/* Returns false if the object is in a stock already. */
static bool mark_stocked(uint32_t size, slab_ref_t ref) {
    uint32_t bit = 1U << (ref % 32u);
    return (__atomic_fetch_or(stocked_word(size, ref), bit, __ATOMIC_ACQ_REL) & bit) == 0U;
}

static void unmark_stocked(uint32_t size, slab_ref_t ref) {
    (void)__atomic_fetch_and(stocked_word(size, ref), ~(1U << (ref % 32u)), __ATOMIC_ACQ_REL);
}

static void *stock_alloc(uint32_t size) {
    kcache_t *cache = &slab_caches[size];
    hal_irq_state_t irq_state = hal_irq_save_disable();
    slab_stock_t *stock = &g_stock[hal_cpu_get_id()];
    if (stock->count[size] != 0U) {
        slab_ref_t ref = stock->objects[size][--stock->count[size]];
        unmark_stocked(size, ref);
        hal_irq_restore(irq_state);
        return slab_object(cache, ref);
    }
    hal_irq_restore(irq_state);

    slab_ref_t refs[STOCK_BATCH];
    uint32_t taken = kcache_take(cache, refs, STOCK_BATCH);
    if (taken == 0U) return NULL;

    /* Meanwhile the thread may have moved, or an interrupt may have filled the stock */
    irq_state = hal_irq_save_disable();
    stock = &g_stock[hal_cpu_get_id()];
    uint32_t left = taken;
    while (left > 1U && stock->count[size] < STOCK_MAX) {
        slab_ref_t ref = refs[--left];
        (void)mark_stocked(size, ref);
        stock->objects[size][stock->count[size]++] = ref;
    }
    hal_irq_restore(irq_state);
    if (left > 1U) (void)kcache_put(cache, &refs[1], left - 1U);
    return slab_object(cache, refs[0]);
}

/* False if the object is free already */
static bool stock_free(uint32_t size, slab_ref_t ref) {
    kcache_t *cache = &slab_caches[size];
    slab_ref_t surplus[STOCK_BATCH];
    uint32_t count = 0U;

    hal_irq_state_t irq_state = hal_irq_save_disable();
    uint32_t allocated = __atomic_load_n(&cache->free_bitmap[ref >> 8][(ref & 0xFFU) / 32u],
                                         __ATOMIC_RELAXED);
    const bool ok = (allocated & (1U << (ref % 32u))) != 0U && mark_stocked(size, ref);
    if (ok) {
        slab_stock_t *stock = &g_stock[hal_cpu_get_id()];
        if (stock->count[size] == STOCK_MAX) {
            while (count < STOCK_BATCH) {
                surplus[count] = stock->objects[size][--stock->count[size]];
                unmark_stocked(size, surplus[count++]);
            }
        }
        stock->objects[size][stock->count[size]++] = ref;
    }
    hal_irq_restore(irq_state);
    if (count != 0U) (void)kcache_put(cache, surplus, count);
    return ok;
}

void kmem_return_stock(void) {
    for (uint32_t size = 0; size < STOCK_SIZES; ++size) {
        kcache_t *cache = &slab_caches[size];
        /* An object in a stock holds its whole page back, but a single page stays anyway */
        if (__atomic_load_n(&cache->num_pages, __ATOMIC_RELAXED) < 2U) continue;

        slab_ref_t refs[STOCK_MAX];
        uint32_t count = 0U;
        hal_irq_state_t irq_state = hal_irq_save_disable();
        slab_stock_t *stock = &g_stock[hal_cpu_get_id()];
        while (stock->count[size] != 0U) {
            refs[count] = stock->objects[size][--stock->count[size]];
            unmark_stocked(size, refs[count++]);
        }
        hal_irq_restore(irq_state);
        if (count != 0U) (void)kcache_put(cache, refs, count);
    }
}

/* Takes the page from the cache if it is empty now and was so before. Looks at one page only, so
 * that nobody waits long for the lock. */
static phys_addr_t kcache_remove_page(kcache_t *cache, uint32_t p, bool *kept) {
    const uint32_t w = p / 32U;
    const uint32_t bit = 1U << (p % 32U);
    phys_addr_t paddr = 0U;
    hal_irq_state_t irq_state;
    spin_lock_irqsave(&cache->lock, &irq_state);
    uint32_t in_use = (cache->pages_used[w] & bit) == 0U ? 1U : 0U;
    for (uint32_t i = 0; i < KCACHE_BITMAP_WORDS_PER_PAGE; ++i) in_use |= cache->free_bitmap[p][i];
    if (in_use != 0U) {
        cache->pages_empty[w] &= ~bit;
    } else if (!*kept) {
        *kept = true; /* for the next allocation, also in an interrupt handler */
    } else if ((cache->pages_empty[w] & bit) == 0U) {
        cache->pages_empty[w] |= bit;
    } else {
        paddr = cache->pages[p];
        page_t *page = phys_to_page(paddr);
        page->flags &= ~PAGE_FLAG_SLAB;
        page->object_id = 0U;
        page->reserved = 0U;
        cache->pages[p] = 0U;
        cache->pages_used[w] &= ~bit;
        cache->pages_with_free[w] &= ~bit;
        cache->pages_empty[w] &= ~bit;
        __atomic_store_n(&cache->num_pages, cache->num_pages - 1U, __ATOMIC_RELAXED);
    }
    spin_unlock_irqrestore(&cache->lock, irq_state);
    return paddr;
}

static uint32_t kcache_return_pages(kcache_t *cache) {
    uint32_t returned = 0U;
    bool kept = false;
    if (__atomic_load_n(&cache->num_pages, __ATOMIC_RELAXED) < 2U) return 0U;
    for (uint32_t p = 0; p < KCACHE_MAX_PAGES; ++p) {
        /* Most places are empty. One that gets its page now has nothing to return yet. */
        if ((__atomic_load_n(&cache->pages_used[p / 32U], __ATOMIC_RELAXED) & (1U << (p % 32U))) == 0U)
            continue;
        const phys_addr_t paddr = kcache_remove_page(cache, p, &kept);
        if (paddr == 0U) continue;
        mm_free_page(paddr); /* not under the lock, as it takes others and clears the page */
        ++returned;
    }
    return returned;
}

uint32_t kmem_return_pages(void) {
    uint32_t returned = 0U;
    if (!slab_initialized) return 0U;
    for (uint32_t i = 0; i < NUM_SLAB_SIZES; ++i) returned += kcache_return_pages(&slab_caches[i]);
    for (kcache_t *cache = __atomic_load_n(&g_created, __ATOMIC_ACQUIRE); cache; cache = cache->next) {
        returned += kcache_return_pages(cache);
    }
    return returned;
}

/* Blocks of whole pages. The page allocator only has powers of two. */
static void *kmalloc_pages(size_t size) {
    const size_t pages = (size - 1U) / PAGE_SIZE + 1U;
    int order = 0;
    while (((size_t)1U << order) < pages) {
        if (++order >= KMALLOC_MAX_ORDER) return NULL;
    }
    phys_addr_t p = mm_alloc_pages_order(order, NUMA_NODE_ANY,
                                         PAGE_FLAG_KERNEL | PAGE_FLAG_KMALLOC);
    if (!p) return NULL;
    void *vptr = physmap_phys_to_virt(p);
    return vptr ? vptr : (void *)(uintptr_t)p;
}

void* kmalloc(size_t size) {
    if (!slab_initialized) init_slab();

    void *reserved = NULL;
    if (rt_pool_serve(size, &reserved)) return reserved;
    if (size > SLAB_MAX_SIZE) return kmalloc_pages(size);

    uint32_t i = 0;
    while (size > SLAB_SIZE(i)) i++;
    return i < STOCK_SIZES ? stock_alloc(i) : kcache_alloc(&slab_caches[i]);
}

void* kzalloc(size_t size) {
    void* ptr = kmalloc(size);
    if (ptr) {
        // memset expects a virtual address
        memset(ptr, 0, size);
    }
    return ptr;
}

void kfree(void* ptr) {
    if (!ptr) return;
    phys_addr_t paddr = physmap_virt_to_phys(ptr);
    bool ok = false;
    if (rt_pool_free(paddr, &ok)) {
        if (!ok) bad_free(ptr, __builtin_return_address(0));
        return;
    }

    slab_ref_t ref;
    kcache_t *cache = kcache_find(paddr, &ref);
    if (cache) {
        ok = cache->has_stock ? stock_free((uint32_t)(cache - slab_caches), ref)
                              : kcache_put(cache, &ref, 1U);
        if (!ok) bad_free(ptr, __builtin_return_address(0));
        return;
    }

    /* A block of whole pages. Only one of two who free it at the same time finds the mark. */
    page_t *page = phys_to_page(paddr);
    if (!page || (paddr & (PAGE_SIZE - 1U)) != 0U ||
        (__atomic_fetch_and(&page->flags, ~PAGE_FLAG_KMALLOC, __ATOMIC_ACQ_REL) &
         PAGE_FLAG_KMALLOC) == 0U) {
        bad_free(ptr, __builtin_return_address(0));
        return;
    }
    bh_refcount_init(&page->ref_count, 1); // Prepare for mm_free_page
    mm_free_page(paddr);
}
