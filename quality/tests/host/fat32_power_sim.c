/* SPDX-License-Identifier: MIT */
#include "fat32_power_sim.h"

#include <stdlib.h>
#include <string.h>

static uint8_t *sector_alloc(uint32_t block_size) {
    uint8_t *p = (uint8_t *)calloc(block_size, 1U);
    if (!p) {
        abort();
    }
    return p;
}

void sim_power_disk_init(sim_power_disk_t *d, uint32_t block_size, uint64_t capacity) {
    if (!d) {
        return;
    }
    memset(d, 0, sizeof(*d));
    d->block_size = block_size;
    d->capacity = capacity;
    d->persisted = (uint8_t **)calloc((size_t)capacity, sizeof(uint8_t *));
    d->volatile_sectors = (uint8_t **)calloc((size_t)capacity, sizeof(uint8_t *));
    if (!d->persisted || !d->volatile_sectors) {
        abort();
    }
    d->generation = 1ULL;
    d->atomic_sector_writes = true;
    d->volatile_write_cache = true;
}

void sim_power_disk_free(sim_power_disk_t *d) {
    if (!d || !d->persisted) {
        return;
    }
    for (uint64_t i = 0; i < d->capacity; i++) {
        free(d->persisted[i]);
        if (d->volatile_sectors) {
            free(d->volatile_sectors[i]);
        }
    }
    free(d->persisted);
    free(d->volatile_sectors);
    free(d->volatile_dirty);
    d->persisted = NULL;
    d->volatile_sectors = NULL;
    d->volatile_dirty = NULL;
    d->volatile_dirty_count = 0U;
    d->volatile_dirty_capacity = 0U;
}

void sim_power_disk_power_loss(sim_power_disk_t *d) {
    if (!d) {
        return;
    }
    if (d->volatile_sectors) {
        for (uint32_t n = 0U; n < d->volatile_dirty_count; n++) {
            uint64_t idx = d->volatile_dirty[n];
            if (idx < d->capacity && d->volatile_sectors[idx]) {
                free(d->volatile_sectors[idx]);
                d->volatile_sectors[idx] = NULL;
            }
        }
    }
    d->volatile_dirty_count = 0U;
    d->powered_off = true;
}

void sim_power_disk_restart(sim_power_disk_t *d) {
    if (!d) {
        return;
    }
    sim_power_disk_power_loss(d);
    d->powered_off = false;
    d->removed = false;
    d->generation++;
    d->fault_triggered = false;
    d->crash_after_op = 0U;
    d->boundary_counter = 0U;
    d->fault_mode = SIM_POWER_FAULT_NONE;
}

bool sim_power_disk_clone(sim_power_disk_t *dst, const sim_power_disk_t *src) {
    if (!dst || !src) {
        return false;
    }
    sim_power_disk_init(dst, src->block_size, src->capacity);
    dst->generation = src->generation;
    dst->atomic_sector_writes = src->atomic_sector_writes;
    dst->volatile_write_cache = src->volatile_write_cache;
    for (uint64_t i = 0; i < src->capacity; i++) {
        if (src->persisted[i]) {
            dst->persisted[i] = sector_alloc(src->block_size);
            memcpy(dst->persisted[i], src->persisted[i], src->block_size);
        }
    }
    if (src->volatile_sectors) {
        for (uint32_t n = 0U; n < src->volatile_dirty_count; n++) {
            uint64_t i = src->volatile_dirty[n];
            if (i >= src->capacity || !src->volatile_sectors[i]) {
                continue;
            }
            dst->volatile_sectors[i] = sector_alloc(src->block_size);
            memcpy(dst->volatile_sectors[i], src->volatile_sectors[i], src->block_size);
            if (dst->volatile_dirty_count >= dst->volatile_dirty_capacity) {
                uint32_t ncap = dst->volatile_dirty_capacity ?
                                dst->volatile_dirty_capacity * 2U : 64U;
                uint64_t *nl = (uint64_t *)realloc(dst->volatile_dirty,
                                                   (size_t)ncap * sizeof(uint64_t));
                if (!nl) abort();
                dst->volatile_dirty = nl;
                dst->volatile_dirty_capacity = ncap;
            }
            dst->volatile_dirty[dst->volatile_dirty_count++] = i;
        }
    }
    return true;
}

uint8_t *sim_power_disk_persist_sector(sim_power_disk_t *d, uint64_t lba) {
    if (!d || lba >= d->capacity) {
        return NULL;
    }
    if (!d->persisted[lba]) {
        d->persisted[lba] = sector_alloc(d->block_size);
    }
    return d->persisted[lba];
}

