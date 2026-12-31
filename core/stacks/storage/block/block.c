#include <bharat/stacks/storage/block.h>
#include <bharat/stacks/storage/persistent/health.h>
#include <bharat/io_config.h>
#include <lib/base/string.h>

#define MAX_REG_DRIVERS 16U
#define MAX_REG_DEVICES 32U

static const block_driver_ops_t *g_drivers[MAX_REG_DRIVERS];
static uint32_t g_driver_count = 0U;

static block_device_t *g_devices[MAX_REG_DEVICES];
static uint32_t g_device_count = 0U;

#ifndef BHARAT_STORAGE_MAX_ACTIVE_REQUESTS
#define BHARAT_STORAGE_MAX_ACTIVE_REQUESTS 256U
#endif

#define MAX_ACTIVE_REQUESTS BHARAT_STORAGE_MAX_ACTIVE_REQUESTS

/*
 * Active request tracking table.
 *
 * Concurrency model: the device registry and this request tracker are
 * single-owner structures. All entry points in this file must run in one
 * serialized execution context (one core, or under a single caller lock).
 * The fast path takes no lock and uses fixed-size storage only.
 *
 * Identity scope is (device_id, channel, request_id). The opcode and requested
 * block count are recorded so completions can be validated and short I/O can
 * be accounted with the actual transferred block count.
 */
typedef enum {
    ACTIVE_REQ_FREE = 0,
    ACTIVE_REQ_RESERVED,
    ACTIVE_REQ_ACTIVE,
    ACTIVE_REQ_CANCELLING
} active_req_state_t;

typedef struct {
    io_request_id_t id;
    io_device_id_t device_id;
    void *channel;
    io_opcode_t opcode;
    uint32_t block_count;
    active_req_state_t state;
} active_req_entry_t;

static active_req_entry_t g_active_reqs[MAX_ACTIVE_REQUESTS];

static bool active_req_is_live(active_req_state_t state) {
    return state == ACTIVE_REQ_RESERVED ||
           state == ACTIVE_REQ_ACTIVE ||
           state == ACTIVE_REQ_CANCELLING;
}

static bool request_is_valid(const io_request_t *request) {
    if (!request) return false;
    switch (request->opcode) {
        case IO_OP_READ:
        case IO_OP_WRITE:
        case IO_OP_DISCARD:
            return request->block_count > 0U;
        case IO_OP_FLUSH:
            return true;
        default:
            return false;
    }
}

static active_req_entry_t *find_active_entry(io_device_id_t device_id, void *channel, io_request_id_t id) {
    for (uint32_t i = 0U; i < MAX_ACTIVE_REQUESTS; ++i) {
        active_req_entry_t *e = &g_active_reqs[i];
        if (active_req_is_live(e->state) &&
            e->device_id == device_id &&
            e->channel == channel &&
            e->id == id) {
            return e;
        }
    }
    return NULL;
}

typedef enum {
    RESERVE_OK = 0,
    RESERVE_DUPLICATE,
    RESERVE_EXHAUSTED
} reserve_result_t;

static reserve_result_t reserve_request(io_device_id_t device_id, void *channel,
                                        const io_request_t *request,
                                        active_req_entry_t **out_entry) {
    if (out_entry) *out_entry = NULL;
    if (find_active_entry(device_id, channel, request->id) != NULL) {
        return RESERVE_DUPLICATE;
    }
    for (uint32_t i = 0U; i < MAX_ACTIVE_REQUESTS; ++i) {
        active_req_entry_t *e = &g_active_reqs[i];
        if (e->state == ACTIVE_REQ_FREE) {
            e->id = request->id;
            e->device_id = device_id;
            e->channel = channel;
            e->opcode = request->opcode;
            e->block_count = request->block_count;
            e->state = ACTIVE_REQ_RESERVED;
            if (out_entry) *out_entry = e;
            return RESERVE_OK;
        }
    }
    return RESERVE_EXHAUSTED;
}

