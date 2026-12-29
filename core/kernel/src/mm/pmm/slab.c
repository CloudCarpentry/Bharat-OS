/** @file slab.c \brief SLAB memory allocator implementation. */

#include "slab.h"
#include "mm.h"
#include "numa.h"
#include "mm/physmap.h"
#include "bharat/cpu_local.h"
#include "bharat/kernel/ds/bh_bitscan.h"
#include "hal/hal.h"
#include "spinlock.h"
#include <stdbool.h>
#include <stddef.h>
#include "lib/base/string.h"

#define NUM_SLAB_SIZES 7

static size_t slab_sizes[NUM_SLAB_SIZES] = { 32, 64, 128, 256, 512, 1024, 2048 };
static kcache_t slab_caches[NUM_SLAB_SIZES];
static int slab_initialized = 0;
/* The caches are shared by all CPUs, and every CPU keeps some free kmalloc() objects of its
 * own in front of them. An object belongs to whoever frees it, wherever it was allocated, so
 * no CPU ever waits for another one's stock. */
static spinlock_t g_slab_lock;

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

static void init_slab() {
    if (slab_initialized) return;
    for (int i = 0; i < NUM_SLAB_SIZES; i++) {
        slab_caches[i].name = "kmalloc_slab";
        slab_caches[i].object_size = slab_sizes[i];
        slab_caches[i].num_pages = 0;
        slab_caches[i].objs_per_page = PAGE_SIZE / slab_caches[i].object_size;
        slab_caches[i].bitmap_words_per_page = (slab_caches[i].objs_per_page + 31u) / 32u;
        for (int j = 0; j < KCACHE_MAX_PAGES; j++) {
            for (int w = 0; w < KCACHE_BITMAP_WORDS_PER_PAGE; w++) {
                slab_caches[i].free_bitmap[j][w] = 0;
            }
        }
    }
    slab_initialized = 1;
}

// Custom kcache implementation
kcache_t* kcache_create(const char* name, size_t size) {
    // Force minimum 16-byte alignment
    if (size < SLAB_MIN_OBJECT_SIZE) {
        size = SLAB_MIN_OBJECT_SIZE;
    } else {
        size = (size + 15) & ~15;
    }

    kcache_t* c = (kcache_t*)kmalloc(sizeof(kcache_t));
    if (!c) return NULL;
    c->name = name;
    c->object_size = size;
    c->num_pages = 0;
    c->objs_per_page = PAGE_SIZE / size;
    c->bitmap_words_per_page = (c->objs_per_page + 31u) / 32u;
    for (int j = 0; j < KCACHE_MAX_PAGES; j++) {
        for (int w = 0; w < KCACHE_BITMAP_WORDS_PER_PAGE; w++) {
            c->free_bitmap[j][w] = 0;
        }
    }
    return c;
}

static void *slab_object(const kcache_t *cache, slab_ref_t ref) {
    phys_addr_t paddr = cache->pages[ref >> 8] + (ref & 0xFFU) * cache->object_size;
    void *vptr = physmap_phys_to_virt(paddr);
    return vptr ? vptr : (void *)(uintptr_t)paddr;
}

/* Pages are only ever added, so this needs no lock. */
static bool kcache_find(const kcache_t *cache, phys_addr_t paddr, slab_ref_t *out) {
    uint32_t pages = __atomic_load_n(&cache->num_pages, __ATOMIC_ACQUIRE);
    for (uint32_t p = 0; p < pages; p++) {
        if (paddr >= cache->pages[p] && paddr < cache->pages[p] + PAGE_SIZE) {
            *out = (slab_ref_t)((p << 8) | (uint32_t)((paddr - cache->pages[p]) / cache->object_size));
            return true;
        }
    }
    return false;
}

/* Caller holds the allocator lock. Takes the lowest free objects. */
static uint32_t kcache_take_locked(kcache_t *cache, slab_ref_t *out, uint32_t wanted) {
    uint32_t taken = 0;
    for (uint32_t p = 0; p < cache->num_pages && taken < wanted; p++) {
        for (uint32_t first = 0; first < cache->objs_per_page && taken < wanted; first += 32u) {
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
        }
    }
    return taken;
}

/* Returns how many of the wanted objects it got. */
static uint32_t kcache_take(kcache_t *cache, slab_ref_t *out, uint32_t wanted) {
    hal_irq_state_t irq_state;
    spin_lock_irqsave(&g_slab_lock, &irq_state);
    uint32_t taken = kcache_take_locked(cache, out, wanted);
    bool full = cache->num_pages >= KCACHE_MAX_PAGES;
    spin_unlock_irqrestore(&g_slab_lock, irq_state);
    if (taken != 0U || full) return taken; // simple limitation

    // Not under the lock, because the page allocator takes its own locks
    phys_addr_t page = mm_alloc_page(NUMA_NODE_ANY);
    if (!page) return 0U;

    spin_lock_irqsave(&g_slab_lock, &irq_state);
    bool added = cache->num_pages < KCACHE_MAX_PAGES;
    if (added) {
        uint32_t p = cache->num_pages;
        cache->pages[p] = page;
        for (int w = 0; w < KCACHE_BITMAP_WORDS_PER_PAGE; w++) {
            cache->free_bitmap[p][w] = 0;
        }
        __atomic_store_n(&cache->num_pages, p + 1U, __ATOMIC_RELEASE);
    }
    taken = kcache_take_locked(cache, out, wanted);
    spin_unlock_irqrestore(&g_slab_lock, irq_state);

    if (!added) mm_free_page(page);
    return taken;
}

