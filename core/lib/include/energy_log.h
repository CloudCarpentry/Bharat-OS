#ifndef BHARAT_ENERGY_LOG_H
#define BHARAT_ENERGY_LOG_H

#include <stdbool.h>
#include <stdint.h>

#include "bharat/stacks/modbus/energy_monitor.h"

/* Fixed-size history of energy samples. It never allocates and never grows.
 * When it is full, the oldest sample is dropped and dropped counts one. */
#ifndef BH_ENERGY_LOG_CAPACITY
#define BH_ENERGY_LOG_CAPACITY 8U
#endif

typedef struct {
    bh_energy_sample_t entries[BH_ENERGY_LOG_CAPACITY];
    uint32_t head; /* index of the oldest sample */
    uint32_t count;
    uint64_t appended;
    uint64_t dropped;
} bh_energy_log_t;

static inline void bh_energy_log_init(bh_energy_log_t *log) {
    if (!log) return;
    *log = (bh_energy_log_t){0};
}

static inline uint32_t bh_energy_log_capacity(const bh_energy_log_t *log) {
    (void)log;
    return BH_ENERGY_LOG_CAPACITY;
}

static inline uint32_t bh_energy_log_count(const bh_energy_log_t *log) {
    return log ? log->count : 0U;
}

static inline bool bh_energy_log_append(bh_energy_log_t *log, const bh_energy_sample_t *sample) {
    if (!log || !sample) return false;
    if (log->count == BH_ENERGY_LOG_CAPACITY) {
        log->head = (log->head + 1U) % BH_ENERGY_LOG_CAPACITY;
        log->count--;
        log->dropped++;
    }
    log->entries[(log->head + log->count) % BH_ENERGY_LOG_CAPACITY] = *sample;
    log->count++;
    log->appended++;
    return true;
}

/* index 0 is the oldest sample that is still in the history */
static inline bool bh_energy_log_get(const bh_energy_log_t *log, uint32_t index,
                                     bh_energy_sample_t *out) {
    if (!log || !out || index >= log->count) return false;
    *out = log->entries[(log->head + index) % BH_ENERGY_LOG_CAPACITY];
    return true;
}

#endif /* BHARAT_ENERGY_LOG_H */