static void commit_reserved_entry(active_req_entry_t *entry) {
    if (!entry || entry->state != ACTIVE_REQ_RESERVED) return;
    entry->state = ACTIVE_REQ_ACTIVE;
    storage_health_inc_active(entry->device_id);
}

static void release_active_entry(active_req_entry_t *entry) {
    if (!entry || !active_req_is_live(entry->state)) return;
    if (entry->state == ACTIVE_REQ_ACTIVE || entry->state == ACTIVE_REQ_CANCELLING) {
        storage_health_dec_active(entry->device_id);
    }
    entry->state = ACTIVE_REQ_FREE;
    entry->id = 0U;
    entry->device_id = 0U;
    entry->channel = NULL;
    entry->opcode = 0U;
    entry->block_count = 0U;
}

static void purge_entries(io_device_id_t device_id, bool match_channel, void *channel) {
    for (uint32_t i = 0U; i < MAX_ACTIVE_REQUESTS; ++i) {
        active_req_entry_t *e = &g_active_reqs[i];
        if (!active_req_is_live(e->state)) continue;
        if (e->device_id != device_id) continue;
        if (match_channel && e->channel != channel) continue;
        bool counted = (e->state == ACTIVE_REQ_ACTIVE || e->state == ACTIVE_REQ_CANCELLING);
        release_active_entry(e);
        if (counted) {
            storage_health_inc_cancelled(device_id);
        }
    }
}

io_status_t block_driver_register(const block_driver_ops_t *ops) {
    if (!ops) return IO_STATUS_INVALID_ARGUMENT;

    for (uint32_t i = 0; i < MAX_REG_DRIVERS; ++i) {
        if (g_drivers[i] == ops) {
            return IO_STATUS_OK; // Already registered
        }
    }

    for (uint32_t i = 0; i < MAX_REG_DRIVERS; ++i) {
        if (!g_drivers[i]) {
            g_drivers[i] = ops;
            g_driver_count++;
            return IO_STATUS_OK;
        }
    }

    return IO_STATUS_QUEUE_FULL;
}

io_status_t block_driver_unregister(const block_driver_ops_t *ops) {
    if (!ops) return IO_STATUS_INVALID_ARGUMENT;

    for (uint32_t i = 0; i < MAX_REG_DRIVERS; ++i) {
        if (g_drivers[i] == ops) {
            g_drivers[i] = NULL;
            if (g_driver_count > 0U) g_driver_count--;
            return IO_STATUS_OK;
        }
    }

    return IO_STATUS_INVALID_ARGUMENT;
}

io_status_t block_device_register(block_device_t *device) {
    if (!device) return IO_STATUS_INVALID_ARGUMENT;

    for (uint32_t i = 0; i < MAX_REG_DEVICES; ++i) {
        if (g_devices[i] && g_devices[i]->id == device->id) {
            return IO_STATUS_INVALID_ARGUMENT; // Duplicate ID
        }
    }

    for (uint32_t i = 0; i < MAX_REG_DEVICES; ++i) {
        if (!g_devices[i]) {
            g_devices[i] = device;
            g_device_count++;
            return IO_STATUS_OK;
        }
    }

    return IO_STATUS_QUEUE_FULL;
}

io_status_t block_device_unregister(io_device_id_t device_id) {
    for (uint32_t i = 0; i < MAX_REG_DEVICES; ++i) {
        if (g_devices[i] && g_devices[i]->id == device_id) {
            /* Outstanding requests cannot outlive the device entry. */
            purge_entries(device_id, false, NULL);
            g_devices[i]->state = IO_DEV_STATE_REMOVED;
            g_devices[i] = NULL;
            if (g_device_count > 0U) g_device_count--;
            storage_health_inc_removal(device_id);
            return IO_STATUS_OK;
        }
    }

    return IO_STATUS_INVALID_ARGUMENT;
}

block_device_t *block_device_get(io_device_id_t device_id) {
    for (uint32_t i = 0; i < MAX_REG_DEVICES; ++i) {
        if (g_devices[i] && g_devices[i]->id == device_id) {
            return g_devices[i];
        }
    }
    return NULL;
}

