#ifndef BHARAT_STACKS_ROBOTICS_FLEET_H
#define BHARAT_STACKS_ROBOTICS_FLEET_H

#include "navigation.h"

#include <stddef.h>
#include <stdint.h>

/*
 * BH-ROB-011A: bounded multi-robot fleet management, traffic coordination and
 * mission supervision.
 *
 * Simulation-only and host-testable. All state is caller-owned. The module
 * reuses the existing occupancy grid, A* planner, navigation mission
 * supervisor, differential-drive kinematics and odometry implementations. No
 * physical robot safety certification is claimed.
 */

#define BH_FLEET_MAX_ROBOTS 8u
#define BH_FLEET_MAX_JOBS 32u
#define BH_FLEET_MAX_RESERVATIONS 256u
#define BH_FLEET_MAX_CHARGERS 8u

typedef enum bh_fleet_robot_status {
    BH_FLEET_ROBOT_DISABLED = 0,
    BH_FLEET_ROBOT_IDLE = 1,
    BH_FLEET_ROBOT_ACTIVE = 2,
    BH_FLEET_ROBOT_PAUSED = 3,
    BH_FLEET_ROBOT_CHARGING = 4,
    BH_FLEET_ROBOT_COMM_LOSS = 5,
    BH_FLEET_ROBOT_LOW_BATTERY = 6,
    BH_FLEET_ROBOT_STALLED = 7,
    BH_FLEET_ROBOT_SENSOR_FAULT = 8,
    BH_FLEET_ROBOT_ESTOP = 9,
    BH_FLEET_ROBOT_FAILED = 10
} bh_fleet_robot_status_t;

typedef enum bh_fleet_job_kind {
    BH_FLEET_JOB_MOVE = 0,
    BH_FLEET_JOB_PICKUP = 1,
    BH_FLEET_JOB_DELIVERY = 2,
    BH_FLEET_JOB_PARK = 3,
    BH_FLEET_JOB_CHARGE = 4
} bh_fleet_job_kind_t;

typedef enum bh_fleet_job_state {
    BH_FLEET_JOB_FREE = 0,
    BH_FLEET_JOB_QUEUED = 1,
    BH_FLEET_JOB_ACTIVE = 2,
    BH_FLEET_JOB_PAUSED = 3,
    BH_FLEET_JOB_COMPLETED = 4,
    BH_FLEET_JOB_FAILED = 5,
    BH_FLEET_JOB_CANCELLED = 6
} bh_fleet_job_state_t;

typedef enum bh_fleet_fault {
    BH_FLEET_FAULT_NONE = 0,
    BH_FLEET_FAULT_UNEXPECTED_OBSTACLE = 1,
    BH_FLEET_FAULT_BLOCKED_ROUTE = 2,
    BH_FLEET_FAULT_COMMUNICATION_LOSS = 3,
    BH_FLEET_FAULT_LOW_BATTERY = 4,
    BH_FLEET_FAULT_STALLED = 5,
    BH_FLEET_FAULT_SENSOR_FAILURE = 6,
    BH_FLEET_FAULT_EMERGENCY_STOP = 7,
    BH_FLEET_FAULT_CHARGING_STATION_CONTENTION = 8,
    BH_FLEET_FAULT_MISSION_TIMEOUT = 9,
    BH_FLEET_FAULT_DEADLOCK = 10,
    BH_FLEET_FAULT_UNREACHABLE = 11,
    BH_FLEET_FAULT_ROBOT_REMOVED = 12
} bh_fleet_fault_t;

typedef enum bh_fleet_reservation_kind {
    BH_FLEET_RESERVATION_NONE = 0,
    BH_FLEET_RESERVATION_CELL = 1,
    BH_FLEET_RESERVATION_EDGE = 2
} bh_fleet_reservation_kind_t;

typedef struct bh_fleet_config {
    uint32_t max_robots;             /* 1..BH_FLEET_MAX_ROBOTS */
    uint32_t max_jobs;               /* 1..BH_FLEET_MAX_JOBS */
    uint32_t max_reservations;       /* 2*max_robots..BH_FLEET_MAX_RESERVATIONS */
    uint32_t max_replans;            /* replans per leg */
    uint32_t max_deadlock_recoveries;
    uint32_t max_mission_attempts;
    uint32_t max_stall_steps;
    uint32_t stale_state_steps;
    uint32_t default_timeout_steps;  /* 0 disables the default timeout */
    uint32_t reservation_ttl_steps;
    uint32_t fairness_interval_steps;
    uint32_t fairness_max_boost;
    float robot_radius_m;
    float battery_drain_per_move;
    float charge_rate_per_step;
    float low_battery_threshold;
    float charge_target_pct;
    uint32_t charger_count;
    uint32_t charger_x[BH_FLEET_MAX_CHARGERS];
    uint32_t charger_y[BH_FLEET_MAX_CHARGERS];
    uint64_t step_interval_ns;
    uint32_t seed;
} bh_fleet_config_t;

