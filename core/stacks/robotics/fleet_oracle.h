#ifndef BHARAT_STACKS_ROBOTICS_FLEET_ORACLE_H
#define BHARAT_STACKS_ROBOTICS_FLEET_ORACLE_H

#include "bharat/uapi/syscall/bh_syscall_status.h"

#include <stdint.h>

/*
 * BH-ROB-011A independent collision oracle.
 *
 * The oracle consumes only externally visible robot observations. It does not
 * read reservations, paths or coordinator decisions, so a coordinator defect
 * cannot hide itself from the oracle.
 */

#define BH_FLEET_ORACLE_MAX_ROBOTS 8u

typedef struct bh_fleet_observation_robot {
    uint32_t robot_id;
    uint32_t generation;
    uint32_t cell_x;
    uint32_t cell_y;
    float x_m;
    float y_m;
    uint8_t present;
    uint8_t estop;
} bh_fleet_observation_robot_t;

typedef struct bh_fleet_observation {
    uint64_t step;
    float cell_size_m;
    uint32_t robot_count;
    bh_fleet_observation_robot_t robots[BH_FLEET_ORACLE_MAX_ROBOTS];
} bh_fleet_observation_t;

typedef struct bh_fleet_oracle_entry {
    uint8_t present;
    uint8_t has_previous;
    uint32_t robot_id;
    uint32_t generation;
    uint32_t cell_x;
    uint32_t cell_y;
    uint32_t previous_cell_x;
    uint32_t previous_cell_y;
    float x_m;
    float y_m;
    float previous_x_m;
    float previous_y_m;
    uint8_t estop;
} bh_fleet_oracle_entry_t;

typedef struct bh_fleet_oracle {
    float cell_size_m;
    float min_separation_m;
    uint32_t capacity;
    uint64_t steps;
    bh_fleet_oracle_entry_t entries[BH_FLEET_ORACLE_MAX_ROBOTS];
    uint32_t cell_overlap_violations;
    uint32_t head_on_violations;
    uint32_t separation_violations;
    uint32_t estop_motion_violations;
    uint32_t invalid_observation_violations;
} bh_fleet_oracle_t;

void bh_fleet_oracle_init(bh_fleet_oracle_t *oracle, float cell_size_m,
                          float min_separation_m);
bh_status_t bh_fleet_oracle_observe(bh_fleet_oracle_t *oracle,
                                    const bh_fleet_observation_t *observation);
uint32_t bh_fleet_oracle_total_violations(const bh_fleet_oracle_t *oracle);

#endif