io_status_t block_device_enumerate(io_device_id_t *out_ids, uint32_t capacity, uint32_t *out_count) {
    if (!out_ids || !out_count) return IO_STATUS_INVALID_ARGUMENT;

    uint32_t count = 0U;
    for (uint32_t i = 0; i < MAX_REG_DEVICES; ++i) {
        if (g_devices[i]) {
            if (count < capacity) {
                out_ids[count] = g_devices[i]->id;
            }
            count++;
        }
    }

    *out_count = count;
    return (count <= capacity) ? IO_STATUS_OK : IO_STATUS_QUEUE_FULL;
}

io_status_t block_device_find_by_role(io_device_role_t role, io_device_id_t *out_device_id) {
    if (!out_device_id) return IO_STATUS_INVALID_ARGUMENT;

    for (uint32_t i = 0; i < MAX_REG_DEVICES; ++i) {
        if (g_devices[i] && g_devices[i]->role == role) {
            *out_device_id = g_devices[i]->id;
            return IO_STATUS_OK;
        }
    }

    return IO_STATUS_INVALID_ARGUMENT;
}

io_status_t block_channel_open(io_device_id_t device_id, const io_channel_config_t *config, void **out_channel) {
    block_device_t *dev = block_device_get(device_id);
    if (!dev) return IO_STATUS_INVALID_ARGUMENT;
    if (!dev->ops || !dev->ops->open_channel) return IO_STATUS_NOT_SUPPORTED;

    return dev->ops->open_channel(dev->driver_context, config, out_channel);
}

io_status_t block_channel_close(io_device_id_t device_id, void *channel) {
    block_device_t *dev = block_device_get(device_id);
    if (!dev) return IO_STATUS_INVALID_ARGUMENT;
    if (!dev->ops || !dev->ops->close_channel) return IO_STATUS_NOT_SUPPORTED;

    io_status_t status = dev->ops->close_channel(channel);
    if (status == IO_STATUS_OK) {
        /* The driver dropped the channel; release any tracking entries it owned. */
        purge_entries(device_id, true, channel);
    }
    return status;
}

io_status_t block_submit(io_device_id_t device_id, void *channel, const io_request_t *request) {
    block_device_t *dev = block_device_get(device_id);
    if (!dev) return IO_STATUS_INVALID_ARGUMENT;
    if (!dev->ops || !dev->ops->submit) return IO_STATUS_NOT_SUPPORTED;

    storage_health_inc_submitted(device_id);
    if (!request_is_valid(request)) {
        storage_health_inc_rejected(device_id);
        return IO_STATUS_INVALID_ARGUMENT;
    }

    active_req_entry_t *entry = NULL;
    reserve_result_t rr = reserve_request(device_id, channel, request, &entry);
    if (rr == RESERVE_DUPLICATE) {
        storage_health_inc_rejected(device_id);
        return IO_STATUS_INVALID_ARGUMENT;
    }
    if (rr == RESERVE_EXHAUSTED) {
        storage_health_inc_queue_full(device_id);
        storage_health_inc_tracking_exhausted(device_id);
        storage_health_inc_rejected(device_id);
        return IO_STATUS_QUEUE_FULL;
    }

    io_status_t status = dev->ops->submit(channel, request);
    if (status == IO_STATUS_OK) {
        commit_reserved_entry(entry);
        storage_health_inc_accepted(device_id);
    } else {
        release_active_entry(entry);
        storage_health_inc_rejected(device_id);
        if (status == IO_STATUS_QUEUE_FULL) {
            storage_health_inc_queue_full(device_id);
        } else if (status == IO_STATUS_TIMEOUT) {
            storage_health_inc_timed_out(device_id);
        } else {
            storage_health_inc_failed(device_id);
        }
    }
    return status;
}