const uint8_t *sim_power_disk_peek_persisted(const sim_power_disk_t *d, uint64_t lba) {
    if (!d || !d->persisted || lba >= d->capacity) {
        return NULL;
    }
    return d->persisted[lba];
}

void sim_power_disk_write_persisted(sim_power_disk_t *d, uint64_t lba,
                                    uint32_t offset, const void *data, size_t len) {
    uint8_t *sec = sim_power_disk_persist_sector(d, lba);
    if (!sec || !data) {
        return;
    }
    if ((uint64_t)offset + (uint64_t)len > (uint64_t)d->block_size) {
        len = (offset < d->block_size) ? (size_t)(d->block_size - offset) : 0U;
    }
    if (len > 0U) {
        memcpy(sec + offset, data, len);
    }
}

uint32_t sim_power_disk_volatile_sector_count(const sim_power_disk_t *d) {
    return d ? d->volatile_dirty_count : 0U;
}

void sim_power_disk_set_fault(sim_power_disk_t *d,
                              uint32_t crash_after_op,
                              sim_power_fault_mode_t mode,
                              uint32_t torn_bytes) {
    if (!d) {
        return;
    }
    d->crash_after_op = crash_after_op;
    d->fault_mode = mode;
    d->torn_bytes = torn_bytes;
    d->boundary_counter = 0U;
    d->fault_triggered = false;
    d->crashed_at_boundary = 0U;
    d->crashed_by_write = false;
    d->crashed_by_flush = false;
}

void sim_power_disk_clear_fault(sim_power_disk_t *d) {
    if (!d) {
        return;
    }
    d->crash_after_op = 0U;
    d->fault_mode = SIM_POWER_FAULT_NONE;
    d->torn_bytes = 0U;
    d->fault_triggered = false;
    d->boundary_counter = 0U;
}

static void commit_volatile(sim_power_disk_t *d) {
    if (!d || !d->volatile_sectors) {
        return;
    }
    for (uint32_t n = 0U; n < d->volatile_dirty_count; n++) {
        uint64_t i = d->volatile_dirty[n];
        if (i >= d->capacity || !d->volatile_sectors[i]) {
            continue;
        }
        if (!d->persisted[i]) {
            d->persisted[i] = sector_alloc(d->block_size);
        }
        memcpy(d->persisted[i], d->volatile_sectors[i], d->block_size);
        free(d->volatile_sectors[i]);
        d->volatile_sectors[i] = NULL;
    }
    d->volatile_dirty_count = 0U;
}

static bh_partition_status_t sim_read(void *ctx, uint64_t lba, uint32_t count, void *buf) {
    sim_power_disk_t *d = (sim_power_disk_t *)ctx;
    if (!d || d->removed || d->powered_off) {
        return BH_PARTITION_ERR_DEVICE_REMOVED;
    }
    if (!buf || lba >= d->capacity || (uint64_t)count > d->capacity - lba) {
        return BH_PARTITION_ERR_OUT_OF_RANGE;
    }
    uint8_t *out = (uint8_t *)buf;
    for (uint32_t i = 0; i < count; i++) {
        uint64_t at = lba + i;
        const uint8_t *src = d->volatile_sectors[at] ? d->volatile_sectors[at]
                                                     : d->persisted[at];
        if (src) {
            memcpy(out + (size_t)i * d->block_size, src, d->block_size);
        } else {
            memset(out + (size_t)i * d->block_size, 0, d->block_size);
        }
    }
    d->read_calls++;
    return BH_PARTITION_OK;
}

static void torn_persist(sim_power_disk_t *d, uint64_t lba, const uint8_t *data) {
    uint8_t *sec = sim_power_disk_persist_sector(d, lba);
    if (!sec) {
        return;
    }
    if (d->atomic_sector_writes) {
        memcpy(sec, data, d->block_size);
        return;
    }
    uint32_t n = d->torn_bytes;
    if (n > d->block_size) {
        n = d->block_size;
    }
    if (n > 0U) {
        memcpy(sec, data, n);
    }
}

