#ifndef BHARAT_STACKS_ROBOTICS_FLEET_WAREHOUSE_H
#define BHARAT_STACKS_ROBOTICS_FLEET_WAREHOUSE_H

#include "fleet.h"

#include <stdint.h>

typedef struct bh_fleet_warehouse_result {
    uint32_t seed;
    uint32_t robots;
    uint32_t missions_submitted;
    uint32_t missions_completed;
    uint32_t missions_failed;
    uint32_t failure_scenarios;
    uint32_t recovery_events;
    uint32_t obstacle_events;
    uint32_t charging_contention_events;
    uint32_t oracle_violations;
    uint32_t oracle_cell_overlap;
    uint32_t oracle_head_on;
    uint32_t oracle_separation;
    uint32_t oracle_estop_motion;
    uint32_t oracle_invalid;
    uint64_t steps_executed;
    uint64_t minimum_steps;
    uint64_t memory_fleet_bytes;
    uint64_t memory_robot_bytes;
    uint64_t memory_oracle_bytes;
    uint64_t memory_job_bytes;
    uint64_t memory_reservation_bytes;
    uint32_t final_checksum;
    bh_fleet_metrics_t metrics;
} bh_fleet_warehouse_result_t;

/*
 * Deterministic warehouse demonstration: four robots, shared map, pickup and
 * delivery zones, two chargers, 24 jobs, temporary obstacle, communication
 * loss and recovery. Runs at least minimum_steps iterations (minimum 10000)
 * and validates every step with the independent collision oracle.
 */
bh_status_t bh_fleet_warehouse_demo(uint32_t seed, uint64_t minimum_steps,
                                    bh_fleet_warehouse_result_t *out);

#endif