io_status_t block_submit_batch(io_device_id_t device_id, void *channel, const io_request_t *requests, uint32_t request_count, uint32_t *accepted_count) {
    if (accepted_count) *accepted_count = 0U;

    block_device_t *dev = block_device_get(device_id);
    if (!dev) return IO_STATUS_INVALID_ARGUMENT;
    if (!dev->ops) return IO_STATUS_NOT_SUPPORTED;
    if (!requests) return IO_STATUS_INVALID_ARGUMENT;
    if (request_count == 0U) return IO_STATUS_OK;
    if (!dev->ops->submit_batch && !dev->ops->submit) return IO_STATUS_NOT_SUPPORTED;

    /* Attempted accounting covers every input entry. */
    for (uint32_t i = 0U; i < request_count; ++i) {
        storage_health_inc_submitted(device_id);
    }

    /* Prefix acceptance: reserve tracking slots for a contiguous valid prefix. */
    uint32_t prefix = 0U;
    io_status_t stop_status = IO_STATUS_OK;
    for (uint32_t i = 0U; i < request_count; ++i) {
        if (!request_is_valid(&requests[i])) {
            stop_status = IO_STATUS_INVALID_ARGUMENT;
            break;
        }
        active_req_entry_t *entry = NULL;
        reserve_result_t rr = reserve_request(device_id, channel, &requests[i], &entry);
        if (rr == RESERVE_DUPLICATE) {
            stop_status = IO_STATUS_INVALID_ARGUMENT;
            break;
        }
        if (rr == RESERVE_EXHAUSTED) {
            stop_status = IO_STATUS_QUEUE_FULL;
            storage_health_inc_queue_full(device_id);
            storage_health_inc_tracking_exhausted(device_id);
            break;
        }
        prefix++;
    }

    if (prefix == 0U) {
        for (uint32_t i = 0U; i < request_count; ++i) {
            storage_health_inc_rejected(device_id);
        }
        return stop_status;
    }

    uint32_t effective_accepted = 0U;
    io_status_t status = IO_STATUS_OK;

    if (dev->ops->submit_batch) {
        uint32_t driver_accepted = 0U;
        io_status_t drv_status = dev->ops->submit_batch(channel, requests, prefix, &driver_accepted);
        if (driver_accepted > prefix) {
            /* Impossible driver report: clamp so no tracking entry is touched OOB. */
            driver_accepted = prefix;
            storage_health_inc_invalid_completion(device_id);
            storage_health_inc_failed(device_id);
            status = IO_STATUS_IO_ERROR;
        } else {
            status = drv_status;
        }
        if (drv_status == IO_STATUS_OK && driver_accepted == 0U) {
            /* Prefix submission reported success without accepting anything. */
            storage_health_inc_failed(device_id);
            status = IO_STATUS_IO_ERROR;
        } else if (drv_status != IO_STATUS_OK) {
            if (drv_status == IO_STATUS_QUEUE_FULL) {
                storage_health_inc_queue_full(device_id);
            } else if (drv_status == IO_STATUS_TIMEOUT) {
                storage_health_inc_timed_out(device_id);
            } else {
                storage_health_inc_failed(device_id);
            }
        }
        effective_accepted = driver_accepted;
    } else {
        /* Fallback: submit individually in order, stop on the first rejection. */
        io_status_t sub_status = IO_STATUS_OK;
        for (uint32_t i = 0U; i < prefix; ++i) {
            sub_status = dev->ops->submit(channel, &requests[i]);
            if (sub_status == IO_STATUS_OK) {
                effective_accepted++;
                continue;
            }
            if (sub_status == IO_STATUS_QUEUE_FULL) {
                storage_health_inc_queue_full(device_id);
            } else if (sub_status == IO_STATUS_TIMEOUT) {
                storage_health_inc_timed_out(device_id);
            } else {
                storage_health_inc_failed(device_id);
            }
            status = sub_status;
            break;
        }
        if (effective_accepted == prefix) {
            status = IO_STATUS_OK;
        }
    }

    /* Keep entries only for the accepted prefix; release rejected suffix. */
    for (uint32_t i = 0U; i < prefix; ++i) {
        active_req_entry_t *entry = find_active_entry(device_id, channel, requests[i].id);
        if (!entry) continue;
        if (i < effective_accepted) {
            commit_reserved_entry(entry);
            storage_health_inc_accepted(device_id);
        } else {
            release_active_entry(entry);
        }
    }

    /* Report the reason the batch stopped early (preserve driver anomalies). */
    if (effective_accepted == request_count) {
        /* Fully accepted; status keeps OK unless the driver reported invalid data. */
    } else if (effective_accepted < prefix) {
        /* Driver stopped inside the reserved prefix; status already set. */
        if (status == IO_STATUS_OK) {
            status = IO_STATUS_QUEUE_FULL;
        }
    } else if (prefix < request_count) {
        /* Full prefix accepted, suffix stopped by validation/duplicate/capacity. */
        if (status == IO_STATUS_OK) {
            status = stop_status;
        }
    } else if (effective_accepted == 0U) {
        if (status == IO_STATUS_OK) {
            status = IO_STATUS_QUEUE_FULL;
        }
    }

    for (uint32_t i = effective_accepted; i < request_count; ++i) {
        storage_health_inc_rejected(device_id);
    }
    if (accepted_count) *accepted_count = effective_accepted;
    return status;
}

