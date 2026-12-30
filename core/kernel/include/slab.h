#ifndef BHARAT_SLAB_H
#define BHARAT_SLAB_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "mm.h"
#include "spinlock.h"

#define KCACHE_MAX_PAGES             64
#define SLAB_MIN_OBJECT_SIZE         32
#define KCACHE_MAX_OBJS_PER_PAGE     (4096 / SLAB_MIN_OBJECT_SIZE) // Assumes PAGE_SIZE is 4096
#define KCACHE_BITMAP_WORDS_PER_PAGE ((KCACHE_MAX_OBJS_PER_PAGE + 31u) / 32u)
#define KCACHE_PAGE_WORDS            ((KCACHE_MAX_PAGES + 31u) / 32u)
#define KMALLOC_MAX_ORDER            12 // like the page allocator

// Kernel cache structure for custom object caching. Its page_t names the cache of each page.
typedef struct kcache {
    const char* name;
    size_t object_size;
    phys_addr_t pages[KCACHE_MAX_PAGES];
    uint32_t num_pages;
    uint32_t objs_per_page;

    // Pages with a free object (1 = yes)
    uint32_t pages_with_free[KCACHE_PAGE_WORDS];
    // Bitmap for allocated items (1 = allocated)
    uint32_t free_bitmap[KCACHE_MAX_PAGES][KCACHE_BITMAP_WORDS_PER_PAGE];
    spinlock_t lock;
    bool has_stock; // each CPU keeps some of its objects
} kcache_t;

/* Standard kernel heap allocator. Fails for a size of more than 8 MiB. In the handler of a
 * device interrupt it only hands out what the kernel has reserved or kept already. */
void* kmalloc(size_t size);
void* kzalloc(size_t size);
/* Takes only what these two returned, and only once. Everything else stops the kernel, as far as
 * it can be seen: not a second release after somebody else has got the object in between. */
void kfree(void* ptr);

// Aligned kernel memory allocator
void *kmem_aligned_alloc(size_t align, size_t size);
void kmem_aligned_free(void *ptr);

// Custom size cache allocator
kcache_t* kcache_create(const char* name, size_t size);
void* kcache_alloc(kcache_t* cache);
void kcache_free(kcache_t* cache, void* obj);

#endif