typedef struct bh_fleet_robot_info {
    uint32_t robot_id;
    uint32_t handle;
    uint32_t generation;
    uint32_t slot;
    bh_fleet_robot_status_t status;
    bh_fleet_fault_t fault;
    uint8_t operational;
    uint8_t estop;
    uint8_t pose_valid;
    uint8_t charging;
    uint32_t cell_x;
    uint32_t cell_y;
    bh_robot_pose_t pose;
    bh_robot_twist_t twist;
    float battery_pct;
    uint32_t job_id;                 /* 0 when no job is assigned */
    int32_t charger_index;           /* -1 when not a charge job */
    uint32_t path_index;
    uint32_t path_count;
    uint32_t wait_steps;
    uint32_t deadlock_recoveries;
} bh_fleet_robot_info_t;

typedef struct bh_fleet_job_info {
    uint32_t job_id;
    bh_fleet_job_kind_t kind;
    bh_fleet_job_state_t state;
    bh_fleet_fault_t fault;
    uint32_t priority;
    uint32_t attempts;
    uint32_t phase;
    uint32_t picked_up;
    uint32_t assigned_slot;
    uint32_t assigned_generation;
    uint32_t pickup_x;
    uint32_t pickup_y;
    uint32_t dest_x;
    uint32_t dest_y;
    uint64_t timeout_steps;
    uint64_t created_step;
    uint64_t started_step;
    uint64_t completed_step;
} bh_fleet_job_info_t;

typedef struct bh_fleet_metrics {
    uint64_t steps;
    uint32_t jobs_submitted;
    uint32_t jobs_started;
    uint32_t jobs_completed;
    uint32_t jobs_failed;
    uint32_t jobs_interrupted;
    uint32_t jobs_reassigned;
    uint32_t missions_completed;
    uint32_t missions_failed;
    uint32_t unreachable_destinations;
    uint32_t replans;
    uint32_t blocked_routes;
    uint32_t obstacles_injected;
    uint32_t reservation_conflicts;
    uint32_t cell_reservations_created;
    uint32_t edge_reservations_created;
    uint32_t reservations_expired;
    uint32_t deadlocks_detected;
    uint32_t deadlock_recoveries;
    uint32_t deadlock_recovery_failures;
    uint32_t emergency_stops;
    uint32_t recoveries;
    uint32_t comm_loss_events;
    uint32_t low_battery_events;
    uint32_t stalled_events;
    uint32_t sensor_failure_events;
    uint32_t mission_timeouts;
    uint32_t charging_station_contention;
    uint32_t invalid_state_rejections;
    uint32_t total_moves;
    uint64_t total_wait_steps;
    uint64_t robot_idle_steps;
    uint64_t mission_completion_steps_sum;
    uint64_t coordinator_time_us;
} bh_fleet_metrics_t;

typedef struct bh_fleet_reservation {
    uint8_t active;
    bh_fleet_reservation_kind_t kind;
    uint32_t slot;
    uint32_t generation;
    uint32_t cell_x;
    uint32_t cell_y;
    uint32_t from_x;
    uint32_t from_y;
    uint32_t to_x;
    uint32_t to_y;
    uint64_t expiry_step;
} bh_fleet_reservation_t;

typedef struct bh_fleet_charger {
    uint32_t cell_x;
    uint32_t cell_y;
    int32_t occupied_by_slot;        /* -1 when free */
    uint32_t occupied_by_generation;
} bh_fleet_charger_t;

typedef struct bh_fleet_job {
    bh_fleet_job_state_t state;
    bh_fleet_job_kind_t kind;
    bh_fleet_fault_t fault;
    uint32_t id;
    uint32_t priority;
    uint32_t attempts;
    uint32_t phase;
    uint32_t picked_up;
    uint32_t pickup_x;
    uint32_t pickup_y;
    uint32_t dest_x;
    uint32_t dest_y;
    int32_t charger_index;
    int32_t assigned_slot;
    uint32_t assigned_generation;
    uint8_t has_started;
    uint8_t contention_counted;
    uint64_t timeout_steps;
    uint64_t created_step;
    uint64_t started_step;
    uint64_t completed_step;
} bh_fleet_job_t;

typedef struct bh_fleet_robot {
    uint8_t active;
    uint8_t pose_valid;
    uint8_t charging;
    uint8_t moved_this_step;
    bh_fleet_robot_status_t status;
    bh_fleet_fault_t fault;
    uint32_t generation;
    uint32_t robot_id;
    uint32_t handle;
    uint32_t cell_x;
    uint32_t cell_y;
    uint32_t leg_goal_x;
    uint32_t leg_goal_y;
    int32_t job_slot;                /* -1 when no job */
    int32_t charger_index;           /* -1 when no charger */
    bh_robot_config_t config;
    bh_robot_pose_t pose;
    bh_odometry_t odometry;
    bh_robot_twist_t twist;
    bh_nav_mission_t nav_mission;
    uint32_t path_index;
    uint32_t path_count;
    uint32_t replans_this_leg;
    uint32_t deadlock_recoveries;
    uint32_t wait_steps;
    uint32_t no_progress_steps;
    uint32_t stale_steps;
    float battery_pct;
} bh_fleet_robot_t;