io_status_t block_poll_completions(io_device_id_t device_id, void *channel, io_completion_t *completions, uint32_t capacity, uint32_t *completion_count) {
    block_device_t *dev = block_device_get(device_id);
    if (!dev) return IO_STATUS_INVALID_ARGUMENT;
    if (!dev->ops || !dev->ops->poll_completions) return IO_STATUS_NOT_SUPPORTED;
    if (!completion_count) return IO_STATUS_INVALID_ARGUMENT;
    if (capacity > 0U && !completions) return IO_STATUS_INVALID_ARGUMENT;

    io_status_t status = dev->ops->poll_completions(channel, completions, capacity, completion_count);
    uint32_t reported = *completion_count;
    if (reported > capacity) {
        /* Invalid driver-reported count: clamp and flag, never read OOB. */
        reported = capacity;
        *completion_count = capacity;
        storage_health_inc_invalid_completion(device_id);
    }

    uint32_t block_size = dev->caps.logical_block_size;
    if (block_size == 0U) block_size = 512U;

    for (uint32_t i = 0U; i < reported; ++i) {
        const io_completion_t *comp = &completions[i];

        if (comp->device_id != device_id) {
            /* Wrong-device completion: never touch another device's entries. */
            storage_health_inc_invalid_completion(device_id);
            continue;
        }

        active_req_entry_t *entry = find_active_entry(device_id, channel, comp->id);
        if (!entry) {
            /* Unknown, duplicate, cancelled-late or wrong-channel completion. */
            storage_health_inc_invalid_completion(device_id);
            continue;
        }

        io_opcode_t opcode = entry->opcode;
        uint32_t requested_blocks = entry->block_count;
        uint32_t transferred = comp->transferred_blocks;

        if (comp->status == IO_STATUS_OK) {
            if (transferred > requested_blocks) {
                /* Impossible completion value: release once, do not count I/O. */
                release_active_entry(entry);
                storage_health_inc_invalid_completion(device_id);
                storage_health_inc_failed(device_id);
                continue;
            }
            if (transferred < requested_blocks) {
                storage_health_inc_short_io(device_id);
            }
            release_active_entry(entry);
            storage_health_inc_completed(device_id);
            storage_health_inc_op_completed(device_id, opcode, (uint64_t)transferred, block_size);
        } else if (comp->status == IO_STATUS_CANCELLED) {
            release_active_entry(entry);
            storage_health_inc_cancelled(device_id);
        } else if (comp->status == IO_STATUS_TIMEOUT) {
            release_active_entry(entry);
            storage_health_inc_timed_out(device_id);
            storage_health_inc_failed(device_id);
        } else {
            if (transferred > requested_blocks) {
                storage_health_inc_invalid_completion(device_id);
            }
            release_active_entry(entry);
            storage_health_inc_failed(device_id);
        }
    }
    return status;
}

