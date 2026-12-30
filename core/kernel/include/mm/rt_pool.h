#ifndef BHARAT_RT_POOL_H
#define BHARAT_RT_POOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bharat_config.h"
#include "kernel/status.h"
#include "mm.h"

struct bh_process;

/*
 * Objects that kmalloc() keeps for real-time and system threads (BHARAT_KMEM_ALLOCATOR=RT_POOL).
 *
 * Each CPU reserves them when it starts, as many as BHARAT_KMEM_RT_OBJECTS says for it, and only
 * its own threads above background priority get them. These threads then depend neither on the page
 * allocator nor on what other threads have left of the shared caches. Any CPU may free an object,
 * and it goes back to where it came from.
 * If a pool is empty, kmalloc() goes on as usual, and the pool counts that.
 *
 * BHARAT_KMEM_ALLOCATOR=RT_POOL_STRICT is for products in which a real-time thread must never
 * depend on shared memory. There, kmalloc() gives such a thread a reserved object or NULL, also
 * for a size of more than a page, and nobody else gets reserved objects. Real-time means the
 * thread's own priority: above background and below system.
 *
 * Work that sets something up, such as the start of a thread or a table that the CPU keeps for
 * good, says so with rt_pool_setup_begin() and uses the shared memory.
 *
 * All such threads of a CPU share its objects, unless a program was admitted: rt_pool_admit()
 * gives it a part of its own, which nobody else can use up. It then gets nothing of the others.
 */
#define RT_POOL_SIZES 8U /* 32, 64, ... 4096 bytes */

typedef struct {
    uint32_t objects;    /* how many the CPU reserved */
    uint32_t free;       /* how many of them are free now */
    uint32_t common;     /* and how many of these are promised to no program */
    uint32_t fewest;     /* and how many were in the worst moment */
    uint32_t went_empty; /* how often a thread found none, other than those of admitted programs */
} rt_pool_state_t;

#if defined(BHARAT_KMEM_ALLOCATOR_RT_POOL)
/* On the CPU itself, once, before it runs threads. The kernel stops if there is no memory. */
void rt_pool_reserve(void);
/* True: *out is the answer to the request, and in the strict mode it may be NULL. False: the
 * shared caches are to serve it. */
bool rt_pool_serve(size_t size, void **out);
/* False if the address is not in a pool. *ok says whether a used object started there. */
bool rt_pool_free(phys_addr_t paddr, bool *ok);
/* index: 0 for 32 bytes, 1 for 64 and so on */
rt_pool_state_t rt_pool_state(uint32_t cpu, uint32_t index);
/* Strict mode: how many requests of real-time threads failed on the CPU */
uint32_t rt_pool_refused(uint32_t cpu);
/* Forgets the fewest free objects and the failures so far, for example those of a self-test */
void rt_pool_restart_counts(uint32_t cpu);
/* What the calling thread allocates in between is not real-time work. May be nested, and the
 * thread may change the CPU. */
void rt_pool_setup_begin(void);
void rt_pool_setup_end(void);
/* Takes objects of the CPU from what the launcher may give, all or none, and promises them to the
 * program until rt_pool_end_program(). The first program may give what is promised to nobody, and
 * every other one only of its own part. Once for each program and CPU.
 * K_ERR_NO_RESOURCES: not so many are free, or RT_POOL_PROGRAMS have a part on the CPU already. */
#define RT_POOL_PROGRAMS 7U
kstatus_t rt_pool_admit(const struct bh_process *launcher, struct bh_process *program, uint32_t cpu,
                        const uint16_t objects[RT_POOL_SIZES]);
/* When it has no threads any more. Objects that somebody still uses follow when they are freed. */
void rt_pool_end_program(struct bh_process *program);
#else
static inline void rt_pool_reserve(void) {}
static inline bool rt_pool_serve(size_t size, void **out) { (void)size; (void)out; return false; }
static inline bool rt_pool_free(phys_addr_t paddr, bool *ok) { (void)paddr; (void)ok; return false; }
static inline void rt_pool_setup_begin(void) {}
static inline void rt_pool_setup_end(void) {}
static inline kstatus_t rt_pool_admit(const struct bh_process *launcher, struct bh_process *program,
                                      uint32_t cpu, const uint16_t objects[RT_POOL_SIZES]) {
    (void)launcher; (void)program; (void)cpu; (void)objects;
    return K_ERR_UNSUPPORTED;
}
static inline void rt_pool_end_program(struct bh_process *program) { (void)program; }
#endif

#if defined(BHARAT_KMEM_ALLOCATOR_RT_POOL) && defined(BHARAT_KMEM_RT_REPORT)
/* Prints a line for each CPU, and for each program with a part of its own, if the numbers have
 * changed since the last call. One caller only. */
void rt_pool_report(void);
#else
static inline void rt_pool_report(void) {}
#endif

#endif /* BHARAT_RT_POOL_H */
