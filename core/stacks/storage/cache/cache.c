#include "bharat/stacks/storage/cache/cache.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CACHE_DEFAULT_CAPACITY 32U
#define CACHE_MAX_CAPACITY 4096U
#define CACHE_MAX_BLOCK_SIZE 4096U

#if defined(__STDC_HOSTED__) && __STDC_HOSTED__
#include <stdlib.h>
static void *cache_alloc(size_t size) { return malloc(size); }
static void cache_free(void *ptr) { free(ptr); }
#else
extern void *kmalloc(size_t size);
extern void kfree(void *ptr);
static void *cache_alloc(size_t size) { return kmalloc(size); }
static void cache_free(void *ptr) { kfree(ptr); }
#endif

typedef struct {
    cache_block_t block;
    void *owned_buffer;
    uint32_t block_size;
    uint8_t in_use;
    uint8_t pin_count;
    uint8_t writeback_done;
    uint8_t reserved;
} cache_entry_t;

static cache_entry_t *g_cache = NULL;
static uint32_t g_cache_capacity = 0U;
static uint32_t g_clock_hand = 0U;
static storage_cache_policy_t g_cache_policy = STORAGE_CACHE_WRITEBACK;
static cache_stats_t g_stats;

static void cache_zero_memory(void *ptr, size_t length) {
    uint8_t *bytes = (uint8_t *)ptr;
    for (size_t i = 0U; i < length; ++i) {
        bytes[i] = 0U;
    }
}

static bool cache_entry_has_valid_buffer(const cache_entry_t *entry) {
    return entry && entry->in_use &&
           (entry->block.flags & CACHE_BLOCK_VALID) != 0U &&
           entry->block.buffer != NULL &&
           entry->block_size > 0U;
}

static bool cache_device_geometry(uint32_t device_id, uint32_t *block_size, uint64_t *total_blocks) {
    block_device_info_t info;
    if (block_get_info(device_id, &info) != 0) {
        return false;
    }
    if (info.block_size == 0U || info.block_size > CACHE_MAX_BLOCK_SIZE || info.total_blocks == 0U) {
        return false;
    }
    if (block_size) {
        *block_size = info.block_size;
    }
    if (total_blocks) {
        *total_blocks = info.total_blocks;
    }
    return true;
}

static cache_entry_t* cache_find(uint32_t device_id, uint64_t lba) {
    for (uint32_t i = 0U; i < g_cache_capacity; ++i) {
        if (g_cache[i].in_use &&
            g_cache[i].block.device_id == device_id &&
            g_cache[i].block.lba == lba) {
            return &g_cache[i];
        }
    }
    return NULL;
}

static cache_entry_t* cache_find_by_block(cache_block_t *block) {
    if (!block || !g_cache) {
        return NULL;
    }
    for (uint32_t i = 0U; i < g_cache_capacity; ++i) {
        if (g_cache[i].in_use && &g_cache[i].block == block) {
            return &g_cache[i];
        }
    }
    return NULL;
}

static void cache_clear_entry(cache_entry_t *entry) {
    if (entry->owned_buffer) {
        cache_free(entry->owned_buffer);
    }
    entry->owned_buffer = NULL;
    entry->block.device_id = 0U;
    entry->block.lba = 0U;
    entry->block.flags = 0U;
    entry->block.buffer = NULL;
    entry->block_size = 0U;
    entry->in_use = 0U;
    entry->pin_count = 0U;
    entry->writeback_done = 0U;
    entry->reserved = 0U;
}

static int cache_write_entry(cache_entry_t *entry) {
    if (!cache_entry_has_valid_buffer(entry) ||
        (entry->block.flags & CACHE_BLOCK_DIRTY) == 0U) {
        g_stats.writeback_errors++;
        return -1;
    }
    if (entry->writeback_done != 0U) {
        return 0;
    }

    uint32_t block_size = 0U;
    uint64_t total_blocks = 0U;
    if (!cache_device_geometry(entry->block.device_id, &block_size, &total_blocks) ||
        block_size != entry->block_size ||
        entry->block.lba >= total_blocks) {
        g_stats.writeback_errors++;
        return -1;
    }

    block_request_t req = {
        .type = BLOCK_REQ_WRITE,
        .lba = entry->block.lba,
        .num_blocks = 1U,
        .buffer = entry->block.buffer,
        .status = -1,
    };
    g_stats.writeback_attempts++;
    int rc = block_queue_request(entry->block.device_id, &req);
    if (rc != 0 || req.status != 0) {
        g_stats.writeback_errors++;
        return -1;
    }

    /* Write completion, not acceptance alone. Durable state still waits for flush. */
    entry->writeback_done = 1U;
    g_stats.writebacks++;
    return 0;
}