io_status_t block_cancel(io_device_id_t device_id, void *channel, io_request_id_t request_id) {
    block_device_t *dev = block_device_get(device_id);
    if (!dev) return IO_STATUS_INVALID_ARGUMENT;
    if (!dev->ops || !dev->ops->cancel) return IO_STATUS_NOT_SUPPORTED;

    active_req_entry_t *entry = find_active_entry(device_id, channel, request_id);
    if (!entry || entry->state == ACTIVE_REQ_RESERVED) {
        return IO_STATUS_INVALID_ARGUMENT;
    }

    io_status_t status = dev->ops->cancel(channel, request_id);
    if (status == IO_STATUS_OK && entry->state == ACTIVE_REQ_ACTIVE) {
        /* Completion (cancelled, or a racing success) releases the entry. */
        entry->state = ACTIVE_REQ_CANCELLING;
    }
    return status;
}

io_status_t block_device_resolve_policy(io_device_id_t device_id, io_device_policy_t *out_policy) {
    block_device_t *dev = block_device_get(device_id);
    if (!dev || !out_policy) return IO_STATUS_INVALID_ARGUMENT;

    out_policy->device_id = device_id;
    out_policy->max_transfer_bytes = dev->caps.max_transfer_bytes;

    if (dev->caps.media_class == IO_MEDIA_RAM) {
        out_policy->queue_policy = IO_QUEUE_POLICY_SINGLE_OWNER;
        out_policy->completion_policy = IO_COMPLETION_POLICY_POLL;
        out_policy->cache_policy = IO_CACHE_POLICY_NONE;
        out_policy->durability_policy = IO_DURABILITY_POLICY_LAZY;
        out_policy->power_policy = IO_POWER_POLICY_PERFORMANCE;
        out_policy->queue_count = 1U;
        out_policy->queue_depth = dev->caps.max_queue_depth;
        out_policy->cache_budget_bytes = 0ULL;
        out_policy->allow_direct_io = true;
        out_policy->allow_request_merge = false;
        out_policy->allow_readahead = false;
    } else if (dev->caps.media_class == IO_MEDIA_SSD_NVME) {
        out_policy->queue_policy = IO_QUEUE_POLICY_PER_CORE;
        out_policy->completion_policy = IO_COMPLETION_POLICY_HYBRID;
        out_policy->cache_policy = IO_CACHE_POLICY_NUMA;
        out_policy->durability_policy = IO_DURABILITY_POLICY_STRICT_FUA;
        out_policy->power_policy = IO_POWER_POLICY_PERFORMANCE;
        out_policy->queue_count = dev->caps.max_hw_queues;
        out_policy->queue_depth = dev->caps.max_queue_depth;
        out_policy->cache_budget_bytes = 16ULL * 1024ULL * 1024ULL;
        out_policy->allow_direct_io = true;
        out_policy->allow_request_merge = true;
        out_policy->allow_readahead = true;
    } else if (dev->caps.media_class == IO_MEDIA_SD || dev->caps.media_class == IO_MEDIA_EMMC) {
        out_policy->queue_policy = IO_QUEUE_POLICY_SINGLE_OWNER;
        out_policy->completion_policy = IO_COMPLETION_POLICY_INTERRUPT;
        out_policy->cache_policy = IO_CACHE_POLICY_WRITEBACK;
        out_policy->durability_policy = IO_DURABILITY_POLICY_WRITE_THROUGH;
        out_policy->power_policy = IO_POWER_POLICY_BALANCED;
        out_policy->queue_count = 1U;
        out_policy->queue_depth = dev->caps.max_queue_depth;
        out_policy->cache_budget_bytes = 256ULL * 1024ULL;
        out_policy->allow_direct_io = false;
        out_policy->allow_request_merge = true;
        out_policy->allow_readahead = true;
    } else {
        out_policy->queue_policy = IO_QUEUE_POLICY_SHARED_MP;
        out_policy->completion_policy = IO_COMPLETION_POLICY_INTERRUPT;
        out_policy->cache_policy = IO_CACHE_POLICY_FIXED;
        out_policy->durability_policy = IO_DURABILITY_POLICY_LAZY;
        out_policy->power_policy = IO_POWER_POLICY_BALANCED;
        out_policy->queue_count = 1U;
        out_policy->queue_depth = dev->caps.max_queue_depth;
        out_policy->cache_budget_bytes = 1024ULL * 1024ULL;
        out_policy->allow_direct_io = true;
        out_policy->allow_request_merge = true;
        out_policy->allow_readahead = true;
    }

    return IO_STATUS_OK;
}

