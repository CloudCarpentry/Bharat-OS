#pragma once

#include <stddef.h>

#include "bharat/stacks/storage/block.h"
#include "bharat/stacks/storage/profile.h"

// Buffer/Cache Abstraction
#define CACHE_BLOCK_VALID 0x1U
#define CACHE_BLOCK_DIRTY 0x2U

// Maximum number of concurrent pins on one cache entry.
#define CACHE_PIN_MAX 255U

typedef struct {
    uint32_t device_id;
    uint64_t lba;
    uint32_t flags; // DIRTY, VALID, etc.
    void* buffer;   // Cache-owned block buffer (allocated on population)
} cache_block_t;

typedef struct {
    uint32_t capacity;
    uint32_t entries_in_use;
    uint32_t entries_dirty;
    uint32_t entries_pinned;

    uint64_t hits;
    uint64_t misses;
    uint64_t dirty_blocks;
    uint64_t read_errors;
    uint64_t evictions;
    uint64_t dirty_evictions;
    uint64_t eviction_failures;
    uint64_t writeback_attempts;
    uint64_t writebacks;
    uint64_t writeback_errors;
    uint64_t flush_attempts;
    uint64_t flush_completions;
    uint64_t flush_errors;
    uint64_t pin_saturations;
    uint64_t duplicate_unpins;
    uint64_t invalid_references;
} cache_stats_t;

int cache_init(void);
int cache_init_with_profile(const storage_profile_config_t* cfg);
int cache_deinit(void);
int cache_get_block(uint32_t device_id, uint64_t lba, cache_block_t** out_block);
int cache_put_block(cache_block_t* block);
int cache_mark_dirty(cache_block_t* block);
int cache_sync(uint32_t device_id);
void cache_get_stats(cache_stats_t* out_stats);
void cache_reset_stats(void);