static bh_partition_status_t sim_write(void *ctx, uint64_t lba, uint32_t count,
                                       const void *buf) {
    sim_power_disk_t *d = (sim_power_disk_t *)ctx;
    if (!d || d->removed || d->powered_off) {
        return BH_PARTITION_ERR_DEVICE_REMOVED;
    }
    if (!buf || lba >= d->capacity || (uint64_t)count > d->capacity - lba) {
        return BH_PARTITION_ERR_OUT_OF_RANGE;
    }
    d->observed_boundaries++;
    d->boundary_counter++;
    bool is_boundary = (d->crash_after_op != 0U &&
                        d->boundary_counter == d->crash_after_op);
    if (is_boundary && d->fault_mode == SIM_POWER_FAULT_REMOVE_DEVICE) {
        d->fault_triggered = true;
        d->crashed_at_boundary = d->boundary_counter;
        d->crashed_by_write = true;
        d->removed = true;
        return BH_PARTITION_ERR_DEVICE_REMOVED;
    }
    if (is_boundary && d->fault_mode == SIM_POWER_FAULT_FAIL_WRITE) {
        d->fault_triggered = true;
        d->crashed_at_boundary = d->boundary_counter;
        d->crashed_by_write = true;
        sim_power_disk_power_loss(d);
        return BH_PARTITION_ERR_IO;
    }
    if (is_boundary && d->fault_mode == SIM_POWER_FAULT_TORN_WRITE) {
        const uint8_t *in = (const uint8_t *)buf;
        for (uint32_t i = 0; i < count; i++) {
            torn_persist(d, lba + i, in + (size_t)i * d->block_size);
        }
        d->fault_triggered = true;
        d->crashed_at_boundary = d->boundary_counter;
        d->crashed_by_write = true;
        d->write_calls++;
        sim_power_disk_power_loss(d);
        return BH_PARTITION_OK;
    }

    const uint8_t *in = (const uint8_t *)buf;
    for (uint32_t i = 0; i < count; i++) {
        uint64_t at = lba + i;
        const uint8_t *src = in + (size_t)i * d->block_size;
        if (d->volatile_write_cache) {
            if (!d->volatile_sectors[at]) {
                d->volatile_sectors[at] = sector_alloc(d->block_size);
                if (d->volatile_dirty_count >= d->volatile_dirty_capacity) {
                    uint32_t ncap = d->volatile_dirty_capacity ?
                                    d->volatile_dirty_capacity * 2U : 64U;
                    uint64_t *nl = (uint64_t *)realloc(d->volatile_dirty,
                                                       (size_t)ncap * sizeof(uint64_t));
                    if (!nl) abort();
                    d->volatile_dirty = nl;
                    d->volatile_dirty_capacity = ncap;
                }
                d->volatile_dirty[d->volatile_dirty_count++] = at;
            }
            memcpy(d->volatile_sectors[at], src, d->block_size);
        } else {
            uint8_t *sec = sim_power_disk_persist_sector(d, at);
            if (sec) {
                memcpy(sec, src, d->block_size);
            }
        }
    }
    d->write_calls++;

    if (is_boundary && d->fault_mode == SIM_POWER_FAULT_NONE) {
        d->fault_triggered = true;
        d->crashed_at_boundary = d->boundary_counter;
        d->crashed_by_write = true;
        sim_power_disk_power_loss(d);
    }
    return BH_PARTITION_OK;
}

static bh_partition_status_t sim_flush(void *ctx) {
    sim_power_disk_t *d = (sim_power_disk_t *)ctx;
    if (!d || d->removed || d->powered_off) {
        return BH_PARTITION_ERR_DEVICE_REMOVED;
    }
    d->observed_boundaries++;
    d->boundary_counter++;
    bool is_boundary = (d->crash_after_op != 0U &&
                        d->boundary_counter == d->crash_after_op);
    if (is_boundary && d->fault_mode == SIM_POWER_FAULT_REMOVE_DEVICE) {
        d->fault_triggered = true;
        d->crashed_at_boundary = d->boundary_counter;
        d->crashed_by_flush = true;
        d->removed = true;
        return BH_PARTITION_ERR_DEVICE_REMOVED;
    }
    if (is_boundary && d->fault_mode == SIM_POWER_FAULT_FAIL_FLUSH) {
        d->fault_triggered = true;
        d->crashed_at_boundary = d->boundary_counter;
        d->crashed_by_flush = true;
        sim_power_disk_power_loss(d);
        return BH_PARTITION_ERR_IO;
    }
    commit_volatile(d);
    d->flush_calls++;
    if (is_boundary && d->fault_mode == SIM_POWER_FAULT_NONE) {
        d->fault_triggered = true;
        d->crashed_at_boundary = d->boundary_counter;
        d->crashed_by_flush = true;
        sim_power_disk_power_loss(d);
    }
    return BH_PARTITION_OK;
}

bh_block_device_t sim_power_disk_device(sim_power_disk_t *d) {
    bh_block_device_t dev;
    memset(&dev, 0, sizeof(dev));
    dev.block_size = d->block_size;
    dev.capacity_blocks = d->capacity;
    dev.read_only = false;
    dev.generation = d->generation;
    dev.removed = d->removed;
    dev.read_blocks = sim_read;
    dev.write_blocks = sim_write;
    dev.flush = sim_flush;
    dev.ctx = d;
    return dev;
}