static void kcache_put(kcache_t *cache, const slab_ref_t *refs, uint32_t count) {
    hal_irq_state_t irq_state;
    spin_lock_irqsave(&g_slab_lock, &irq_state);
    for (uint32_t k = 0; k < count; k++) {
        uint32_t i = refs[k] & 0xFFU;
        if (i < cache->objs_per_page) {
            uint32_t *word = &cache->free_bitmap[refs[k] >> 8][i / 32u];
            __atomic_store_n(word, *word & ~(1U << (i % 32u)), __ATOMIC_RELAXED);
        }
    }
    spin_unlock_irqrestore(&g_slab_lock, irq_state);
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
    if (kcache_find(cache, paddr, &ref)) {
        kcache_put(cache, &ref, 1U);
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
    if (left > 1U) kcache_put(cache, &refs[1], left - 1U);
    return slab_object(cache, refs[0]);
}

static void stock_free(uint32_t size, slab_ref_t ref) {
    kcache_t *cache = &slab_caches[size];
    slab_ref_t surplus[STOCK_BATCH];
    uint32_t count = 0U;

    hal_irq_state_t irq_state = hal_irq_save_disable();
    /* Freeing twice did no harm with the shared bitmap alone. In a stock it would hand out
     * the object twice. */
    uint32_t allocated = __atomic_load_n(&cache->free_bitmap[ref >> 8][(ref & 0xFFU) / 32u],
                                         __ATOMIC_RELAXED);
    if ((allocated & (1U << (ref % 32u))) != 0U && mark_stocked(size, ref)) {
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
    if (count != 0U) kcache_put(cache, surplus, count);
}

void* kmalloc(size_t size) {
    if (!slab_initialized) init_slab();

    if (size > 2048) {
        // Fallback to page allocation
        int order = 0;
        size_t s = PAGE_SIZE;
        while (s < size) {
            order++;
            s *= 2;
        }
        phys_addr_t p = mm_alloc_pages_order(order, NUMA_NODE_ANY, PAGE_FLAG_KERNEL);
        if (!p) return NULL;
        void *vptr = physmap_phys_to_virt(p);
        return vptr ? vptr : (void *)(uintptr_t)p;
    }

    for (int i = 0; i < NUM_SLAB_SIZES; i++) {
        if (size <= slab_sizes[i]) {
            return (uint32_t)i < STOCK_SIZES ? stock_alloc((uint32_t)i) : kcache_alloc(&slab_caches[i]);
        }
    }
    return NULL;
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

    for (uint32_t i = 0; i < NUM_SLAB_SIZES; i++) {
        slab_ref_t ref;
        if (kcache_find(&slab_caches[i], paddr, &ref)) {
            if (i < STOCK_SIZES) {
                stock_free(i, ref);
            } else {
                kcache_put(&slab_caches[i], &ref, 1U);
            }
            return;
        }
    }

    // Otherwise it's a direct page allocation
    page_t *page = phys_to_page(paddr);
    if (page) {
        bh_refcount_init(&page->ref_count, 1); // Prepare for mm_free_page
        mm_free_page(paddr);
    }
}

// Virtual Allocator (kvmalloc/kvfree)

typedef struct kvmalloc_node {
    virt_addr_t start;
    uint32_t pages;
    struct kvmalloc_node* next;
} kvmalloc_node_t;

static virt_addr_t next_kvmalloc_vaddr = 0xC0000000;
static kvmalloc_node_t* kvmalloc_head = NULL;

void* kvmalloc(size_t size) {
    if (size == 0) return NULL;
    uint32_t num_pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    virt_addr_t start_vaddr = next_kvmalloc_vaddr;

    for (uint32_t i = 0; i < num_pages; i++) {
        phys_addr_t phys = mm_alloc_pages_order(0, NUMA_NODE_ANY, PAGE_FLAG_KERNEL);
        if (!phys) {
            return NULL;
        }
        mm_vmm_map_page(mm_create_address_space(), start_vaddr + (i * PAGE_SIZE), phys, PAGE_FLAG_KERNEL);
    }

    kvmalloc_node_t* node = (kvmalloc_node_t*)kmalloc(sizeof(kvmalloc_node_t));
    if (node) {
        node->start = start_vaddr;
        node->pages = num_pages;
        node->next = kvmalloc_head;
        kvmalloc_head = node;
    }

    next_kvmalloc_vaddr += (num_pages * PAGE_SIZE);
    return (void*)(uintptr_t)start_vaddr;
}

void kvfree(void* ptr) {
    if (!ptr) return;
    virt_addr_t vaddr = (virt_addr_t)(uintptr_t)ptr;

    kvmalloc_node_t** curr = &kvmalloc_head;
    while (*curr) {
        if ((*curr)->start == vaddr) {
            kvmalloc_node_t* to_free = *curr;
            for (uint32_t p = 0; p < to_free->pages; p++) {
                mm_vmm_unmap_page(mm_create_address_space(), vaddr + (p * PAGE_SIZE));
            }
            *curr = to_free->next;
            kfree(to_free);
            return;
        }
        curr = &(*curr)->next;
    }
}
