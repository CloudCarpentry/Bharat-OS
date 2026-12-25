/** @file slub.c \brief SLUB memory allocator implementation. */

#include "../../include/slab.h"
#include "../../include/mm.h"
#include "../../include/numa.h"
#include "../../include/mm/physmap.h"
#include "spinlock.h"
#include <stdbool.h>
#include <stddef.h>
#include "lib/base/string.h"

// Basic SLUB implementation
// SLUB tracks objects directly within pages without extra queue overhead.

#define NUM_SLUB_SIZES 7

static size_t slub_sizes[NUM_SLUB_SIZES] = { 32, 64, 128, 256, 512, 1024, 2048 };
static kcache_t slub_caches[NUM_SLUB_SIZES];
static int slub_initialized = 0;
/* Caches are shared by all CPUs. */
static spinlock_t g_slub_lock;

static void init_slub() {
    if (slub_initialized) return;
    for (int i = 0; i < NUM_SLUB_SIZES; i++) {
        slub_caches[i].name = "kmalloc_slub";
        slub_caches[i].object_size = slub_sizes[i];
        slub_caches[i].num_pages = 0;
        slub_caches[i].objs_per_page = PAGE_SIZE / slub_caches[i].object_size;
        slub_caches[i].bitmap_words_per_page = (slub_caches[i].objs_per_page + 31u) / 32u;
        for (int j = 0; j < KCACHE_MAX_PAGES; j++) {
            for (int w = 0; w < KCACHE_BITMAP_WORDS_PER_PAGE; w++) {
                slub_caches[i].free_bitmap[j][w] = 0;
            }
        }
    }
    slub_initialized = 1;
}

kcache_t* kcache_create(const char* name, size_t size) {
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

/* Caller holds the allocator lock. */
static void* kcache_take_locked(kcache_t* cache) {
    for (uint32_t p = 0; p < cache->num_pages; p++) {
        for (uint32_t i = 0; i < cache->objs_per_page; i++) {
            uint32_t word = i / 32u;
            uint32_t bit = i % 32u;
            if ((cache->free_bitmap[p][word] & (1U << bit)) == 0) {
                cache->free_bitmap[p][word] |= (1U << bit);
                phys_addr_t paddr = cache->pages[p] + (i * cache->object_size);
                void *vptr = physmap_phys_to_virt(paddr);
                return vptr ? vptr : (void *)(uintptr_t)paddr;
            }
        }
    }
    return NULL;
}

/* Caller holds the allocator lock. Returns false if obj is not from this cache. */
static bool kcache_put_locked(kcache_t* cache, phys_addr_t paddr) {
    for (uint32_t p = 0; p < cache->num_pages; p++) {
        if (paddr >= cache->pages[p] && paddr < cache->pages[p] + PAGE_SIZE) {
            uint32_t i = (paddr - cache->pages[p]) / cache->object_size;
            if (i < cache->objs_per_page) {
                cache->free_bitmap[p][i / 32u] &= ~(1U << (i % 32u));
            }
            return true;
        }
    }
    return false;
}

void* kcache_alloc(kcache_t* cache) {
    if (!cache || cache->object_size == 0) return NULL;

    hal_irq_state_t irq_state;
    spin_lock_irqsave(&g_slub_lock, &irq_state);
    void *obj = kcache_take_locked(cache);
    bool full = cache->num_pages >= KCACHE_MAX_PAGES;
    spin_unlock_irqrestore(&g_slub_lock, irq_state);
    if (obj || full) return obj; // simple limitation

    // Not under the lock, because the page allocator takes its own locks
    phys_addr_t page = mm_alloc_page(NUMA_NODE_ANY);
    if (!page) return NULL;

    spin_lock_irqsave(&g_slub_lock, &irq_state);
    bool added = cache->num_pages < KCACHE_MAX_PAGES;
    if (added) {
        uint32_t p = cache->num_pages++;
        cache->pages[p] = page;
        for (int w = 0; w < KCACHE_BITMAP_WORDS_PER_PAGE; w++) {
            cache->free_bitmap[p][w] = 0;
        }
    }
    obj = kcache_take_locked(cache);
    spin_unlock_irqrestore(&g_slub_lock, irq_state);

    if (!added) mm_free_page(page);
    return obj;
}

void kcache_free(kcache_t* cache, void* obj) {
    if (!cache || !obj) return;
    phys_addr_t paddr = physmap_virt_to_phys(obj);
    if (!paddr) paddr = (phys_addr_t)(uintptr_t)obj;

    hal_irq_state_t irq_state;
    spin_lock_irqsave(&g_slub_lock, &irq_state);
    (void)kcache_put_locked(cache, paddr);
    spin_unlock_irqrestore(&g_slub_lock, irq_state);
}

void* kmalloc(size_t size) {
    if (!slub_initialized) init_slub();

    if (size > 2048) {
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

    for (int i = 0; i < NUM_SLUB_SIZES; i++) {
        if (size <= slub_sizes[i]) {
            return kcache_alloc(&slub_caches[i]);
        }
    }
    return NULL;
}

void* kzalloc(size_t size) {
    void* ptr = kmalloc(size);
    if (ptr) {
        memset(ptr, 0, size);
    }
    return ptr;
}

void kfree(void* ptr) {
    if (!ptr) return;
    phys_addr_t paddr = physmap_virt_to_phys(ptr);
    if (!paddr) paddr = (phys_addr_t)(uintptr_t)ptr;

    hal_irq_state_t irq_state;
    spin_lock_irqsave(&g_slub_lock, &irq_state);
    bool found = false;
    for (int i = 0; i < NUM_SLUB_SIZES && !found; i++) {
        found = kcache_put_locked(&slub_caches[i], paddr);
    }
    spin_unlock_irqrestore(&g_slub_lock, irq_state);
    if (found) return;

    page_t *page = phys_to_page(paddr);
    if (page) {
        bh_refcount_init(&page->ref_count, 1);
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
