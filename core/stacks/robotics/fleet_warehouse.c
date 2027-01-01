#include "fleet_warehouse.h"

#include "fleet_oracle.h"

#include <string.h>

#define WAREHOUSE_WIDTH 20u
#define WAREHOUSE_HEIGHT 16u
#define WAREHOUSE_ROBOTS 4u
#define WAREHOUSE_JOBS 24u
#define WAREHOUSE_MIN_ITERATIONS 10000ull
#define WAREHOUSE_MAX_ITERATIONS 14000ull

typedef struct warehouse_job_spec {
    bh_fleet_job_kind_t kind;
    uint32_t pickup_x;
    uint32_t pickup_y;
    uint32_t dest_x;
    uint32_t dest_y;
    uint32_t priority;
} warehouse_job_spec_t;

static const warehouse_job_spec_t warehouse_jobs[WAREHOUSE_JOBS] = {
    /* 6 delivery missions (pickup zone on the left, drop zone on the right) */
    { BH_FLEET_JOB_DELIVERY, 1u, 2u, 17u, 2u, 3u },
    { BH_FLEET_JOB_DELIVERY, 2u, 6u, 18u, 6u, 2u },
    { BH_FLEET_JOB_DELIVERY, 3u, 10u, 17u, 10u, 3u },
    { BH_FLEET_JOB_DELIVERY, 1u, 13u, 18u, 13u, 1u },
    { BH_FLEET_JOB_DELIVERY, 2u, 2u, 17u, 10u, 2u },
    { BH_FLEET_JOB_DELIVERY, 3u, 6u, 18u, 2u, 1u },
    /* 6 pickup missions */
    { BH_FLEET_JOB_PICKUP, 1u, 6u, 0u, 0u, 2u },
    { BH_FLEET_JOB_PICKUP, 2u, 10u, 0u, 0u, 2u },
    { BH_FLEET_JOB_PICKUP, 3u, 13u, 0u, 0u, 1u },
    { BH_FLEET_JOB_PICKUP, 1u, 10u, 0u, 0u, 1u },
    { BH_FLEET_JOB_PICKUP, 2u, 13u, 0u, 0u, 2u },
    { BH_FLEET_JOB_PICKUP, 3u, 2u, 0u, 0u, 1u },
    /* 7 move missions across aisles and intersections */
    { BH_FLEET_JOB_MOVE, 0u, 0u, 17u, 2u, 2u },
    { BH_FLEET_JOB_MOVE, 0u, 0u, 18u, 6u, 2u },
    { BH_FLEET_JOB_MOVE, 0u, 0u, 17u, 10u, 1u },
    { BH_FLEET_JOB_MOVE, 0u, 0u, 1u, 13u, 1u },
    { BH_FLEET_JOB_MOVE, 0u, 0u, 17u, 6u, 2u },
    { BH_FLEET_JOB_MOVE, 0u, 0u, 18u, 10u, 1u },
    { BH_FLEET_JOB_MOVE, 0u, 0u, 2u, 6u, 2u },
    /* 3 park missions */
    { BH_FLEET_JOB_PARK, 0u, 0u, 19u, 0u, 1u },
    { BH_FLEET_JOB_PARK, 0u, 0u, 0u, 15u, 1u },
    { BH_FLEET_JOB_PARK, 0u, 0u, 19u, 15u, 1u },
    /* 2 charge missions on the same charging station (contention) */
    { BH_FLEET_JOB_CHARGE, 0u, 0u, 18u, 14u, 4u },
    { BH_FLEET_JOB_CHARGE, 0u, 0u, 18u, 14u, 3u }
};

static uint32_t fnv1a_u32(uint32_t hash, uint32_t value)
{
    hash ^= value;
    hash *= 16777619u;
    return hash;
}

static uint32_t fnv1a_u64(uint32_t hash, uint64_t value)
{
    hash = fnv1a_u32(hash, (uint32_t)(value & 0xFFFFFFFFu));
    hash = fnv1a_u32(hash, (uint32_t)(value >> 32));
    return hash;
}

static void build_warehouse_map(bh_occupancy_grid_t *grid)
{
    uint32_t x;
    uint32_t y;
    (void)bh_occupancy_grid_init(grid, WAREHOUSE_WIDTH, WAREHOUSE_HEIGHT, 0.5f);
    (void)bh_occupancy_grid_clear(grid, BH_NAV_CELL_FREE);
    /* Vertical shelves with cross aisles and multiple intersections. */
    for (y = 2u; y <= 13u; y++) {
        if (y == 4u || y == 8u || y == 12u) {
            continue;
        }
        (void)bh_occupancy_grid_set(grid, 5u, y, BH_NAV_CELL_OCCUPIED);
        (void)bh_occupancy_grid_set(grid, 10u, y, BH_NAV_CELL_OCCUPIED);
        (void)bh_occupancy_grid_set(grid, 15u, y, BH_NAV_CELL_OCCUPIED);
    }
    /* Steady boundary markers for the drop zone; do not close the aisles. */
    for (x = 0u; x < WAREHOUSE_WIDTH; x++) {
        if (x == 0u || x == WAREHOUSE_WIDTH - 1u) {
            (void)bh_occupancy_grid_set(grid, x, 0u, BH_NAV_CELL_FREE);
            (void)bh_occupancy_grid_set(grid, x, WAREHOUSE_HEIGHT - 1u, BH_NAV_CELL_FREE);
        }
    }
}

