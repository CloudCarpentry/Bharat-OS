#ifndef BHARAT_STACKS_MODBUS_POLLING_H
#define BHARAT_STACKS_MODBUS_POLLING_H

#include <stdbool.h>
#include <stdint.h>

#include "bharat/stacks/modbus/energy_monitor.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BH_ENERGY_POLL_STEP_ERROR = -1,
    BH_ENERGY_POLL_STEP_WAIT = 0,
    BH_ENERGY_POLL_STEP_COMPLETED = 1,
    BH_ENERGY_POLL_STEP_RECOVERY_WAIT = 2,
    BH_ENERGY_POLL_STEP_CLOCK_RESET = 3
} bh_energy_poll_step_result_t;

/* Caller-owned periodic poll state. It performs at most one poll per step. */
typedef struct {
    uint64_t interval_ns;
    uint64_t next_deadline_ns;
    uint64_t last_scheduled_ns;
    uint64_t last_now_ns;
    uint64_t missed_periods;
    uint64_t clock_regressions;
    bool initialized;
    bool deadline_saturated;
    bool exhausted;
} bh_energy_polling_t;

/* Start with the first poll due one interval after now_ns. */
bool bh_energy_polling_init(bh_energy_polling_t *polling,
                            uint64_t interval_ns,
                            uint64_t now_ns);

/* Advance one bounded step. The caller supplies monotonic time and performs
 * the actual sleeping using bh_energy_polling_next_deadline(). */
bh_energy_poll_step_result_t bh_energy_polling_step(bh_energy_polling_t *polling,
                                                    bh_energy_monitor_t *monitor,
                                                    uint64_t now_ns,
                                                    bh_energy_sample_t *sample,
                                                    bh_modbus_status_t *poll_status);

uint64_t bh_energy_polling_next_deadline(const bh_energy_polling_t *polling);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_MODBUS_POLLING_H */