typedef struct bh_fleet {
    bh_fleet_config_t config;
    bh_occupancy_grid_t *grid;
    bh_fleet_robot_t robots[BH_FLEET_MAX_ROBOTS];
    bh_fleet_job_t jobs[BH_FLEET_MAX_JOBS];
    bh_fleet_reservation_t reservations[BH_FLEET_MAX_RESERVATIONS];
    bh_fleet_charger_t chargers[BH_FLEET_MAX_CHARGERS];
    uint8_t base_cells[BH_NAV_MAX_GRID_CELLS];
    uint8_t cell_owner[BH_NAV_MAX_GRID_CELLS]; /* 0 empty, else slot + 1 */
    uint32_t charger_count;
    uint32_t next_job_id;
    uint64_t step;
    uint64_t last_now_ns;
    uint8_t has_last_now;
    uint8_t valid;
    bh_fleet_metrics_t metrics;
} bh_fleet_t;

/* Configuration and lifecycle. */
void bh_fleet_config_default(bh_fleet_config_t *config);
bh_status_t bh_fleet_init(bh_fleet_t *fleet, const bh_fleet_config_t *config,
                         bh_occupancy_grid_t *grid);
bh_status_t bh_fleet_validate(const bh_fleet_t *fleet);

/* Robot registration, lookup and removal. */
bh_status_t bh_fleet_register_robot(bh_fleet_t *fleet, uint32_t robot_id,
                                    uint32_t cell_x, uint32_t cell_y,
                                    const bh_robot_config_t *robot_config,
                                    float battery_pct, uint32_t *out_handle);
bh_status_t bh_fleet_remove_robot(bh_fleet_t *fleet, uint32_t handle);
bh_status_t bh_fleet_get_robot(const bh_fleet_t *fleet, uint32_t handle,
                               bh_fleet_robot_info_t *out);
bh_status_t bh_fleet_robot_handle_at(const bh_fleet_t *fleet, uint32_t slot,
                                     uint32_t *out_handle);
bh_status_t bh_fleet_get_robot_next_cell(const bh_fleet_t *fleet, uint32_t handle,
                                         uint32_t *cell_x, uint32_t *cell_y);
uint32_t bh_fleet_active_robot_count(const bh_fleet_t *fleet);

/* Job submission, lifecycle and inspection. */
bh_status_t bh_fleet_submit_job(bh_fleet_t *fleet, bh_fleet_job_kind_t kind,
                                uint32_t pickup_x, uint32_t pickup_y,
                                uint32_t dest_x, uint32_t dest_y,
                                uint32_t priority, uint64_t timeout_steps,
                                uint32_t *out_job_id);
bh_status_t bh_fleet_get_job(const bh_fleet_t *fleet, uint32_t job_id,
                             bh_fleet_job_info_t *out);
bh_status_t bh_fleet_cancel_job(bh_fleet_t *fleet, uint32_t job_id);

/* Pause and resume. */
bh_status_t bh_fleet_pause_robot(bh_fleet_t *fleet, uint32_t handle);
bh_status_t bh_fleet_resume_robot(bh_fleet_t *fleet, uint32_t handle);

/* Fault simulation and recovery. */
bh_status_t bh_fleet_simulate_fault(bh_fleet_t *fleet, uint32_t handle,
                                    bh_fleet_fault_t fault);
bh_status_t bh_fleet_emergency_stop(bh_fleet_t *fleet, uint32_t handle);
bh_status_t bh_fleet_recover_robot(bh_fleet_t *fleet, uint32_t handle);
bh_status_t bh_fleet_inject_obstacle(bh_fleet_t *fleet, uint32_t cell_x, uint32_t cell_y);
bh_status_t bh_fleet_clear_obstacle(bh_fleet_t *fleet, uint32_t cell_x, uint32_t cell_y);
bh_status_t bh_fleet_set_battery(bh_fleet_t *fleet, uint32_t handle, float battery_pct);

/* Simulation step. */
bh_status_t bh_fleet_step(bh_fleet_t *fleet, uint64_t now_ns);

/* Metrics and diagnostics. */
bh_status_t bh_fleet_get_metrics(const bh_fleet_t *fleet, bh_fleet_metrics_t *out);
uint32_t bh_fleet_reservation_count(const bh_fleet_t *fleet);

const char *bh_fleet_robot_status_name(bh_fleet_robot_status_t status);
const char *bh_fleet_job_kind_name(bh_fleet_job_kind_t kind);
const char *bh_fleet_job_state_name(bh_fleet_job_state_t state);
const char *bh_fleet_fault_name(bh_fleet_fault_t fault);

#endif
