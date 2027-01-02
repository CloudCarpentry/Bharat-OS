/* SPDX-License-Identifier: MIT
 * Deterministic power-loss simulator for FAT32 qualification (host only).
 *
 * Separates volatile and persisted sector state, models successful and failed
 * flushes, failed writes, torn writes, device removal and restart. It is a
 * bounded test backend; it does not model real hardware durability.
 */
#ifndef FAT32_POWER_SIM_H
#define FAT32_POWER_SIM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bharat/stacks/storage/partition.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SIM_POWER_FAULT_NONE = 0,       /* power loss after the boundary completes */
    SIM_POWER_FAULT_FAIL_WRITE,     /* write returns IO error */
    SIM_POWER_FAULT_TORN_WRITE,     /* sector reaches media partially */
    SIM_POWER_FAULT_FAIL_FLUSH,     /* flush returns IO error, no commit */
    SIM_POWER_FAULT_REMOVE_DEVICE   /* device removed at the boundary */
} sim_power_fault_mode_t;

typedef struct {
    uint32_t block_size;
    uint64_t capacity;
    uint8_t **persisted;            /* sparse persisted image */
    uint8_t **volatile_sectors;     /* sparse pending write cache */
    uint64_t *volatile_dirty;       /* list of pending sector indexes */
    uint32_t volatile_dirty_count;
    uint32_t volatile_dirty_capacity;

    uint64_t generation;
    bool removed;
    bool powered_off;

    /* Device assumptions. */
    bool atomic_sector_writes;      /* torn injection becomes all-or-nothing */
    bool volatile_write_cache;      /* writes go to volatile until flush */

    /* Counters. */
    uint64_t read_calls;
    uint64_t write_calls;
    uint64_t flush_calls;
    uint64_t observed_boundaries;   /* total write + flush operations seen */

    /* Fault injection. */
    uint32_t crash_after_op;        /* 0 = disabled, else 1-based boundary */
    uint32_t boundary_counter;
    uint32_t torn_bytes;            /* prefix persisted on non-atomic tear */
    sim_power_fault_mode_t fault_mode;
    bool fault_triggered;
    uint32_t crashed_at_boundary;
    bool crashed_by_write;          /* true if boundary was a write call */
    bool crashed_by_flush;
} sim_power_disk_t;

void sim_power_disk_init(sim_power_disk_t *d, uint32_t block_size, uint64_t capacity);
void sim_power_disk_free(sim_power_disk_t *d);
bool sim_power_disk_clone(sim_power_disk_t *dst, const sim_power_disk_t *src);

void sim_power_disk_set_fault(sim_power_disk_t *d,
                              uint32_t crash_after_op,
                              sim_power_fault_mode_t mode,
                              uint32_t torn_bytes);
void sim_power_disk_clear_fault(sim_power_disk_t *d);

/* Discard volatile state as on sudden power loss. */
void sim_power_disk_power_loss(sim_power_disk_t *d);

/* Reopen the persisted image after a power loss or removal. Volatile state is
 * discarded and the device generation is advanced. */
void sim_power_disk_restart(sim_power_disk_t *d);

/* Build a bh_block_device_t view of this simulator. */
bh_block_device_t sim_power_disk_device(sim_power_disk_t *d);

/* Direct access to the persisted image for independent fixtures and checks. */
uint8_t *sim_power_disk_persist_sector(sim_power_disk_t *d, uint64_t lba);
const uint8_t *sim_power_disk_peek_persisted(const sim_power_disk_t *d, uint64_t lba);
void sim_power_disk_write_persisted(sim_power_disk_t *d, uint64_t lba,
                                    uint32_t offset, const void *data, size_t len);
uint32_t sim_power_disk_volatile_sector_count(const sim_power_disk_t *d);

#ifdef __cplusplus
}
#endif

#endif /* FAT32_POWER_SIM_H */
