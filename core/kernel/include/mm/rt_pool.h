#ifndef BHARAT_RT_POOL_H
#define BHARAT_RT_POOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bharat_config.h"
#include "mm.h"

/*
 * Objects that kmalloc() keeps for real-time and system threads (BHARAT_KMEM_ALLOCATOR=RT_POOL).
 *
 * Each CPU reserves them when it starts, and only its own threads above background priority get
 * them. These threads then depend neither on the page allocator nor on what other threads have
 * left of the shared caches. Any CPU may free an object, and it goes back to where it came from.
 * If a pool is empty, kmalloc() goes on as usual, and the pool counts that.
 */
#define RT_POOL_SIZES 8U /* 32, 64, ... 4096 bytes */

typedef struct {
    uint32_t objects;    /* how many the CPU reserved */
    uint32_t free;       /* how many of them are free now */
    uint32_t fewest;     /* and how many were in the worst moment */
    uint32_t went_empty; /* how often a thread found none */
} rt_pool_state_t;

#if defined(BHARAT_KMEM_ALLOCATOR_RT_POOL)
/* On the CPU itself, once, before it runs threads. The kernel stops if there is no memory. */
void rt_pool_reserve(void);
/* NULL: the caller may not have one, there is none for this size, or the pool is empty */
void *rt_pool_alloc(size_t size);
/* False if the object is not from a pool */
bool rt_pool_free(phys_addr_t paddr);
/* index: 0 for 32 bytes, 1 for 64 and so on */
rt_pool_state_t rt_pool_state(uint32_t cpu, uint32_t index);
#else
static inline void rt_pool_reserve(void) {}
static inline void *rt_pool_alloc(size_t size) { (void)size; return NULL; }
static inline bool rt_pool_free(phys_addr_t paddr) { (void)paddr; return false; }
#endif

#endif /* BHARAT_RT_POOL_H */