/* Compatibility legacy wrappers */

int block_queue_request(uint32_t device_id, block_request_t* req) {
    if (!req) return -1;

    block_device_t *dev = block_device_get(device_id);
    if (!dev) {
        req->status = -1;
        return -1;
    }

    // Translate request type
    io_opcode_t opcode = IO_OP_READ;
    if (req->type == BLOCK_REQ_WRITE) {
        opcode = IO_OP_WRITE;
    } else if (req->type == BLOCK_REQ_FLUSH) {
        opcode = IO_OP_FLUSH;
    } else if (req->type != BLOCK_REQ_READ) {
        req->status = -1;
        return -1;
    }

    if (opcode != IO_OP_FLUSH && (req->num_blocks == 0U || req->buffer == NULL)) {
        req->status = -1;
        return -1;
    }

    io_channel_config_t config = {
        .queue_id = 0,
        .queue_depth = 16,
        .enable_polling = false
    };

    void *channel = NULL;
    if (block_channel_open(device_id, &config, &channel) != IO_STATUS_OK) {
        req->status = -1;
        return -1;
    }

    io_request_t io_req = {
        .id = 1000ULL + (uintptr_t)req, // Unique mock ID
        .device_id = device_id,
        .opcode = opcode,
        .lba = req->lba,
        .block_count = req->num_blocks,
        .buffer_cap = 0,
        .segments = NULL,
        .segment_count = 0,
        .priority = 0,
        .deadline_ns = 0,
        .flags = 0,
        .completion_cookie = req
    };

    // If flush, map request parameters to flush behavior
    if (opcode == IO_OP_FLUSH) {
        io_req.block_count = 0;
    }

    if (block_submit(device_id, channel, &io_req) != IO_STATUS_OK) {
        block_channel_close(device_id, channel);
        req->status = -1;
        return -1;
    }

    // Synchronously poll completions until our request finishes
    bool completed = false;
    extern void memblk_tick(void) __attribute__((weak));

    for (uint32_t retries = 0; retries < 100000U; ++retries) {
        if (memblk_tick) {
            memblk_tick();
        }

        io_completion_t completions[4];
        uint32_t comp_count = 0U;
        if (block_poll_completions(device_id, channel, completions, 4, &comp_count) == IO_STATUS_OK) {
            for (uint32_t c = 0; c < comp_count; ++c) {
                if (completions[c].id == io_req.id) {
                    bool complete_ok = (completions[c].status == IO_STATUS_OK);
                    if (complete_ok && opcode != IO_OP_FLUSH &&
                        completions[c].transferred_blocks != req->num_blocks) {
                        complete_ok = false;
                    }
                    req->status = complete_ok ? 0 : -1;
                    completed = true;
                    break;
                }
            }
        }
        if (completed) break;
    }

    block_channel_close(device_id, channel);
    return completed ? req->status : -1;
}

int block_get_info(uint32_t device_id, block_device_info_t* info) {
    if (!info) return -1;

    block_device_t *dev = block_device_get(device_id);
    if (!dev) return -1;

    if (dev->caps.logical_block_size == 0U) {
        return -1;
    }

    info->device_id = device_id;
    info->block_size = dev->caps.logical_block_size;
    info->total_blocks = dev->caps.capacity_bytes / dev->caps.logical_block_size;
    return 0;
}

#ifdef BHARAT_IO_DRIVER_MEMBLK
__attribute__((weak)) void memblk_init(void);
#endif

void block_stacks_init(void) {
#ifdef BHARAT_IO_DRIVER_MEMBLK
    if (memblk_init) {
        memblk_init();
    }
#endif
}
