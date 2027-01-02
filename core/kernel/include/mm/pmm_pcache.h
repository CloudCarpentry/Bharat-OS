#ifndef BHARAT_PMM_PCACHE_H
#define BHARAT_PMM_PCACHE_H

#include <stdint.h>
#include <stddef.h>
#include "mm.h"
#include "spinlock.h"
#include "atomic.h"
#include "kernel/status.h"
#include "bharat/cpu_limits.h"

// Scoped to order-0 only for Phase 1
#define PMM_PCACHE_ORDER 0
#if defined(BHARAT_COMPACT_RT_PROFILE)
#define PMM_PCACHE_HIGH 8U
#define PMM_REFILL_BATCH 4U
#define PMM_REMOTE_BATCH 2U
#define PMM_INBOX_SIZE 8U
#define PMM_PCACHE_NUMA_NODES 1U
#else
#define PMM_PCACHE_HIGH 128U
#define PMM_REFILL_BATCH 32U
#define PMM_REMOTE_BATCH 8U // An allocation takes back at most this many
#define PMM_INBOX_SIZE 256U // Max remote frees pending per core
#define PMM_PCACHE_NUMA_NODES 4U
#endif

// Remote Free Inbox (MPSC bounded queue)
typedef struct {
    phys_addr_t pages[PMM_INBOX_SIZE];
    uint32_t head;
    uint32_t tail;
    spinlock_t lock; // Simple spinlock for producers (MPSC)

    // Stats
    uint32_t enqueue_count;
    uint32_t enqueue_failures;
    uint32_t drain_batches;
    uint32_t drain_pages;
} pmm_remote_inbox_t;

// Per-core, per-NUMA-node order-0 magazine
typedef struct {
    phys_addr_t pages[PMM_PCACHE_HIGH];
    uint32_t count;

    // Stats
    uint32_t alloc_hits;
    uint32_t alloc_misses;
    uint32_t refill_count;
    uint32_t refill_pages;
    uint32_t local_frees;
    uint32_t drain_to_zone_count;
    uint32_t direct_zone_allocs;
    uint32_t direct_zone_frees;
} pmm_pcache_t;

// Per-core top-level structure
typedef struct {
    bool active;
    pmm_pcache_t node_caches[PMM_PCACHE_NUMA_NODES];
    pmm_remote_inbox_t inbox;
} pmm_core_state_t;



extern pmm_core_state_t g_pmm_cores[BHARAT_MAX_CPUS];

/* Whether the CPU allocates and takes its freed pages back. Only the CPU itself says so, and all
 * may ask. The inbox of every CPU is ready before, so nothing else has to be visible with it. */
static inline bool pmm_core_is_active(uint32_t core_id) {
    return __atomic_load_n(&g_pmm_cores[core_id].active, __ATOMIC_RELAXED);
}
static inline void pmm_core_set_active(uint32_t core_id, bool active) {
    __atomic_store_n(&g_pmm_cores[core_id].active, active, __ATOMIC_RELAXED);
}

void pmm_pcache_init_all(void);
void pmm_core_local_init(uint32_t core_id);
/* Takes back pages that other cores freed, at most PMM_REMOTE_BATCH, and returns how many. */
uint32_t pmm_drain_remote_frees(uint32_t core_id);
uint32_t pmm_pcache_take_remote_frees(uint32_t core_id, phys_addr_t pages[PMM_REMOTE_BATCH]);

/**
 * @brief Enqueue a page for remote free to its owner core.
 * @param core_id The ID of the owner core.
 * @param page_addr The physical address of the page.
 * @return K_OK on success, error code otherwise.
 */
kstatus_t pmm_pcache_remote_free_enqueue(uint32_t core_id, phys_addr_t page_addr);

/**
 * @brief Check if a core ID is valid for PMM operations.
 */
bool pmm_core_id_valid(uint32_t core_id);

/**
 * @brief Check if a NUMA node ID is valid.
 */
bool pmm_numa_node_valid(uint32_t node_id);

/**
 * @brief Check if a page can enter the per-core cache.
 * Pinned pages or pages with multiple references cannot.
 */
struct page;
bool pmm_page_can_enter_pcache(struct page *page);

/**
 * @brief Check if a page is owned by a specific core.
 */
bool pmm_page_owned_by_core(struct page *page, uint32_t core_id);

/**
 * @brief Check if a remote inbox has space for more pages.
 */
bool pmm_remote_inbox_has_space(uint32_t core_id);

#endif // BHARAT_PMM_PCACHE_H