static int cache_flush_device(uint32_t device_id) {
    block_request_t req = {
        .type = BLOCK_REQ_FLUSH,
        .lba = 0U,
        .num_blocks = 0U,
        .buffer = NULL,
        .status = -1,
    };
    g_stats.flush_attempts++;
    int rc = block_queue_request(device_id, &req);
    if (rc != 0 || req.status != 0) {
        g_stats.flush_errors++;
        return -1;
    }
    g_stats.flush_completions++;
    return 0;
}

static cache_entry_t* cache_acquire_slot(void) {
    for (uint32_t probe = 0U; probe < g_cache_capacity; ++probe) {
        uint32_t idx = g_clock_hand + probe;
        if (idx >= g_cache_capacity) {
            idx %= g_cache_capacity;
        }
        cache_entry_t *entry = &g_cache[idx];

        if (!entry->in_use) {
            g_clock_hand = idx + 1U;
            if (g_clock_hand >= g_cache_capacity) {
                g_clock_hand = 0U;
            }
            return entry;
        }
        if (entry->pin_count != 0U) {
            continue;
        }

        if ((entry->block.flags & CACHE_BLOCK_DIRTY) != 0U) {
            if (!cache_entry_has_valid_buffer(entry) || cache_write_entry(entry) != 0) {
                g_stats.eviction_failures++;
                continue;
            }
            if (cache_flush_device(entry->block.device_id) != 0) {
                entry->writeback_done = 0U;
                g_stats.eviction_failures++;
                continue;
            }
            entry->block.flags &= ~CACHE_BLOCK_DIRTY;
            entry->writeback_done = 0U;
            g_stats.dirty_evictions++;
        }

        cache_clear_entry(entry);
        g_stats.evictions++;
        g_clock_hand = idx + 1U;
        if (g_clock_hand >= g_cache_capacity) {
            g_clock_hand = 0U;
        }
        return entry;
    }
    return NULL;
}

int cache_init(void) {
    storage_profile_config_t cfg;
    if (storage_profile_resolve(STORAGE_APP_PROFILE_EDGE,
                                8ULL * 1024ULL * 1024ULL * 1024ULL,
                                STORAGE_HW_ARCH_UNKNOWN,
                                &cfg) != 0) {
        return -1;
    }
    return cache_init_with_profile(&cfg);
}

int cache_init_with_profile(const storage_profile_config_t* cfg) {
    if (!cfg) {
        return -1;
    }
    if (cfg->cache_policy != STORAGE_CACHE_WRITETHROUGH &&
        cfg->cache_policy != STORAGE_CACHE_WRITEBACK &&
        cfg->cache_policy != STORAGE_CACHE_NUMA_WRITEBACK) {
        return -1;
    }

    /* Fail closed while dirty or pinned entries are still live. */
    if (g_cache) {
        for (uint32_t i = 0U; i < g_cache_capacity; ++i) {
            if (!g_cache[i].in_use) {
                continue;
            }
            if (g_cache[i].pin_count != 0U ||
                (g_cache[i].block.flags & CACHE_BLOCK_DIRTY) != 0U) {
                g_stats.invalid_references++;
                return -1;
            }
        }
    }

    uint32_t requested = cfg->cache_block_budget;
    if (requested == 0U) {
        requested = CACHE_DEFAULT_CAPACITY;
    }
    if (requested > CACHE_MAX_CAPACITY) {
        requested = CACHE_MAX_CAPACITY;
    }

    size_t bytes = (size_t)requested * sizeof(cache_entry_t);
    cache_entry_t *new_cache = (cache_entry_t *)cache_alloc(bytes);
    if (!new_cache) {
        return -1;
    }
    cache_zero_memory(new_cache, bytes);

    if (g_cache) {
        for (uint32_t i = 0U; i < g_cache_capacity; ++i) {
            if (g_cache[i].in_use) {
                cache_clear_entry(&g_cache[i]);
            }
        }
        cache_free(g_cache);
    }

    g_cache = new_cache;
    g_cache_capacity = requested;
    g_clock_hand = 0U;
    g_cache_policy = cfg->cache_policy;
    cache_zero_memory(&g_stats, sizeof(g_stats));
    g_stats.capacity = requested;
    return 0;
}