static void fill_observation(const bh_fleet_t *fleet,
                             bh_fleet_observation_t *observation, uint64_t step)
{
    uint32_t slot;
    memset(observation, 0, sizeof(*observation));
    observation->step = step;
    observation->cell_size_m = fleet->grid->cell_size_m;
    for (slot = 0u; slot < fleet->config.max_robots; slot++) {
        bh_fleet_robot_info_t info;
        uint32_t handle;
        if (bh_fleet_robot_handle_at(fleet, slot, &handle) != BH_OK) {
            continue;
        }
        if (bh_fleet_get_robot(fleet, handle, &info) != BH_OK) {
            continue;
        }
        if (observation->robot_count >= BH_FLEET_ORACLE_MAX_ROBOTS) {
            break;
        }
        {
            bh_fleet_observation_robot_t *robot =
                &observation->robots[observation->robot_count++];
            robot->robot_id = info.robot_id;
            robot->generation = info.generation;
            robot->cell_x = info.cell_x;
            robot->cell_y = info.cell_y;
            robot->x_m = info.pose.x_m;
            robot->y_m = info.pose.y_m;
            robot->present = 1u;
            robot->estop = info.estop;
        }
    }
}

bh_status_t bh_fleet_warehouse_demo(uint32_t seed, uint64_t minimum_steps,
                                    bh_fleet_warehouse_result_t *out)
{
    bh_occupancy_grid_t grid;
    bh_fleet_config_t config;
    bh_fleet_t fleet;
    bh_fleet_oracle_t oracle;
    bh_fleet_observation_t observation;
    bh_robot_config_t robot_config;
    uint32_t handles[WAREHOUSE_ROBOTS];
    uint32_t i;
    uint64_t step;
    uint64_t min_steps = minimum_steps < WAREHOUSE_MIN_ITERATIONS ?
                         WAREHOUSE_MIN_ITERATIONS : minimum_steps;
    uint64_t comm_loss_step = 0u;
    uint64_t comm_recover_step = 0u;
    uint64_t obstacle_step = 0u;
    uint32_t obstacle_x = 0u;
    uint32_t obstacle_y = 0u;
    int obstacle_injected = 0;
    int obstacle_cleared = 0;
    int comm_injected = 0;
    int comm_recovered = 0;
    int failure_scenario_done = 0;
    uint32_t checksum = 2166136261u;

    if (out == 0 || seed == 0u) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    build_warehouse_map(&grid);
    bh_fleet_config_default(&config);
    config.max_robots = WAREHOUSE_ROBOTS;
    config.max_jobs = BH_FLEET_MAX_JOBS;
    config.max_reservations = 64u;
    config.max_replans = 4u;
    config.max_deadlock_recoveries = 16u;
    config.max_mission_attempts = 3u;
    config.max_stall_steps = 400u;
    config.stale_state_steps = 10u;
    config.default_timeout_steps = 6000u;
    config.reservation_ttl_steps = 2u;
    config.fairness_interval_steps = 3u;
    config.fairness_max_boost = 8u;
    config.robot_radius_m = 0.15f;
    config.battery_drain_per_move = 0.01f;
    config.charge_rate_per_step = 2.0f;
    config.low_battery_threshold = 5.0f;
    config.charge_target_pct = 100.0f;
    config.charger_count = 2u;
    config.charger_x[0] = 18u;
    config.charger_y[0] = 14u;
    config.charger_x[1] = 18u;
    config.charger_y[1] = 3u;
    config.step_interval_ns = 100000000ull;
    config.seed = seed;

    if (bh_fleet_init(&fleet, &config, &grid) != BH_OK) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    bh_robot_config_default(&robot_config);
    {
        const uint32_t start_x[WAREHOUSE_ROBOTS] = { 1u, 3u, 1u, 2u };
        const uint32_t start_y[WAREHOUSE_ROBOTS] = { 1u, 14u, 7u, 14u };
        uint32_t base_id = 1000u + (seed % 100000u) * 16u;
        for (i = 0u; i < WAREHOUSE_ROBOTS; i++) {
            if (bh_fleet_register_robot(&fleet, base_id + i, start_x[i], start_y[i],
                                        &robot_config, 40.0f, &handles[i]) != BH_OK) {
                return BH_ERR_INTERNAL;
            }
        }
    }
    for (i = 0u; i < WAREHOUSE_JOBS; i++) {
        const warehouse_job_spec_t *spec = &warehouse_jobs[i];
        uint32_t job_id;
        if (bh_fleet_submit_job(&fleet, spec->kind, spec->pickup_x, spec->pickup_y,
                                spec->dest_x, spec->dest_y, spec->priority,
                                6000u, &job_id) != BH_OK) {
            return BH_ERR_INTERNAL;
        }
    }

    bh_fleet_oracle_init(&oracle, grid.cell_size_m, config.robot_radius_m * 2.0f);

    for (step = 0u; step < WAREHOUSE_MAX_ITERATIONS; step++) {
        uint64_t now_ns = (step + 1u) * config.step_interval_ns;

        if (step == 0u) {
            comm_loss_step = 100u;
            comm_recover_step = 128u;
            obstacle_step = 30u;
        }
        if (!comm_injected && step >= comm_loss_step && step <= comm_loss_step + 30u) {
            bh_fleet_robot_info_t info;
            if (bh_fleet_get_robot(&fleet, handles[1], &info) == BH_OK &&
                info.operational) {
                if (bh_fleet_simulate_fault(&fleet, handles[1],
                                            BH_FLEET_FAULT_COMMUNICATION_LOSS) == BH_OK) {
                    comm_injected = 1;
                    failure_scenario_done = 1;
                }
            }
        }
        if (comm_injected && !comm_recovered && step == comm_recover_step) {
            if (bh_fleet_recover_robot(&fleet, handles[1]) == BH_OK) {
                comm_recovered = 1;
            }
        }
        if (!obstacle_injected && step >= obstacle_step) {
            uint32_t slot;
            for (slot = 0u; slot < WAREHOUSE_ROBOTS; slot++) {
                uint32_t nx;
                uint32_t ny;
                if (bh_fleet_get_robot_next_cell(&fleet, handles[slot], &nx, &ny) == BH_OK) {
                    if (bh_fleet_inject_obstacle(&fleet, nx, ny) == BH_OK) {
                        obstacle_x = nx;
                        obstacle_y = ny;
                        obstacle_step = step;
                        obstacle_injected = 1;
                        break;
                    }
                }
            }
        }
        if (obstacle_injected && !obstacle_cleared &&
            step >= obstacle_step + 25u) {
            (void)bh_fleet_clear_obstacle(&fleet, obstacle_x, obstacle_y);
            obstacle_cleared = 1;
        }

        if (bh_fleet_step(&fleet, now_ns) != BH_OK) {
            return BH_ERR_INTERNAL;
        }
        fill_observation(&fleet, &observation, fleet.step);
        if (bh_fleet_oracle_observe(&oracle, &observation) != BH_OK) {
            return BH_ERR_INTERNAL;
        }
        if (step + 1u >= min_steps &&
            (fleet.metrics.jobs_completed + fleet.metrics.jobs_failed) >= WAREHOUSE_JOBS) {
            break;
        }
    }

    for (i = 0u; i < WAREHOUSE_ROBOTS; i++) {
        bh_fleet_robot_info_t info;
        if (bh_fleet_get_robot(&fleet, handles[i], &info) == BH_OK) {
            checksum = fnv1a_u32(checksum, info.robot_id);
            checksum = fnv1a_u32(checksum, (uint32_t)info.status);
            checksum = fnv1a_u32(checksum, info.cell_x);
            checksum = fnv1a_u32(checksum, info.cell_y);
            checksum = fnv1a_u32(checksum, (uint32_t)(info.battery_pct * 1000.0f));
            checksum = fnv1a_u32(checksum, info.job_id);
        }
    }
    checksum = fnv1a_u64(checksum, fleet.metrics.jobs_completed);
    checksum = fnv1a_u64(checksum, fleet.metrics.jobs_failed);
    checksum = fnv1a_u64(checksum, fleet.metrics.total_moves);
    checksum = fnv1a_u64(checksum, fleet.metrics.deadlock_recoveries);
    checksum = fnv1a_u64(checksum, fleet.metrics.replans);

    out->seed = seed;
    out->robots = bh_fleet_active_robot_count(&fleet);
    out->missions_submitted = fleet.metrics.jobs_submitted;
    out->missions_completed = fleet.metrics.jobs_completed;
    out->missions_failed = fleet.metrics.jobs_failed;
    out->failure_scenarios = failure_scenario_done ? 1u : 0u;
    out->recovery_events = fleet.metrics.recoveries;
    out->obstacle_events = obstacle_injected ? 1u : 0u;
    out->charging_contention_events = fleet.metrics.charging_station_contention;
    out->oracle_violations = bh_fleet_oracle_total_violations(&oracle);
    out->oracle_cell_overlap = oracle.cell_overlap_violations;
    out->oracle_head_on = oracle.head_on_violations;
    out->oracle_separation = oracle.separation_violations;
    out->oracle_estop_motion = oracle.estop_motion_violations;
    out->oracle_invalid = oracle.invalid_observation_violations;
    out->steps_executed = fleet.metrics.steps;
    out->minimum_steps = min_steps;
    out->memory_fleet_bytes = (uint64_t)sizeof(bh_fleet_t);
    out->memory_robot_bytes = (uint64_t)sizeof(bh_fleet_robot_t);
    out->memory_oracle_bytes = (uint64_t)sizeof(bh_fleet_oracle_t);
    out->memory_job_bytes = (uint64_t)sizeof(bh_fleet_job_t);
    out->memory_reservation_bytes = (uint64_t)sizeof(bh_fleet_reservation_t);
    out->final_checksum = checksum;
    out->metrics = fleet.metrics;
    return BH_OK;
}