int cache_deinit(void) {
    if (g_cache) {
        for (uint32_t i = 0U; i < g_cache_capacity; ++i) {
            if (!g_cache[i].in_use) {
                continue;
            }
            if (g_cache[i].pin_count != 0U ||
                (g_cache[i].block.flags & CACHE_BLOCK_DIRTY) != 0U) {
                g_stats.invalid_references++;
                return -1;
            }
        }
        for (uint32_t i = 0U; i < g_cache_capacity; ++i) {
            if (g_cache[i].in_use) {
                cache_clear_entry(&g_cache[i]);
            }
        }
        cache_free(g_cache);
    }
    g_cache = NULL;
    g_cache_capacity = 0U;
    g_clock_hand = 0U;
    g_cache_policy = STORAGE_CACHE_WRITEBACK;
    cache_zero_memory(&g_stats, sizeof(g_stats));
    return 0;
}

int cache_get_block(uint32_t device_id, uint64_t lba, cache_block_t** out_block) {
    if (!out_block) {
        return -1;
    }
    *out_block = NULL;

    if (!g_cache || g_cache_capacity == 0U) {
        g_stats.invalid_references++;
        return -1;
    }

    uint32_t block_size = 0U;
    uint64_t total_blocks = 0U;
    if (!cache_device_geometry(device_id, &block_size, &total_blocks) ||
        lba >= total_blocks) {
        g_stats.invalid_references++;
        return -1;
    }

    cache_entry_t *hit = cache_find(device_id, lba);
    if (hit) {
        if (!cache_entry_has_valid_buffer(hit)) {
            g_stats.invalid_references++;
            return -1;
        }
        if (hit->pin_count >= CACHE_PIN_MAX) {
            g_stats.pin_saturations++;
            return -1;
        }
        hit->pin_count++;
        g_stats.hits++;
        *out_block = &hit->block;
        return 0;
    }

    g_stats.misses++;

    /* Acquire the slot first so pinned or un-writebackable dirty victims fail
     * closed before any read allocation or replacement occurs. */
    cache_entry_t *slot = cache_acquire_slot();
    if (!slot) {
        g_stats.eviction_failures++;
        return -1;
    }

    void *buffer = cache_alloc((size_t)block_size);
    if (!buffer) {
        return -1;
    }
    cache_zero_memory(buffer, (size_t)block_size);

    block_request_t req = {
        .type = BLOCK_REQ_READ,
        .lba = lba,
        .num_blocks = 1U,
        .buffer = buffer,
        .status = -1,
    };
    int rc = block_queue_request(device_id, &req);
    if (rc != 0 || req.status != 0) {
        g_stats.read_errors++;
        cache_free(buffer);
        return -1;
    }

    slot->block.device_id = device_id;
    slot->block.lba = lba;
    slot->block.flags = CACHE_BLOCK_VALID;
    slot->block.buffer = buffer;
    slot->owned_buffer = buffer;
    slot->block_size = block_size;
    slot->in_use = 1U;
    slot->pin_count = 1U;
    slot->writeback_done = 0U;
    slot->reserved = 0U;

    *out_block = &slot->block;
    return 0;
}

int cache_put_block(cache_block_t* block) {
    cache_entry_t *entry = cache_find_by_block(block);
    if (!entry) {
        g_stats.invalid_references++;
        return -1;
    }
    if (entry->pin_count == 0U) {
        g_stats.duplicate_unpins++;
        return -1;
    }

    if (g_cache_policy == STORAGE_CACHE_WRITETHROUGH &&
        (entry->block.flags & CACHE_BLOCK_DIRTY) != 0U) {
        if (!cache_entry_has_valid_buffer(entry) || cache_write_entry(entry) != 0) {
            return -1;
        }
        if (cache_flush_device(entry->block.device_id) != 0) {
            entry->writeback_done = 0U;
            return -1;
        }
        entry->block.flags &= ~CACHE_BLOCK_DIRTY;
        entry->writeback_done = 0U;
    }

    entry->pin_count--;
    return 0;
}

int cache_mark_dirty(cache_block_t* block) {
    cache_entry_t *entry = cache_find_by_block(block);
    if (!entry || !cache_entry_has_valid_buffer(entry)) {
        g_stats.invalid_references++;
        return -1;
    }

    if ((entry->block.flags & CACHE_BLOCK_DIRTY) == 0U) {
        entry->block.flags |= CACHE_BLOCK_DIRTY;
        g_stats.dirty_blocks++;
    }

    if (g_cache_policy == STORAGE_CACHE_WRITETHROUGH) {
        if (cache_write_entry(entry) != 0) {
            return -1;
        }
        if (cache_flush_device(entry->block.device_id) != 0) {
            entry->writeback_done = 0U;
            return -1;
        }
        entry->block.flags &= ~CACHE_BLOCK_DIRTY;
        entry->writeback_done = 0U;
    }

    return 0;
}

int cache_sync(uint32_t device_id) {
    if (!g_cache || g_cache_capacity == 0U) {
        g_stats.flush_errors++;
        return -1;
    }

    uint32_t block_size = 0U;
    uint64_t total_blocks = 0U;
    if (!cache_device_geometry(device_id, &block_size, &total_blocks)) {
        g_stats.flush_errors++;
        return -1;
    }

    for (uint32_t i = 0U; i < g_cache_capacity; ++i) {
        if (g_cache[i].in_use &&
            g_cache[i].block.device_id == device_id &&
            (g_cache[i].block.flags & CACHE_BLOCK_DIRTY) != 0U) {
            g_cache[i].writeback_done = 0U;
        }
    }

    int errors = 0;
    for (uint32_t i = 0U; i < g_cache_capacity; ++i) {
        cache_entry_t *entry = &g_cache[i];
        if (!entry->in_use || entry->block.device_id != device_id) {
            continue;
        }
        if ((entry->block.flags & CACHE_BLOCK_DIRTY) == 0U) {
            continue;
        }
        if (!cache_entry_has_valid_buffer(entry)) {
            g_stats.writeback_errors++;
            errors = 1;
            continue;
        }
        if (entry->block_size != block_size || entry->block.lba >= total_blocks) {
            g_stats.writeback_errors++;
            errors = 1;
            continue;
        }
        if (cache_write_entry(entry) != 0) {
            errors = 1;
        }
    }

    if (cache_flush_device(device_id) != 0) {
        for (uint32_t i = 0U; i < g_cache_capacity; ++i) {
            if (g_cache[i].in_use && g_cache[i].block.device_id == device_id) {
                g_cache[i].writeback_done = 0U;
            }
        }
        return -1;
    }

    for (uint32_t i = 0U; i < g_cache_capacity; ++i) {
        cache_entry_t *entry = &g_cache[i];
        if (!entry->in_use || entry->block.device_id != device_id) {
            continue;
        }
        if ((entry->block.flags & CACHE_BLOCK_DIRTY) != 0U && entry->writeback_done != 0U) {
            entry->block.flags &= ~CACHE_BLOCK_DIRTY;
        }
        entry->writeback_done = 0U;
    }

    return errors ? -1 : 0;
}

void cache_get_stats(cache_stats_t* out_stats) {
    if (!out_stats) {
        return;
    }
    *out_stats = g_stats;
    out_stats->capacity = g_cache_capacity;
    out_stats->entries_in_use = 0U;
    out_stats->entries_dirty = 0U;
    out_stats->entries_pinned = 0U;
    if (g_cache) {
        for (uint32_t i = 0U; i < g_cache_capacity; ++i) {
            if (!g_cache[i].in_use) {
                continue;
            }
            out_stats->entries_in_use++;
            if ((g_cache[i].block.flags & CACHE_BLOCK_DIRTY) != 0U) {
                out_stats->entries_dirty++;
            }
            if (g_cache[i].pin_count != 0U) {
                out_stats->entries_pinned++;
            }
        }
    }
}

void cache_reset_stats(void) {
    uint32_t capacity = g_cache_capacity;
    cache_zero_memory(&g_stats, sizeof(g_stats));
    g_stats.capacity = capacity;
}
