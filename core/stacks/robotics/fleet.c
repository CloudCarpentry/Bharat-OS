#include "fleet.h"

#include <string.h>
#include <time.h>

#define BH_FLEET_PI 3.14159265358979323846f
#define BH_FLEET_HANDLE_SLOT_MASK 0xFFu
#define BH_FLEET_MAX_GENERATION 0x00FFFFFFu

typedef struct bh_fleet_move_req {
    uint32_t slot;
    uint32_t from_x;
    uint32_t from_y;
    uint32_t to_x;
    uint32_t to_y;
    uint32_t priority;
    uint32_t effective_priority;
    uint32_t wait_steps;
    uint8_t granted;
    uint8_t denied;
} bh_fleet_move_req_t;

static bh_status_t trigger_fault_impl(bh_fleet_t *fleet, uint32_t slot,
                                      bh_fleet_fault_t fault);

static int fleet_finite(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return (bits & 0x7f800000u) != 0x7f800000u;
}

static uint32_t make_handle(uint32_t slot, uint32_t generation)
{
    return (generation << 8) | (slot + 1u);
}

static int decode_handle(const bh_fleet_t *fleet, uint32_t handle,
                         uint32_t *slot, uint32_t *generation)
{
    uint32_t raw_slot = handle & BH_FLEET_HANDLE_SLOT_MASK;
    uint32_t gen = handle >> 8;
    if (raw_slot == 0u || gen == 0u) {
        return 0;
    }
    if (raw_slot - 1u >= fleet->config.max_robots) {
        return 0;
    }
    *slot = raw_slot - 1u;
    *generation = gen;
    return 1;
}

static bh_status_t validate_handle(const bh_fleet_t *fleet, uint32_t handle,
                                   uint32_t *out_slot)
{
    uint32_t slot;
    uint32_t generation;
    if (fleet == 0 || !fleet->valid) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!decode_handle(fleet, handle, &slot, &generation)) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!fleet->robots[slot].active) {
        return BH_ERR_NOT_FOUND;
    }
    if (fleet->robots[slot].generation != generation) {
        return BH_ERR_STALE_CAPABILITY;
    }
    if (out_slot != 0) {
        *out_slot = slot;
    }
    return BH_OK;
}

static int cell_valid(const bh_fleet_t *fleet, uint32_t x, uint32_t y)
{
    return bh_occupancy_grid_in_bounds(fleet->grid, x, y);
}

static uint32_t cell_index(const bh_fleet_t *fleet, uint32_t x, uint32_t y)
{
    return y * fleet->grid->width + x;
}

static int owner_slot_at(const bh_fleet_t *fleet, uint32_t x, uint32_t y)
{
    uint8_t value;
    if (!cell_valid(fleet, x, y)) {
        return -1;
    }
    value = fleet->cell_owner[cell_index(fleet, x, y)];
    return (value == 0u) ? -1 : (int)(value - 1u);
}

static void set_owner_at(bh_fleet_t *fleet, uint32_t x, uint32_t y, int slot)
{
    if (!cell_valid(fleet, x, y)) {
        return;
    }
    fleet->cell_owner[cell_index(fleet, x, y)] = (slot < 0) ? 0u : (uint8_t)(slot + 1);
}

static float direction_angle(int dx, int dy)
{
    if (dx > 0) {
        return 0.0f;
    }
    if (dy > 0) {
        return BH_FLEET_PI * 0.5f;
    }
    if (dx < 0) {
        return BH_FLEET_PI;
    }
    if (dy < 0) {
        return -BH_FLEET_PI * 0.5f;
    }
    return 0.0f;
}

static int robot_is_fault_status(bh_fleet_robot_status_t status)
{
    switch (status) {
    case BH_FLEET_ROBOT_DISABLED:
    case BH_FLEET_ROBOT_COMM_LOSS:
    case BH_FLEET_ROBOT_LOW_BATTERY:
    case BH_FLEET_ROBOT_STALLED:
    case BH_FLEET_ROBOT_SENSOR_FAULT:
    case BH_FLEET_ROBOT_ESTOP:
    case BH_FLEET_ROBOT_FAILED:
        return 1;
    default:
        return 0;
    }
}

static int robot_operational(bh_fleet_robot_status_t status)
{
    return status == BH_FLEET_ROBOT_IDLE ||
           status == BH_FLEET_ROBOT_ACTIVE ||
           status == BH_FLEET_ROBOT_PAUSED ||
           status == BH_FLEET_ROBOT_CHARGING;
}

static bh_fleet_job_t *robot_job(bh_fleet_t *fleet, const bh_fleet_robot_t *robot)
{
    if (robot->job_slot < 0 || (uint32_t)robot->job_slot >= fleet->config.max_jobs) {
        return 0;
    }
    return &fleet->jobs[robot->job_slot];
}

/* ------------------------------------------------------------------------- */
/* Reservations                                                              */
/* ------------------------------------------------------------------------- */

static void expire_reservations(bh_fleet_t *fleet, uint64_t cur_step)
{
    uint32_t i;
    for (i = 0u; i < fleet->config.max_reservations; i++) {
        bh_fleet_reservation_t *res = &fleet->reservations[i];
        if (res->active && res->expiry_step < cur_step) {
            res->active = 0u;
            fleet->metrics.reservations_expired++;
        }
    }
}

static int cell_reserved_by_other(const bh_fleet_t *fleet, uint32_t slot,
                                  uint32_t generation, uint32_t x, uint32_t y,
                                  uint64_t cur_step)
{
    uint32_t i;
    for (i = 0u; i < fleet->config.max_reservations; i++) {
        const bh_fleet_reservation_t *res = &fleet->reservations[i];
        if (!res->active || res->kind != BH_FLEET_RESERVATION_CELL) {
            continue;
        }
        if (res->expiry_step < cur_step) {
            continue;
        }
        if (res->slot == slot && res->generation == generation) {
            continue;
        }
        if (res->cell_x == x && res->cell_y == y) {
            return 1;
        }
    }
    return 0;
}

static int edge_reserved_by_other(const bh_fleet_t *fleet, uint32_t slot,
                                  uint32_t generation, uint32_t from_x,
                                  uint32_t from_y, uint32_t to_x, uint32_t to_y,
                                  uint64_t cur_step)
{
    uint32_t i;
    for (i = 0u; i < fleet->config.max_reservations; i++) {
        const bh_fleet_reservation_t *res = &fleet->reservations[i];
        if (!res->active || res->kind != BH_FLEET_RESERVATION_EDGE) {
            continue;
        }
        if (res->expiry_step < cur_step) {
            continue;
        }
        if (res->slot == slot && res->generation == generation) {
            continue;
        }
        if ((res->from_x == from_x && res->from_y == from_y &&
             res->to_x == to_x && res->to_y == to_y) ||
            (res->from_x == to_x && res->from_y == to_y &&
             res->to_x == from_x && res->to_y == from_y)) {
            return 1;
        }
    }
    return 0;
}

static int reserve_cell_internal(bh_fleet_t *fleet, uint32_t slot,
                                 uint32_t generation, uint32_t x, uint32_t y,
                                 uint64_t cur_step)
{
    uint32_t i;
    uint64_t expiry = cur_step + (uint64_t)fleet->config.reservation_ttl_steps;
    for (i = 0u; i < fleet->config.max_reservations; i++) {
        bh_fleet_reservation_t *res = &fleet->reservations[i];
        if (res->active && res->kind == BH_FLEET_RESERVATION_CELL &&
            res->slot == slot && res->generation == generation &&
            res->cell_x == x && res->cell_y == y) {
            res->expiry_step = expiry;
            return 1;
        }
    }
    for (i = 0u; i < fleet->config.max_reservations; i++) {
        bh_fleet_reservation_t *res = &fleet->reservations[i];
        if (!res->active) {
            memset(res, 0, sizeof(*res));
            res->active = 1u;
            res->kind = BH_FLEET_RESERVATION_CELL;
            res->slot = slot;
            res->generation = generation;
            res->cell_x = x;
            res->cell_y = y;
            res->from_x = x;
            res->from_y = y;
            res->to_x = x;
            res->to_y = y;
            res->expiry_step = expiry;
            fleet->metrics.cell_reservations_created++;
            return 1;
        }
    }
    return 0;
}

static void release_cell_reservation(bh_fleet_t *fleet, uint32_t slot,
                                     uint32_t x, uint32_t y)
{
    uint32_t i;
    for (i = 0u; i < fleet->config.max_reservations; i++) {
        bh_fleet_reservation_t *res = &fleet->reservations[i];
        if (res->active && res->kind == BH_FLEET_RESERVATION_CELL &&
            res->slot == slot && res->cell_x == x && res->cell_y == y) {
            res->active = 0u;
        }
    }
}

static int reserve_edge_internal(bh_fleet_t *fleet, uint32_t slot,
                                 uint32_t generation, uint32_t from_x,
                                 uint32_t from_y, uint32_t to_x, uint32_t to_y,
                                 uint64_t cur_step)
{
    uint32_t i;
    for (i = 0u; i < fleet->config.max_reservations; i++) {
        bh_fleet_reservation_t *res = &fleet->reservations[i];
        if (!res->active) {
            memset(res, 0, sizeof(*res));
            res->active = 1u;
            res->kind = BH_FLEET_RESERVATION_EDGE;
            res->slot = slot;
            res->generation = generation;
            res->from_x = from_x;
            res->from_y = from_y;
            res->to_x = to_x;
            res->to_y = to_y;
            res->expiry_step = cur_step; /* valid for this simulation step only */
            fleet->metrics.edge_reservations_created++;
            return 1;
        }
    }
    return 0;
}

static uint32_t count_active_reservations(const bh_fleet_t *fleet)
{
    uint32_t i;
    uint32_t count = 0u;
    for (i = 0u; i < fleet->config.max_reservations; i++) {
        if (fleet->reservations[i].active) {
            count++;
        }
    }
    return count;
}

/* ------------------------------------------------------------------------- */
/* Chargers                                                                  */
/* ------------------------------------------------------------------------- */

static void release_charger_for_robot(bh_fleet_t *fleet, uint32_t slot,
                                      uint32_t generation)
{
    uint32_t i;
    for (i = 0u; i < fleet->charger_count; i++) {
        if (fleet->chargers[i].occupied_by_slot == (int32_t)slot &&
            fleet->chargers[i].occupied_by_generation == generation) {
            fleet->chargers[i].occupied_by_slot = -1;
            fleet->chargers[i].occupied_by_generation = 0u;
        }
    }
}

static int charger_for_cell(const bh_fleet_t *fleet, uint32_t x, uint32_t y)
{
    uint32_t i;
    for (i = 0u; i < fleet->charger_count; i++) {
        if (fleet->chargers[i].cell_x == x && fleet->chargers[i].cell_y == y) {
            return (int)i;
        }
    }
    return -1;
}

/* ------------------------------------------------------------------------- */
/* Robot helpers                                                             */
/* ------------------------------------------------------------------------- */

static void robot_clear_path(bh_fleet_robot_t *robot)
{
    robot->path_index = 0u;
    robot->path_count = 0u;
    robot->leg_goal_x = 0u;
    robot->leg_goal_y = 0u;
}

static void robot_set_cell_pose(bh_fleet_t *fleet, bh_fleet_robot_t *robot,
                                uint32_t cell_x, uint32_t cell_y, float theta,
                                uint64_t now_ns)
{
    float x_m;
    float y_m;
    (void)bh_occupancy_grid_cell_to_world(fleet->grid, cell_x, cell_y, &x_m, &y_m);
    robot->pose.x_m = x_m;
    robot->pose.y_m = y_m;
    robot->pose.theta_rad = theta;
    robot->pose.heading_rad = theta;
    robot->pose.linear_velocity_mps = 0.0f;
    robot->pose.angular_velocity_radps = 0.0f;
    robot->pose.vx_mps = 0.0f;
    robot->pose.omega_radps = 0.0f;
    robot->pose.timestamp_ns = now_ns;
    robot->pose.timestamp = now_ns;
    robot->pose.time_ns = now_ns;
    robot->pose.valid = robot->pose_valid;
    robot->pose.estimation_valid = robot->pose_valid;
}

static void robot_sync_odometry(bh_fleet_t *fleet, bh_fleet_robot_t *robot,
                                float distance_m, uint64_t now_ns)
{
    bh_status_t status;
    if (!robot->active) {
        return;
    }
    robot->odometry.pose.theta_rad = robot->pose.theta_rad;
    robot->odometry.pose.heading_rad = robot->pose.theta_rad;
    status = bh_odometry_update_distances(&robot->odometry, distance_m, distance_m,
                                          now_ns);
    if (status != BH_OK) {
        (void)bh_odometry_init(&robot->odometry, &robot->config, &robot->pose);
    } else {
        /* The simulator is grid-snapped; keep pose and odometry synchronized. */
        robot->odometry.pose.x_m = robot->pose.x_m;
        robot->odometry.pose.y_m = robot->pose.y_m;
        robot->odometry.pose.theta_rad = robot->pose.theta_rad;
        robot->odometry.pose.heading_rad = robot->pose.heading_rad;
    }
    (void)fleet;
}

static void robot_stop_twist(bh_fleet_robot_t *robot)
{
    robot->twist.linear_mps = 0.0f;
    robot->twist.angular_radps = 0.0f;
    robot->twist.left_wheel_velocity_mps = 0.0f;
    robot->twist.right_wheel_velocity_mps = 0.0f;
    robot->pose.linear_velocity_mps = 0.0f;
    robot->pose.vx_mps = 0.0f;
    robot->pose.angular_velocity_radps = 0.0f;
    robot->pose.omega_radps = 0.0f;
}

static int robot_next_cell(const bh_fleet_t *fleet, const bh_fleet_robot_t *robot,
                           uint32_t *next_x, uint32_t *next_y)
{
    const bh_nav_path_t *path = &robot->nav_mission.current_path;
    if (robot->path_count == 0u || robot->path_index + 1u >= robot->path_count) {
        return 0;
    }
    if (robot->path_index + 1u >= path->count) {
        return 0;
    }
    *next_x = path->points[robot->path_index + 1u].grid_x;
    *next_y = path->points[robot->path_index + 1u].grid_y;
    if (!cell_valid(fleet, *next_x, *next_y)) {
        return 0;
    }
    return 1;
}

static int path_ahead_collides(const bh_fleet_t *fleet, const bh_fleet_robot_t *robot)
{
    const bh_nav_path_t *path = &robot->nav_mission.current_path;
    uint32_t i;
    if (robot->path_count == 0u || robot->path_count != path->count) {
        return 1;
    }
    for (i = robot->path_index; i < robot->path_count; i++) {
        uint32_t x = path->points[i].grid_x;
        uint32_t y = path->points[i].grid_y;
        if (!cell_valid(fleet, x, y)) {
            return 1;
        }
        if (fleet->grid->cells[cell_index(fleet, x, y)] == BH_NAV_CELL_OCCUPIED) {
            return 1;
        }
    }
    return 0;
}

static bh_status_t plan_robot_leg(bh_fleet_t *fleet, uint32_t slot,
                                  uint32_t goal_x, uint32_t goal_y,
                                  uint64_t now_ns)
{
    bh_fleet_robot_t *robot = &fleet->robots[slot];
    float start_x_m;
    float start_y_m;
    float goal_x_m;
    float goal_y_m;
    bh_status_t status;
    const bh_nav_path_t *path;

    if (!cell_valid(fleet, robot->cell_x, robot->cell_y) ||
        !cell_valid(fleet, goal_x, goal_y)) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    (void)bh_occupancy_grid_cell_to_world(fleet->grid, robot->cell_x,
                                          robot->cell_y, &start_x_m, &start_y_m);
    (void)bh_occupancy_grid_cell_to_world(fleet->grid, goal_x, goal_y,
                                          &goal_x_m, &goal_y_m);
    status = bh_nav_mission_init(&robot->nav_mission, fleet->grid, &robot->config,
                                 fleet->config.max_replans);
    if (status != BH_OK) {
        robot_clear_path(robot);
        return status;
    }
    status = bh_nav_mission_start(&robot->nav_mission, start_x_m, start_y_m,
                                  goal_x_m, goal_y_m, now_ns);
    if (status != BH_OK) {
        robot_clear_path(robot);
        return status;
    }
    path = &robot->nav_mission.current_path;
    if (!path->valid || path->count == 0u || path->count > BH_NAV_MAX_PATH) {
        robot_clear_path(robot);
        return BH_ERR_FAULT;
    }
    if (path->points[0].grid_x != robot->cell_x ||
        path->points[0].grid_y != robot->cell_y) {
        robot_clear_path(robot);
        return BH_ERR_FAULT;
    }
    robot->path_index = 0u;
    robot->path_count = path->count;
    robot->leg_goal_x = goal_x;
    robot->leg_goal_y = goal_y;
    return BH_OK;
}

static void job_leg_target(const bh_fleet_t *fleet, const bh_fleet_job_t *job,
                           uint32_t *goal_x, uint32_t *goal_y)
{
    switch (job->kind) {
    case BH_FLEET_JOB_CHARGE:
        if (job->charger_index >= 0 && (uint32_t)job->charger_index < fleet->charger_count) {
            *goal_x = fleet->chargers[job->charger_index].cell_x;
            *goal_y = fleet->chargers[job->charger_index].cell_y;
        } else {
            *goal_x = job->dest_x;
            *goal_y = job->dest_y;
        }
        break;
    case BH_FLEET_JOB_DELIVERY:
        if (job->phase == 0u) {
            *goal_x = job->pickup_x;
            *goal_y = job->pickup_y;
        } else {
            *goal_x = job->dest_x;
            *goal_y = job->dest_y;
        }
        break;
    case BH_FLEET_JOB_PICKUP:
        *goal_x = job->pickup_x;
        *goal_y = job->pickup_y;
        break;
    case BH_FLEET_JOB_MOVE:
    case BH_FLEET_JOB_PARK:
    default:
        *goal_x = job->dest_x;
        *goal_y = job->dest_y;
        break;
    }
}

static void release_charger_for_job(bh_fleet_t *fleet, uint32_t slot,
                                    bh_fleet_job_t *job)
{
    if (job->kind == BH_FLEET_JOB_CHARGE && job->charger_index >= 0 &&
        (uint32_t)job->charger_index < fleet->charger_count &&
        slot < fleet->config.max_robots) {
        bh_fleet_charger_t *charger = &fleet->chargers[job->charger_index];
        if (charger->occupied_by_slot == (int32_t)slot &&
            charger->occupied_by_generation == fleet->robots[slot].generation) {
            charger->occupied_by_slot = -1;
            charger->occupied_by_generation = 0u;
        }
    }
}

static void complete_job(bh_fleet_t *fleet, uint32_t job_index, int32_t slot)
{
    bh_fleet_job_t *job;
    if (job_index >= fleet->config.max_jobs) {
        return;
    }
    job = &fleet->jobs[job_index];
    if (job->state != BH_FLEET_JOB_ACTIVE && job->state != BH_FLEET_JOB_PAUSED) {
        return;
    }
    if (job->kind == BH_FLEET_JOB_CHARGE && slot >= 0) {
        release_charger_for_job(fleet, (uint32_t)slot, job);
    }
    job->state = BH_FLEET_JOB_COMPLETED;
    job->fault = BH_FLEET_FAULT_NONE;
    job->completed_step = fleet->step;
    job->assigned_slot = -1;
    job->assigned_generation = 0u;
    fleet->metrics.jobs_completed++;
    fleet->metrics.missions_completed++;
    if (job->has_started && fleet->step >= job->started_step) {
        fleet->metrics.mission_completion_steps_sum += fleet->step - job->started_step;
    }
    if (slot >= 0) {
        bh_fleet_robot_t *robot = &fleet->robots[slot];
        robot->job_slot = -1;
        robot->charger_index = -1;
        robot->charging = 0u;
        robot_clear_path(robot);
        robot->replans_this_leg = 0u;
        robot->deadlock_recoveries = 0u;
        robot->wait_steps = 0u;
        robot->no_progress_steps = 0u;
        (void)bh_nav_mission_cancel(&robot->nav_mission);
        if (!robot_is_fault_status(robot->status)) {
            robot->status = BH_FLEET_ROBOT_IDLE;
        }
        robot_stop_twist(robot);
    }
}

static void fail_job(bh_fleet_t *fleet, uint32_t job_index, int32_t slot,
                     bh_fleet_fault_t fault, int robot_failed)
{
    bh_fleet_job_t *job;
    if (job_index >= fleet->config.max_jobs) {
        return;
    }
    job = &fleet->jobs[job_index];
    if (job->state != BH_FLEET_JOB_ACTIVE && job->state != BH_FLEET_JOB_PAUSED) {
        return;
    }
    if (job->kind == BH_FLEET_JOB_CHARGE && slot >= 0) {
        release_charger_for_job(fleet, (uint32_t)slot, job);
    }
    job->state = BH_FLEET_JOB_FAILED;
    job->fault = fault;
    job->completed_step = fleet->step;
    job->assigned_slot = -1;
    job->assigned_generation = 0u;
    fleet->metrics.jobs_failed++;
    fleet->metrics.missions_failed++;
    if (slot >= 0) {
        bh_fleet_robot_t *robot = &fleet->robots[slot];
        robot->job_slot = -1;
        robot->charger_index = -1;
        robot->charging = 0u;
        robot_clear_path(robot);
        robot->replans_this_leg = 0u;
        robot->deadlock_recoveries = 0u;
        robot->wait_steps = 0u;
        robot->no_progress_steps = 0u;
        (void)bh_nav_mission_cancel(&robot->nav_mission);
        if (robot_failed) {
            robot->status = BH_FLEET_ROBOT_FAILED;
            robot->fault = fault;
            robot->pose_valid = 0u;
        } else if (!robot_is_fault_status(robot->status)) {
            robot->status = BH_FLEET_ROBOT_IDLE;
        }
        robot_stop_twist(robot);
    }
}

static void interrupt_robot_job(bh_fleet_t *fleet, uint32_t slot,
                                bh_fleet_fault_t fault)
{
    bh_fleet_robot_t *robot = &fleet->robots[slot];
    bh_fleet_job_t *job;
    if (robot->job_slot < 0) {
        return;
    }
    job = robot_job(fleet, robot);
    if (job == 0) {
        robot->job_slot = -1;
        return;
    }
    if (job->state != BH_FLEET_JOB_ACTIVE && job->state != BH_FLEET_JOB_PAUSED) {
        robot->job_slot = -1;
        return;
    }
    release_charger_for_job(fleet, slot, job);
    (void)bh_nav_mission_cancel(&robot->nav_mission);
    robot->charging = 0u;
    robot->charger_index = -1;
    robot_clear_path(robot);
    robot->job_slot = -1;
    robot->replans_this_leg = 0u;
    robot->deadlock_recoveries = 0u;
    robot->wait_steps = 0u;
    robot->no_progress_steps = 0u;
    job->assigned_slot = -1;
    job->assigned_generation = 0u;
    if (job->attempts + 1u >= fleet->config.max_mission_attempts) {
        job->state = BH_FLEET_JOB_FAILED;
        job->fault = fault;
        job->completed_step = fleet->step;
        fleet->metrics.jobs_failed++;
        fleet->metrics.missions_failed++;
    } else {
        job->attempts++;
        job->state = BH_FLEET_JOB_QUEUED;
        job->fault = BH_FLEET_FAULT_NONE;
        job->phase = 0u;
        job->picked_up = 0u;
        job->contention_counted = 0u;
        fleet->metrics.jobs_interrupted++;
    }
    robot_stop_twist(robot);
}

static void cancel_job_internal(bh_fleet_t *fleet, uint32_t job_index)
{
    bh_fleet_job_t *job = &fleet->jobs[job_index];
    uint32_t slot;
    if (job->state == BH_FLEET_JOB_FREE ||
        job->state == BH_FLEET_JOB_COMPLETED ||
        job->state == BH_FLEET_JOB_FAILED ||
        job->state == BH_FLEET_JOB_CANCELLED) {
        return;
    }
    if (job->assigned_slot >= 0 && (uint32_t)job->assigned_slot < fleet->config.max_robots) {
        slot = (uint32_t)job->assigned_slot;
        if (fleet->robots[slot].job_slot == (int32_t)job_index) {
            bh_fleet_robot_t *robot = &fleet->robots[slot];
            release_charger_for_job(fleet, slot, job);
            (void)bh_nav_mission_cancel(&robot->nav_mission);
            robot->job_slot = -1;
            robot->charger_index = -1;
            robot->charging = 0u;
            robot_clear_path(robot);
            robot->replans_this_leg = 0u;
            robot->deadlock_recoveries = 0u;
            robot->wait_steps = 0u;
            robot->no_progress_steps = 0u;
            if (!robot_is_fault_status(robot->status)) {
                robot->status = BH_FLEET_ROBOT_IDLE;
            }
            robot_stop_twist(robot);
        }
    }
    job->state = BH_FLEET_JOB_CANCELLED;
    job->fault = BH_FLEET_FAULT_NONE;
    job->completed_step = fleet->step;
    job->assigned_slot = -1;
    job->assigned_generation = 0u;
}

/* ------------------------------------------------------------------------- */
/* Job scheduling                                                            */
/* ------------------------------------------------------------------------- */

static void schedule_jobs(bh_fleet_t *fleet, uint64_t now_ns)
{
    uint32_t skip_mask = 0u;
    uint32_t guard = 0u;
    while (guard++ <= fleet->config.max_jobs) {
        int best = -1;
        uint32_t best_priority = 0u;
        uint32_t best_id = 0u;
        uint32_t i;
        int best_robot = -1;
        bh_fleet_job_t *job;
        bh_fleet_robot_t *robot;
        uint32_t goal_x;
        uint32_t goal_y;
        bh_status_t status;
        int32_t job_index;

        for (i = 0u; i < fleet->config.max_jobs; i++) {
            bh_fleet_job_t *candidate = &fleet->jobs[i];
            if (candidate->state != BH_FLEET_JOB_QUEUED) {
                continue;
            }
            if ((skip_mask & (1u << i)) != 0u) {
                continue;
            }
            if (best < 0 || candidate->priority > best_priority ||
                (candidate->priority == best_priority && candidate->id < best_id)) {
                best = (int)i;
                best_priority = candidate->priority;
                best_id = candidate->id;
            }
        }
        if (best < 0) {
            break;
        }
        job = &fleet->jobs[best];

        if (job->kind == BH_FLEET_JOB_CHARGE) {
            if (job->charger_index < 0 ||
                (uint32_t)job->charger_index >= fleet->charger_count) {
                job->state = BH_FLEET_JOB_FAILED;
                job->fault = BH_FLEET_FAULT_UNREACHABLE;
                job->completed_step = fleet->step;
                fleet->metrics.jobs_failed++;
                fleet->metrics.missions_failed++;
                continue;
            }
            if (fleet->chargers[job->charger_index].occupied_by_slot >= 0) {
                if (!job->contention_counted) {
                    job->contention_counted = 1u;
                    fleet->metrics.charging_station_contention++;
                }
                skip_mask |= (1u << best);
                continue;
            }
        }

        job_leg_target(fleet, job, &goal_x, &goal_y);
        for (i = 0u; i < fleet->config.max_robots; i++) {
            bh_fleet_robot_t *candidate = &fleet->robots[i];
            if (!candidate->active || candidate->status != BH_FLEET_ROBOT_IDLE ||
                candidate->job_slot >= 0 || !candidate->pose_valid) {
                continue;
            }
            best_robot = (int)i;
            break;
        }
        if (best_robot < 0) {
            break;
        }
        robot = &fleet->robots[best_robot];
        job_index = best;
        job->assigned_slot = best_robot;
        job->assigned_generation = robot->generation;
        job->state = BH_FLEET_JOB_ACTIVE;
        robot->job_slot = job_index;
        robot->charger_index = (job->kind == BH_FLEET_JOB_CHARGE) ? job->charger_index : -1;
        robot->replans_this_leg = 0u;
        robot->deadlock_recoveries = 0u;
        robot->wait_steps = 0u;
        robot->no_progress_steps = 0u;
        robot->stale_steps = 0u;
        robot->charging = 0u;
        robot->moved_this_step = 0u;
        robot_clear_path(robot);
        if (job->kind == BH_FLEET_JOB_CHARGE) {
            bh_fleet_charger_t *charger = &fleet->chargers[job->charger_index];
            charger->occupied_by_slot = best_robot;
            charger->occupied_by_generation = robot->generation;
        }
        status = plan_robot_leg(fleet, (uint32_t)best_robot, goal_x, goal_y, now_ns);
        if (status != BH_OK) {
            if (job->kind == BH_FLEET_JOB_CHARGE) {
                release_charger_for_job(fleet, (uint32_t)best_robot, job);
            }
            job->state = BH_FLEET_JOB_FAILED;
            job->fault = (status == BH_ERR_NOT_FOUND) ? BH_FLEET_FAULT_UNREACHABLE
                                                      : BH_FLEET_FAULT_UNREACHABLE;
            job->completed_step = fleet->step;
            job->assigned_slot = -1;
            job->assigned_generation = 0u;
            fleet->metrics.jobs_failed++;
            fleet->metrics.missions_failed++;
            fleet->metrics.unreachable_destinations++;
            robot->job_slot = -1;
            robot->charger_index = -1;
            robot->status = BH_FLEET_ROBOT_IDLE;
            robot_clear_path(robot);
            continue;
        }
        if (!job->has_started) {
            job->has_started = 1u;
            job->started_step = fleet->step;
            fleet->metrics.jobs_started++;
        }
        if (job->attempts > 0u) {
            fleet->metrics.jobs_reassigned++;
        }
        robot->status = BH_FLEET_ROBOT_ACTIVE;
        robot->fault = BH_FLEET_FAULT_NONE;
        robot->pose_valid = 1u;
        robot->pose.valid = 1u;
        robot->pose.estimation_valid = 1u;
    }
}

static void handle_blocked_route(bh_fleet_t *fleet, uint32_t slot, uint64_t now_ns)
{
    bh_fleet_robot_t *robot = &fleet->robots[slot];
    int32_t job_index = robot->job_slot;
    bh_status_t status;

    fleet->metrics.blocked_routes++;
    if (robot->replans_this_leg >= fleet->config.max_replans) {
        if (job_index >= 0) {
            fail_job(fleet, (uint32_t)job_index, (int32_t)slot,
                     BH_FLEET_FAULT_BLOCKED_ROUTE, 0);
        }
        return;
    }
    robot->replans_this_leg++;
    fleet->metrics.replans++;
    status = plan_robot_leg(fleet, slot, robot->leg_goal_x, robot->leg_goal_y, now_ns);
    if (status != BH_OK) {
        if (status == BH_ERR_NOT_FOUND) {
            fleet->metrics.unreachable_destinations++;
        }
        if (job_index >= 0) {
            fail_job(fleet, (uint32_t)job_index, (int32_t)slot,
                     BH_FLEET_FAULT_BLOCKED_ROUTE, 0);
        }
    }
}

static void process_arrival(bh_fleet_t *fleet, uint32_t slot, uint64_t now_ns)
{
    bh_fleet_robot_t *robot = &fleet->robots[slot];
    uint32_t guard;
    for (guard = 0u; guard < 3u; guard++) {
        bh_fleet_job_t *job;
        int32_t job_index;
        if (robot->status != BH_FLEET_ROBOT_ACTIVE || robot->job_slot < 0) {
            return;
        }
        job = robot_job(fleet, robot);
        if (job == 0) {
            return;
        }
        if (robot->cell_x != robot->leg_goal_x || robot->cell_y != robot->leg_goal_y) {
            return;
        }
        job_index = robot->job_slot;
        switch (job->kind) {
        case BH_FLEET_JOB_DELIVERY:
            if (job->phase == 0u) {
                bh_status_t status;
                job->phase = 1u;
                job->picked_up = 1u;
                robot->replans_this_leg = 0u;
                robot->deadlock_recoveries = 0u;
                status = plan_robot_leg(fleet, slot, job->dest_x, job->dest_y, now_ns);
                if (status != BH_OK) {
                    fleet->metrics.unreachable_destinations++;
                    fail_job(fleet, (uint32_t)job_index, (int32_t)slot,
                             BH_FLEET_FAULT_UNREACHABLE, 0);
                    return;
                }
                continue;
            }
            complete_job(fleet, (uint32_t)job_index, (int32_t)slot);
            return;
        case BH_FLEET_JOB_PICKUP:
        case BH_FLEET_JOB_MOVE:
        case BH_FLEET_JOB_PARK:
            complete_job(fleet, (uint32_t)job_index, (int32_t)slot);
            return;
        case BH_FLEET_JOB_CHARGE:
            if (!robot->charging) {
                robot->charging = 1u;
                robot->status = BH_FLEET_ROBOT_CHARGING;
            }
            return;
        default:
            complete_job(fleet, (uint32_t)job_index, (int32_t)slot);
            return;
        }
    }
}

static void resolve_deadlock_victim(bh_fleet_t *fleet, uint32_t slot,
                                    uint64_t now_ns)
{
    bh_fleet_robot_t *robot = &fleet->robots[slot];
    int32_t job_index = robot->job_slot;
    uint32_t candidates_x[5];
    uint32_t candidates_y[5];
    uint32_t candidate_count = 0u;
    uint32_t chosen = 0u;
    uint32_t i;
    uint32_t new_x = 0u;
    uint32_t new_y = 0u;
    int found = 0;
    const bh_nav_path_t *path = &robot->nav_mission.current_path;
    int static_dx[4] = { 1, -1, 0, 0 };
    int static_dy[4] = { 0, 0, 1, -1 };

    if (job_index < 0) {
        return;
    }
    if (robot->deadlock_recoveries >= fleet->config.max_deadlock_recoveries) {
        fleet->metrics.deadlock_recovery_failures++;
        fail_job(fleet, (uint32_t)job_index, (int32_t)slot,
                 BH_FLEET_FAULT_DEADLOCK, 1);
        return;
    }
    if (robot->path_index > 0u && robot->path_count == path->count &&
        robot->path_index - 1u < path->count) {
        candidates_x[candidate_count] = path->points[robot->path_index - 1u].grid_x;
        candidates_y[candidate_count] = path->points[robot->path_index - 1u].grid_y;
        candidate_count++;
    }
    for (i = 0u; i < 4u; i++) {
        int nx = (int)robot->cell_x + static_dx[i];
        int ny = (int)robot->cell_y + static_dy[i];
        if (nx < 0 || ny < 0) {
            continue;
        }
        candidates_x[candidate_count] = (uint32_t)nx;
        candidates_y[candidate_count] = (uint32_t)ny;
        candidate_count++;
    }
    for (i = 0u; i < candidate_count; i++) {
        uint32_t cx = candidates_x[i];
        uint32_t cy = candidates_y[i];
        if (!cell_valid(fleet, cx, cy)) {
            continue;
        }
        if (fleet->grid->cells[cell_index(fleet, cx, cy)] == BH_NAV_CELL_OCCUPIED) {
            continue;
        }
        if (owner_slot_at(fleet, cx, cy) >= 0) {
            continue;
        }
        if (cell_reserved_by_other(fleet, slot, robot->generation, cx, cy,
                                   fleet->step)) {
            continue;
        }
        new_x = cx;
        new_y = cy;
        found = 1;
        chosen = i;
        break;
    }
    (void)chosen;
    if (!found) {
        fleet->metrics.deadlock_recovery_failures++;
        fail_job(fleet, (uint32_t)job_index, (int32_t)slot,
                 BH_FLEET_FAULT_DEADLOCK, 1);
        return;
    }
    {
        int dx = (int)new_x - (int)robot->cell_x;
        int dy = (int)new_y - (int)robot->cell_y;
        set_owner_at(fleet, robot->cell_x, robot->cell_y, -1);
        release_cell_reservation(fleet, slot, robot->cell_x, robot->cell_y);
        set_owner_at(fleet, new_x, new_y, (int)slot);
        robot->cell_x = new_x;
        robot->cell_y = new_y;
        robot->moved_this_step = 1u;
        robot_set_cell_pose(fleet, robot, new_x, new_y,
                            direction_angle(dx, dy), now_ns);
        robot->battery_pct -= fleet->config.battery_drain_per_move;
        if (robot->battery_pct < 0.0f) {
            robot->battery_pct = 0.0f;
        }
        robot->deadlock_recoveries++;
        robot->wait_steps = 0u;
        robot->no_progress_steps = 0u;
        fleet->metrics.deadlock_recoveries++;
        fleet->metrics.replans++;
        if (plan_robot_leg(fleet, slot, robot->leg_goal_x, robot->leg_goal_y,
                           now_ns) != BH_OK) {
            fleet->metrics.deadlock_recovery_failures++;
            fail_job(fleet, (uint32_t)job_index, (int32_t)slot,
                     BH_FLEET_FAULT_DEADLOCK, 1);
        }
    }
}

static int find_deadlock_cycle(const bh_fleet_t *fleet,
                               const int32_t *wait_for, int32_t *cycle,
                               uint32_t *cycle_count)
{
    uint32_t start;
    for (start = 0u; start < fleet->config.max_robots; start++) {
        int32_t path[BH_FLEET_MAX_ROBOTS];
        uint32_t path_len = 0u;
        int32_t node = (int32_t)start;
        uint32_t steps = 0u;
        if (wait_for[start] < 0) {
            continue;
        }
        while (node >= 0 && (uint32_t)node < fleet->config.max_robots &&
               steps <= fleet->config.max_robots) {
            uint32_t i;
            int found_pos = -1;
            for (i = 0u; i < path_len; i++) {
                if (path[i] == node) {
                    found_pos = (int)i;
                    break;
                }
            }
            if (found_pos >= 0) {
                uint32_t count = 0u;
                for (i = (uint32_t)found_pos; i < path_len; i++) {
                    cycle[count++] = path[i];
                }
                *cycle_count = count;
                return 1;
            }
            if (path_len < BH_FLEET_MAX_ROBOTS) {
                path[path_len++] = node;
            }
            node = wait_for[node];
            steps++;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Public configuration and lifecycle                                        */
/* ------------------------------------------------------------------------- */

void bh_fleet_config_default(bh_fleet_config_t *config)
{
    if (config == 0) {
        return;
    }
    memset(config, 0, sizeof(*config));
    config->max_robots = 8u;
    config->max_jobs = 16u;
    config->max_reservations = 64u;
    config->max_replans = 4u;
    config->max_deadlock_recoveries = 4u;
    config->max_mission_attempts = 3u;
    config->max_stall_steps = 120u;
    config->stale_state_steps = 20u;
    config->default_timeout_steps = 5000u;
    config->reservation_ttl_steps = 2u;
    config->fairness_interval_steps = 3u;
    config->fairness_max_boost = 8u;
    config->robot_radius_m = 0.15f;
    config->battery_drain_per_move = 0.01f;
    config->charge_rate_per_step = 2.0f;
    config->low_battery_threshold = 5.0f;
    config->charge_target_pct = 100.0f;
    config->charger_count = 0u;
    config->step_interval_ns = 100000000ull;
    config->seed = 1u;
}

static bh_status_t validate_config(const bh_fleet_config_t *config,
                                   const bh_occupancy_grid_t *grid)
{
    uint32_t i;
    uint32_t j;
    if (config == 0 || grid == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (bh_occupancy_grid_validate(grid) != BH_OK) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (config->max_robots < 1u || config->max_robots > BH_FLEET_MAX_ROBOTS) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (config->max_jobs < 1u || config->max_jobs > BH_FLEET_MAX_JOBS) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (config->max_reservations < config->max_robots * 2u ||
        config->max_reservations > BH_FLEET_MAX_RESERVATIONS) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (config->max_replans < 1u || config->max_replans > 64u ||
        config->max_deadlock_recoveries > 32u ||
        config->max_mission_attempts < 1u || config->max_mission_attempts > 8u ||
        config->max_stall_steps < 1u || config->stale_state_steps < 1u) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (config->reservation_ttl_steps < 1u || config->reservation_ttl_steps > 64u ||
        config->fairness_interval_steps < 1u || config->fairness_max_boost > 64u) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!fleet_finite(config->robot_radius_m) || config->robot_radius_m <= 0.0f ||
        (config->robot_radius_m * 2.0f) > grid->cell_size_m + 1e-4f) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!fleet_finite(config->battery_drain_per_move) ||
        config->battery_drain_per_move < 0.0f ||
        !fleet_finite(config->charge_rate_per_step) ||
        config->charge_rate_per_step <= 0.0f ||
        !fleet_finite(config->low_battery_threshold) ||
        config->low_battery_threshold < 0.0f ||
        config->low_battery_threshold > 100.0f ||
        !fleet_finite(config->charge_target_pct) ||
        config->charge_target_pct <= config->low_battery_threshold ||
        config->charge_target_pct > 100.0f) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (config->step_interval_ns == 0u ||
        config->step_interval_ns > 1000000000ull) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (config->charger_count > BH_FLEET_MAX_CHARGERS) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    for (i = 0u; i < config->charger_count; i++) {
        uint32_t x = config->charger_x[i];
        uint32_t y = config->charger_y[i];
        if (x >= grid->width || y >= grid->height) {
            return BH_ERR_INVALID_ARGUMENT;
        }
        if (grid->cells[y * grid->width + x] == BH_NAV_CELL_OCCUPIED) {
            return BH_ERR_INVALID_ARGUMENT;
        }
        for (j = 0u; j < i; j++) {
            if (config->charger_x[j] == x && config->charger_y[j] == y) {
                return BH_ERR_INVALID_ARGUMENT;
            }
        }
    }
    return BH_OK;
}

bh_status_t bh_fleet_init(bh_fleet_t *fleet, const bh_fleet_config_t *config,
                          bh_occupancy_grid_t *grid)
{
    bh_fleet_config_t cfg;
    uint32_t i;
    bh_status_t status;
    if (fleet == 0 || grid == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (config != 0) {
        cfg = *config;
    } else {
        bh_fleet_config_default(&cfg);
    }
    status = validate_config(&cfg, grid);
    if (status != BH_OK) {
        return status;
    }
    memset(fleet, 0, sizeof(*fleet));
    fleet->config = cfg;
    fleet->grid = grid;
    fleet->charger_count = cfg.charger_count;
    fleet->next_job_id = 1u;
    fleet->valid = 1u;
    memcpy(fleet->base_cells, grid->cells,
           (size_t)grid->width * (size_t)grid->height);
    for (i = 0u; i < cfg.charger_count; i++) {
        fleet->chargers[i].cell_x = cfg.charger_x[i];
        fleet->chargers[i].cell_y = cfg.charger_y[i];
        fleet->chargers[i].occupied_by_slot = -1;
        fleet->chargers[i].occupied_by_generation = 0u;
    }
    for (i = 0u; i < BH_FLEET_MAX_ROBOTS; i++) {
        fleet->robots[i].job_slot = -1;
        fleet->robots[i].charger_index = -1;
    }
    return BH_OK;
}

bh_status_t bh_fleet_validate(const bh_fleet_t *fleet)
{
    if (fleet == 0 || !fleet->valid || fleet->grid == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    return validate_config(&fleet->config, fleet->grid);
}

/* ------------------------------------------------------------------------- */
/* Public robot API                                                          */
/* ------------------------------------------------------------------------- */

bh_status_t bh_fleet_register_robot(bh_fleet_t *fleet, uint32_t robot_id,
                                    uint32_t cell_x, uint32_t cell_y,
                                    const bh_robot_config_t *robot_config,
                                    float battery_pct, uint32_t *out_handle)
{
    uint32_t slot;
    uint32_t i;
    uint32_t active_count = 0u;
    int free_slot = -1;
    bh_robot_config_t cfg;
    bh_fleet_robot_t *robot;
    bh_robot_pose_t pose;
    uint32_t generation;

    if (fleet == 0 || !fleet->valid || out_handle == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!fleet_finite(battery_pct) || battery_pct < 0.0f || battery_pct > 100.0f) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!cell_valid(fleet, cell_x, cell_y)) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (fleet->grid->cells[cell_index(fleet, cell_x, cell_y)] == BH_NAV_CELL_OCCUPIED) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (owner_slot_at(fleet, cell_x, cell_y) >= 0) {
        return BH_ERR_BAD_STATE;
    }
    for (i = 0u; i < fleet->config.max_robots; i++) {
        bh_fleet_robot_t *candidate = &fleet->robots[i];
        if (!candidate->active) {
            if (free_slot < 0) {
                free_slot = (int)i;
            }
            continue;
        }
        active_count++;
        if (candidate->robot_id == robot_id) {
            return BH_ERR_BAD_STATE;
        }
    }
    if (active_count >= fleet->config.max_robots || free_slot < 0) {
        return BH_ERR_OVERFLOW;
    }
    if (robot_config != 0) {
        cfg = *robot_config;
    } else {
        (void)bh_robot_config_default(&cfg);
    }
    if (bh_robot_config_validate(&cfg) != BH_OK) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    slot = (uint32_t)free_slot;
    robot = &fleet->robots[slot];
    generation = robot->generation + 1u;
    if (generation == 0u || generation > BH_FLEET_MAX_GENERATION) {
        return BH_ERR_OVERFLOW;
    }
    robot->active = 1u;
    robot->generation = generation;
    robot->robot_id = robot_id;
    robot->handle = make_handle(slot, generation);
    robot->cell_x = cell_x;
    robot->cell_y = cell_y;
    robot->status = BH_FLEET_ROBOT_IDLE;
    robot->fault = BH_FLEET_FAULT_NONE;
    robot->pose_valid = 1u;
    robot->charging = 0u;
    robot->moved_this_step = 0u;
    robot->job_slot = -1;
    robot->charger_index = -1;
    robot->config = cfg;
    robot->battery_pct = battery_pct;
    robot->path_index = 0u;
    robot->path_count = 0u;
    robot->leg_goal_x = 0u;
    robot->leg_goal_y = 0u;
    robot->replans_this_leg = 0u;
    robot->deadlock_recoveries = 0u;
    robot->wait_steps = 0u;
    robot->no_progress_steps = 0u;
    robot->stale_steps = 0u;
    robot_stop_twist(robot);
    memset(&pose, 0, sizeof(pose));
    pose.valid = 1u;
    pose.estimation_valid = 1u;
    robot->pose = pose;
    robot_set_cell_pose(fleet, robot, cell_x, cell_y, 0.0f, fleet->last_now_ns);
    (void)bh_odometry_init(&robot->odometry, &robot->config, &robot->pose);
    set_owner_at(fleet, cell_x, cell_y, (int)slot);
    (void)reserve_cell_internal(fleet, slot, generation, cell_x, cell_y,
                                fleet->step);
    *out_handle = robot->handle;
    return BH_OK;
}

bh_status_t bh_fleet_remove_robot(bh_fleet_t *fleet, uint32_t handle)
{
    uint32_t slot;
    bh_fleet_robot_t *robot;
    bh_status_t status = validate_handle(fleet, handle, &slot);
    if (status != BH_OK) {
        return status;
    }
    robot = &fleet->robots[slot];
    if (robot->job_slot >= 0) {
        interrupt_robot_job(fleet, slot, BH_FLEET_FAULT_ROBOT_REMOVED);
    }
    release_charger_for_robot(fleet, slot, robot->generation);
    set_owner_at(fleet, robot->cell_x, robot->cell_y, -1);
    release_cell_reservation(fleet, slot, robot->cell_x, robot->cell_y);
    robot_clear_path(robot);
    robot->active = 0u;
    robot->pose_valid = 0u;
    robot->charging = 0u;
    robot->handle = 0u;
    robot->status = BH_FLEET_ROBOT_DISABLED;
    robot->job_slot = -1;
    robot->charger_index = -1;
    robot_stop_twist(robot);
    return BH_OK;
}

bh_status_t bh_fleet_get_robot(const bh_fleet_t *fleet, uint32_t handle,
                               bh_fleet_robot_info_t *out)
{
    uint32_t slot;
    const bh_fleet_robot_t *robot;
    bh_status_t status;
    if (out == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    status = validate_handle(fleet, handle, &slot);
    if (status != BH_OK) {
        return status;
    }
    robot = &fleet->robots[slot];
    memset(out, 0, sizeof(*out));
    out->robot_id = robot->robot_id;
    out->handle = robot->handle;
    out->generation = robot->generation;
    out->slot = slot;
    out->status = robot->status;
    out->fault = robot->fault;
    out->operational = (uint8_t)(robot_operational(robot->status) ? 1u : 0u);
    out->estop = (uint8_t)(robot->status == BH_FLEET_ROBOT_ESTOP ? 1u : 0u);
    out->pose_valid = robot->pose_valid;
    out->charging = robot->charging;
    out->cell_x = robot->cell_x;
    out->cell_y = robot->cell_y;
    out->pose = robot->pose;
    out->twist = robot->twist;
    out->battery_pct = robot->battery_pct;
    out->charger_index = robot->charger_index;
    out->path_index = robot->path_index;
    out->path_count = robot->path_count;
    out->wait_steps = robot->wait_steps;
    out->deadlock_recoveries = robot->deadlock_recoveries;
    {
        bh_fleet_job_t *job = robot_job((bh_fleet_t *)fleet, robot);
        out->job_id = (job != 0) ? job->id : 0u;
    }
    return BH_OK;
}

bh_status_t bh_fleet_robot_handle_at(const bh_fleet_t *fleet, uint32_t slot,
                                     uint32_t *out_handle)
{
    if (fleet == 0 || !fleet->valid || out_handle == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (slot >= fleet->config.max_robots) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!fleet->robots[slot].active) {
        return BH_ERR_NOT_FOUND;
    }
    *out_handle = fleet->robots[slot].handle;
    return BH_OK;
}

bh_status_t bh_fleet_get_robot_next_cell(const bh_fleet_t *fleet, uint32_t handle,
                                         uint32_t *cell_x, uint32_t *cell_y)
{
    uint32_t slot;
    bh_status_t status;
    if (cell_x == 0 || cell_y == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    status = validate_handle(fleet, handle, &slot);
    if (status != BH_OK) {
        return status;
    }
    if (!robot_next_cell(fleet, &fleet->robots[slot], cell_x, cell_y)) {
        return BH_ERR_NOT_FOUND;
    }
    return BH_OK;
}

uint32_t bh_fleet_active_robot_count(const bh_fleet_t *fleet)
{
    uint32_t i;
    uint32_t count = 0u;
    if (fleet == 0 || !fleet->valid) {
        return 0u;
    }
    for (i = 0u; i < fleet->config.max_robots; i++) {
        if (fleet->robots[i].active) {
            count++;
        }
    }
    return count;
}

/* ------------------------------------------------------------------------- */
/* Public job API                                                            */
/* ------------------------------------------------------------------------- */

bh_status_t bh_fleet_submit_job(bh_fleet_t *fleet, bh_fleet_job_kind_t kind,
                                uint32_t pickup_x, uint32_t pickup_y,
                                uint32_t dest_x, uint32_t dest_y,
                                uint32_t priority, uint64_t timeout_steps,
                                uint32_t *out_job_id)
{
    int free_index = -1;
    int overwrite_index = -1;
    uint64_t overwrite_step = 0u;
    uint32_t i;
    bh_fleet_job_t *job;
    int charger_index = -1;

    if (fleet == 0 || !fleet->valid) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (kind < BH_FLEET_JOB_MOVE || kind > BH_FLEET_JOB_CHARGE) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (kind == BH_FLEET_JOB_CHARGE) {
        if (!cell_valid(fleet, dest_x, dest_y)) {
            return BH_ERR_INVALID_ARGUMENT;
        }
        charger_index = charger_for_cell(fleet, dest_x, dest_y);
        if (charger_index < 0) {
            return BH_ERR_INVALID_ARGUMENT;
        }
    } else if (kind == BH_FLEET_JOB_PICKUP) {
        if (!cell_valid(fleet, pickup_x, pickup_y)) {
            return BH_ERR_INVALID_ARGUMENT;
        }
        dest_x = pickup_x;
        dest_y = pickup_y;
    } else if (kind == BH_FLEET_JOB_DELIVERY) {
        if (!cell_valid(fleet, pickup_x, pickup_y) ||
            !cell_valid(fleet, dest_x, dest_y)) {
            return BH_ERR_INVALID_ARGUMENT;
        }
    } else {
        if (!cell_valid(fleet, dest_x, dest_y)) {
            return BH_ERR_INVALID_ARGUMENT;
        }
    }
    for (i = 0u; i < fleet->config.max_jobs; i++) {
        bh_fleet_job_t *candidate = &fleet->jobs[i];
        if (candidate->state == BH_FLEET_JOB_FREE) {
            if (free_index < 0) {
                free_index = (int)i;
            }
        } else if (candidate->state == BH_FLEET_JOB_COMPLETED ||
                   candidate->state == BH_FLEET_JOB_FAILED ||
                   candidate->state == BH_FLEET_JOB_CANCELLED) {
            if (overwrite_index < 0 || candidate->completed_step < overwrite_step) {
                overwrite_index = (int)i;
                overwrite_step = candidate->completed_step;
            }
        }
    }
    if (free_index >= 0) {
        job = &fleet->jobs[free_index];
        memset(job, 0, sizeof(*job));
    } else if (overwrite_index >= 0) {
        job = &fleet->jobs[overwrite_index];
        memset(job, 0, sizeof(*job));
    } else {
        return BH_ERR_OVERFLOW;
    }
    job->state = BH_FLEET_JOB_QUEUED;
    job->kind = kind;
    job->fault = BH_FLEET_FAULT_NONE;
    job->id = fleet->next_job_id++;
    if (fleet->next_job_id == 0u) {
        fleet->next_job_id = 1u;
    }
    job->priority = priority;
    job->attempts = 0u;
    job->phase = 0u;
    job->picked_up = 0u;
    job->pickup_x = pickup_x;
    job->pickup_y = pickup_y;
    job->dest_x = dest_x;
    job->dest_y = dest_y;
    job->charger_index = charger_index;
    job->assigned_slot = -1;
    job->assigned_generation = 0u;
    job->timeout_steps = (timeout_steps == 0u) ?
                         (uint64_t)fleet->config.default_timeout_steps : timeout_steps;
    job->created_step = fleet->step;
    fleet->metrics.jobs_submitted++;
    if (out_job_id != 0) {
        *out_job_id = job->id;
    }
    return BH_OK;
}

bh_status_t bh_fleet_get_job(const bh_fleet_t *fleet, uint32_t job_id,
                             bh_fleet_job_info_t *out)
{
    uint32_t i;
    if (fleet == 0 || !fleet->valid || out == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    for (i = 0u; i < fleet->config.max_jobs; i++) {
        const bh_fleet_job_t *job = &fleet->jobs[i];
        if (job->state != BH_FLEET_JOB_FREE && job->id == job_id) {
            memset(out, 0, sizeof(*out));
            out->job_id = job->id;
            out->kind = job->kind;
            out->state = job->state;
            out->fault = job->fault;
            out->priority = job->priority;
            out->attempts = job->attempts;
            out->phase = job->phase;
            out->picked_up = job->picked_up;
            out->assigned_slot = (job->assigned_slot < 0) ? UINT32_MAX :
                                 (uint32_t)job->assigned_slot;
            out->assigned_generation = job->assigned_generation;
            out->pickup_x = job->pickup_x;
            out->pickup_y = job->pickup_y;
            out->dest_x = job->dest_x;
            out->dest_y = job->dest_y;
            out->timeout_steps = job->timeout_steps;
            out->created_step = job->created_step;
            out->started_step = job->started_step;
            out->completed_step = job->completed_step;
            return BH_OK;
        }
    }
    return BH_ERR_NOT_FOUND;
}

bh_status_t bh_fleet_cancel_job(bh_fleet_t *fleet, uint32_t job_id)
{
    uint32_t i;
    if (fleet == 0 || !fleet->valid) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    for (i = 0u; i < fleet->config.max_jobs; i++) {
        bh_fleet_job_t *job = &fleet->jobs[i];
        if (job->state != BH_FLEET_JOB_FREE && job->id == job_id) {
            if (job->state == BH_FLEET_JOB_COMPLETED ||
                job->state == BH_FLEET_JOB_FAILED ||
                job->state == BH_FLEET_JOB_CANCELLED) {
                return BH_ERR_BAD_STATE;
            }
            cancel_job_internal(fleet, i);
            return BH_OK;
        }
    }
    return BH_ERR_NOT_FOUND;
}

/* ------------------------------------------------------------------------- */
/* Pause, resume, faults and recovery                                        */
/* ------------------------------------------------------------------------- */

bh_status_t bh_fleet_pause_robot(bh_fleet_t *fleet, uint32_t handle)
{
    uint32_t slot;
    bh_status_t status = validate_handle(fleet, handle, &slot);
    bh_fleet_robot_t *robot;
    bh_fleet_job_t *job;
    if (status != BH_OK) {
        return status;
    }
    robot = &fleet->robots[slot];
    if (robot->status != BH_FLEET_ROBOT_ACTIVE &&
        robot->status != BH_FLEET_ROBOT_CHARGING) {
        return BH_ERR_BAD_STATE;
    }
    job = robot_job(fleet, robot);
    if (job != 0 && job->state == BH_FLEET_JOB_ACTIVE) {
        job->state = BH_FLEET_JOB_PAUSED;
        (void)bh_nav_mission_pause(&robot->nav_mission);
    }
    robot->charging = 0u;
    robot->status = BH_FLEET_ROBOT_PAUSED;
    robot_stop_twist(robot);
    return BH_OK;
}

bh_status_t bh_fleet_resume_robot(bh_fleet_t *fleet, uint32_t handle)
{
    uint32_t slot;
    bh_status_t status = validate_handle(fleet, handle, &slot);
    bh_fleet_robot_t *robot;
    bh_fleet_job_t *job;
    if (status != BH_OK) {
        return status;
    }
    robot = &fleet->robots[slot];
    if (robot->status != BH_FLEET_ROBOT_PAUSED) {
        return BH_ERR_BAD_STATE;
    }
    job = robot_job(fleet, robot);
    if (job != 0 && job->state == BH_FLEET_JOB_PAUSED) {
        job->state = BH_FLEET_JOB_ACTIVE;
        (void)bh_nav_mission_resume(&robot->nav_mission);
    }
    robot->status = BH_FLEET_ROBOT_ACTIVE;
    return BH_OK;
}

static bh_status_t trigger_fault_impl(bh_fleet_t *fleet, uint32_t slot,
                                      bh_fleet_fault_t fault)
{
    bh_fleet_robot_t *robot;
    bh_fleet_job_t *job;
    if (fleet == 0 || !fleet->valid || slot >= fleet->config.max_robots) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    robot = &fleet->robots[slot];
    if (!robot->active) {
        return BH_ERR_NOT_FOUND;
    }
    job = robot_job(fleet, robot);
    switch (fault) {
    case BH_FLEET_FAULT_COMMUNICATION_LOSS:
        if (robot->status == BH_FLEET_ROBOT_COMM_LOSS) {
            return BH_OK;
        }
        if (job != 0 && job->state == BH_FLEET_JOB_ACTIVE) {
            job->state = BH_FLEET_JOB_PAUSED;
            (void)bh_nav_mission_pause(&robot->nav_mission);
        }
        robot->status = BH_FLEET_ROBOT_COMM_LOSS;
        robot->fault = BH_FLEET_FAULT_COMMUNICATION_LOSS;
        robot->pose_valid = 0u;
        robot->charging = 0u;
        robot->stale_steps = 0u;
        robot->pose.valid = 0u;
        robot->pose.estimation_valid = 0u;
        robot_stop_twist(robot);
        fleet->metrics.comm_loss_events++;
        return BH_OK;
    case BH_FLEET_FAULT_LOW_BATTERY:
        interrupt_robot_job(fleet, slot, BH_FLEET_FAULT_LOW_BATTERY);
        if (robot->battery_pct > fleet->config.low_battery_threshold) {
            robot->battery_pct = fleet->config.low_battery_threshold * 0.5f;
        }
        robot->status = BH_FLEET_ROBOT_LOW_BATTERY;
        robot->fault = BH_FLEET_FAULT_LOW_BATTERY;
        robot->charging = 0u;
        robot_stop_twist(robot);
        fleet->metrics.low_battery_events++;
        return BH_OK;
    case BH_FLEET_FAULT_STALLED:
        interrupt_robot_job(fleet, slot, BH_FLEET_FAULT_STALLED);
        robot->status = BH_FLEET_ROBOT_STALLED;
        robot->fault = BH_FLEET_FAULT_STALLED;
        robot->charging = 0u;
        robot_stop_twist(robot);
        fleet->metrics.stalled_events++;
        return BH_OK;
    case BH_FLEET_FAULT_SENSOR_FAILURE:
        interrupt_robot_job(fleet, slot, BH_FLEET_FAULT_SENSOR_FAILURE);
        robot->status = BH_FLEET_ROBOT_SENSOR_FAULT;
        robot->fault = BH_FLEET_FAULT_SENSOR_FAILURE;
        robot->pose_valid = 0u;
        robot->charging = 0u;
        robot->pose.valid = 0u;
        robot->pose.estimation_valid = 0u;
        robot_stop_twist(robot);
        fleet->metrics.sensor_failure_events++;
        return BH_OK;
    case BH_FLEET_FAULT_EMERGENCY_STOP:
        if (robot->status != BH_FLEET_ROBOT_IDLE &&
            robot->status != BH_FLEET_ROBOT_ACTIVE &&
            robot->status != BH_FLEET_ROBOT_PAUSED &&
            robot->status != BH_FLEET_ROBOT_CHARGING) {
            return BH_ERR_BAD_STATE;
        }
        if (job != 0 && job->state == BH_FLEET_JOB_ACTIVE) {
            job->state = BH_FLEET_JOB_PAUSED;
            (void)bh_nav_mission_pause(&robot->nav_mission);
        }
        robot->charging = 0u;
        robot->status = BH_FLEET_ROBOT_ESTOP;
        robot->fault = BH_FLEET_FAULT_EMERGENCY_STOP;
        robot_stop_twist(robot);
        fleet->metrics.emergency_stops++;
        return BH_OK;
    case BH_FLEET_FAULT_BLOCKED_ROUTE:
    {
        uint32_t next_x;
        uint32_t next_y;
        if (robot->status != BH_FLEET_ROBOT_ACTIVE ||
            !robot_next_cell(fleet, robot, &next_x, &next_y)) {
            return BH_ERR_BAD_STATE;
        }
        if (fleet->grid->cells[cell_index(fleet, next_x, next_y)] == BH_NAV_CELL_OCCUPIED ||
            fleet->base_cells[cell_index(fleet, next_x, next_y)] == BH_NAV_CELL_OCCUPIED ||
            owner_slot_at(fleet, next_x, next_y) >= 0) {
            return BH_ERR_BAD_STATE;
        }
        fleet->grid->cells[cell_index(fleet, next_x, next_y)] = BH_NAV_CELL_OCCUPIED;
        fleet->metrics.obstacles_injected++;
        return BH_OK;
    }
    default:
        return BH_ERR_INVALID_ARGUMENT;
    }
}

bh_status_t bh_fleet_simulate_fault(bh_fleet_t *fleet, uint32_t handle,
                                    bh_fleet_fault_t fault)
{
    uint32_t slot;
    bh_status_t status = validate_handle(fleet, handle, &slot);
    if (status != BH_OK) {
        return status;
    }
    return trigger_fault_impl(fleet, slot, fault);
}

bh_status_t bh_fleet_emergency_stop(bh_fleet_t *fleet, uint32_t handle)
{
    return bh_fleet_simulate_fault(fleet, handle, BH_FLEET_FAULT_EMERGENCY_STOP);
}

bh_status_t bh_fleet_recover_robot(bh_fleet_t *fleet, uint32_t handle)
{
    uint32_t slot;
    bh_status_t status = validate_handle(fleet, handle, &slot);
    bh_fleet_robot_t *robot;
    bh_fleet_job_t *job;
    if (status != BH_OK) {
        return status;
    }
    robot = &fleet->robots[slot];
    job = robot_job(fleet, robot);
    switch (robot->status) {
    case BH_FLEET_ROBOT_COMM_LOSS:
        robot->pose_valid = 1u;
        robot->pose.valid = 1u;
        robot->pose.estimation_valid = 1u;
        robot->status = (job != 0) ? BH_FLEET_ROBOT_ACTIVE : BH_FLEET_ROBOT_IDLE;
        if (job != 0 && job->state == BH_FLEET_JOB_PAUSED) {
            job->state = BH_FLEET_JOB_ACTIVE;
            (void)bh_nav_mission_resume(&robot->nav_mission);
        }
        break;
    case BH_FLEET_ROBOT_LOW_BATTERY:
        if (robot->battery_pct <= fleet->config.low_battery_threshold) {
            return BH_ERR_BAD_STATE;
        }
        robot->status = BH_FLEET_ROBOT_IDLE;
        break;
    case BH_FLEET_ROBOT_STALLED:
    case BH_FLEET_ROBOT_SENSOR_FAULT:
    case BH_FLEET_ROBOT_FAILED:
        robot->pose_valid = 1u;
        robot->pose.valid = 1u;
        robot->pose.estimation_valid = 1u;
        robot->status = (job != 0) ? BH_FLEET_ROBOT_ACTIVE : BH_FLEET_ROBOT_IDLE;
        break;
    case BH_FLEET_ROBOT_ESTOP:
        robot->pose_valid = 1u;
        robot->pose.valid = 1u;
        robot->pose.estimation_valid = 1u;
        robot->status = (job != 0) ? BH_FLEET_ROBOT_ACTIVE : BH_FLEET_ROBOT_IDLE;
        if (job != 0 && job->state == BH_FLEET_JOB_PAUSED) {
            job->state = BH_FLEET_JOB_ACTIVE;
            (void)bh_nav_mission_resume(&robot->nav_mission);
        }
        break;
    default:
        return BH_ERR_BAD_STATE;
    }
    robot->fault = BH_FLEET_FAULT_NONE;
    robot->charging = 0u;
    robot->stale_steps = 0u;
    robot->wait_steps = 0u;
    robot->no_progress_steps = 0u;
    robot_stop_twist(robot);
    fleet->metrics.recoveries++;
    return BH_OK;
}

bh_status_t bh_fleet_inject_obstacle(bh_fleet_t *fleet, uint32_t cell_x,
                                     uint32_t cell_y)
{
    if (fleet == 0 || !fleet->valid || !cell_valid(fleet, cell_x, cell_y)) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (owner_slot_at(fleet, cell_x, cell_y) >= 0) {
        return BH_ERR_BAD_STATE;
    }
    if (fleet->base_cells[cell_index(fleet, cell_x, cell_y)] == BH_NAV_CELL_OCCUPIED) {
        return BH_ERR_BAD_STATE;
    }
    fleet->grid->cells[cell_index(fleet, cell_x, cell_y)] = BH_NAV_CELL_OCCUPIED;
    fleet->metrics.obstacles_injected++;
    return BH_OK;
}

bh_status_t bh_fleet_clear_obstacle(bh_fleet_t *fleet, uint32_t cell_x,
                                    uint32_t cell_y)
{
    if (fleet == 0 || !fleet->valid || !cell_valid(fleet, cell_x, cell_y)) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (owner_slot_at(fleet, cell_x, cell_y) >= 0) {
        return BH_ERR_BAD_STATE;
    }
    fleet->grid->cells[cell_index(fleet, cell_x, cell_y)] =
        fleet->base_cells[cell_index(fleet, cell_x, cell_y)];
    return BH_OK;
}

bh_status_t bh_fleet_set_battery(bh_fleet_t *fleet, uint32_t handle,
                                 float battery_pct)
{
    uint32_t slot;
    bh_status_t status = validate_handle(fleet, handle, &slot);
    if (status != BH_OK) {
        return status;
    }
    if (!fleet_finite(battery_pct) || battery_pct < 0.0f || battery_pct > 100.0f) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    fleet->robots[slot].battery_pct = battery_pct;
    return BH_OK;
}

/* ------------------------------------------------------------------------- */
/* Simulation step                                                           */
/* ------------------------------------------------------------------------- */

static int request_before(const bh_fleet_move_req_t *a,
                          const bh_fleet_move_req_t *b)
{
    if (a->effective_priority != b->effective_priority) {
        return a->effective_priority > b->effective_priority;
    }
    if (a->wait_steps != b->wait_steps) {
        return a->wait_steps > b->wait_steps;
    }
    return a->slot < b->slot;
}

bh_status_t bh_fleet_step(bh_fleet_t *fleet, uint64_t now_ns)
{
    uint64_t cur_step;
    clock_t clock_start;
    uint32_t slot;
    uint32_t i;
    bh_fleet_move_req_t reqs[BH_FLEET_MAX_ROBOTS];
    uint32_t req_count = 0u;
    uint32_t claimed_cells[BH_FLEET_MAX_ROBOTS];
    uint32_t claimed_count = 0u;
    int32_t wait_for[BH_FLEET_MAX_ROBOTS];
    int32_t cycle[BH_FLEET_MAX_ROBOTS];
    uint32_t cycle_count = 0u;
    float cell_size;
    float step_s;

    if (fleet == 0 || !fleet->valid || fleet->grid == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (fleet->has_last_now && now_ns < fleet->last_now_ns) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    clock_start = clock();
    fleet->last_now_ns = now_ns;
    fleet->has_last_now = 1u;
    cur_step = ++fleet->step;
    fleet->metrics.steps++;
    cell_size = fleet->grid->cell_size_m;
    step_s = (float)fleet->config.step_interval_ns / 1000000000.0f;

    expire_reservations(fleet, cur_step);

    /* Mission timeout handling. */
    for (i = 0u; i < fleet->config.max_jobs; i++) {
        bh_fleet_job_t *job = &fleet->jobs[i];
        if (job->state != BH_FLEET_JOB_ACTIVE && job->state != BH_FLEET_JOB_PAUSED) {
            continue;
        }
        if (!job->has_started || job->timeout_steps == 0u) {
            continue;
        }
        if (cur_step > job->started_step &&
            (cur_step - job->started_step) > job->timeout_steps) {
            int32_t robot_slot = job->assigned_slot;
            fleet->metrics.mission_timeouts++;
            fail_job(fleet, i, robot_slot, BH_FLEET_FAULT_MISSION_TIMEOUT, 0);
        }
    }

    /* Charging progress runs before scheduling so a freed charger can be used. */
    for (slot = 0u; slot < fleet->config.max_robots; slot++) {
        bh_fleet_robot_t *robot = &fleet->robots[slot];
        bh_fleet_job_t *job;
        if (!robot->active || robot->status != BH_FLEET_ROBOT_CHARGING) {
            continue;
        }
        job = robot_job(fleet, robot);
        if (job == 0 || job->kind != BH_FLEET_JOB_CHARGE) {
            robot->charging = 0u;
            robot->status = BH_FLEET_ROBOT_IDLE;
            continue;
        }
        robot->battery_pct += fleet->config.charge_rate_per_step;
        if (robot->battery_pct > 100.0f) {
            robot->battery_pct = 100.0f;
        }
        if (robot->battery_pct + 1e-4f >= fleet->config.charge_target_pct) {
            robot->battery_pct = 100.0f;
            complete_job(fleet, (uint32_t)robot->job_slot, (int32_t)slot);
        }
    }

    schedule_jobs(fleet, now_ns);

    /* Prepare active robots and collect movement requests. */
    for (slot = 0u; slot < fleet->config.max_robots; slot++) {
        bh_fleet_robot_t *robot = &fleet->robots[slot];
        bh_fleet_job_t *job;
        uint32_t next_x;
        uint32_t next_y;
        bh_fleet_move_req_t *req;

        if (!robot->active) {
            continue;
        }
        robot->moved_this_step = 0u;
        if (robot->status == BH_FLEET_ROBOT_COMM_LOSS) {
            if (robot->stale_steps < UINT32_MAX) {
                robot->stale_steps++;
            }
            if (robot->job_slot >= 0 &&
                robot->stale_steps > fleet->config.stale_state_steps) {
                interrupt_robot_job(fleet, slot, BH_FLEET_FAULT_COMMUNICATION_LOSS);
            }
            continue;
        }
        if (robot->status != BH_FLEET_ROBOT_ACTIVE) {
            continue;
        }
        if (!robot->pose_valid) {
            fleet->metrics.invalid_state_rejections++;
            continue;
        }
        if (robot->job_slot < 0) {
            robot->status = BH_FLEET_ROBOT_IDLE;
            continue;
        }
        job = robot_job(fleet, robot);
        if (job == 0 || (job->state != BH_FLEET_JOB_ACTIVE &&
                         job->state != BH_FLEET_JOB_PAUSED)) {
            continue;
        }
        if (job->state == BH_FLEET_JOB_PAUSED) {
            robot->status = BH_FLEET_ROBOT_PAUSED;
            continue;
        }

        process_arrival(fleet, slot, now_ns);
        if (robot->status != BH_FLEET_ROBOT_ACTIVE) {
            continue;
        }
        job = robot_job(fleet, robot);
        if (job == 0) {
            continue;
        }

        if (robot->path_count == 0u || robot->path_index >= robot->path_count) {
            if (plan_robot_leg(fleet, slot, robot->leg_goal_x, robot->leg_goal_y,
                               now_ns) != BH_OK) {
                int32_t job_index = robot->job_slot;
                fleet->metrics.unreachable_destinations++;
                fail_job(fleet, (uint32_t)job_index, (int32_t)slot,
                         BH_FLEET_FAULT_UNREACHABLE, 0);
                continue;
            }
        }
        if (path_ahead_collides(fleet, robot)) {
            handle_blocked_route(fleet, slot, now_ns);
            if (robot->status != BH_FLEET_ROBOT_ACTIVE) {
                continue;
            }
            job = robot_job(fleet, robot);
            if (job == 0) {
                continue;
            }
        }
        if (robot->cell_x == robot->leg_goal_x && robot->cell_y == robot->leg_goal_y) {
            process_arrival(fleet, slot, now_ns);
            if (robot->status != BH_FLEET_ROBOT_ACTIVE) {
                continue;
            }
            job = robot_job(fleet, robot);
            if (job == 0) {
                continue;
            }
        }
        if (!robot_next_cell(fleet, robot, &next_x, &next_y)) {
            continue;
        }
        {
            int dx = (int)next_x - (int)robot->cell_x;
            int dy = (int)next_y - (int)robot->cell_y;
            if (dx < 0) dx = -dx;
            if (dy < 0) dy = -dy;
            if (dx + dy != 1) {
                continue;
            }
        }
        req = &reqs[req_count++];
        memset(req, 0, sizeof(*req));
        req->slot = slot;
        req->from_x = robot->cell_x;
        req->from_y = robot->cell_y;
        req->to_x = next_x;
        req->to_y = next_y;
        req->priority = job->priority;
        req->wait_steps = robot->wait_steps;
        {
            uint32_t boost = robot->wait_steps /
                             fleet->config.fairness_interval_steps;
            if (boost > fleet->config.fairness_max_boost) {
                boost = fleet->config.fairness_max_boost;
            }
            req->effective_priority = job->priority + boost;
        }
    }

    /* Deterministic insertion sort: effective priority, wait, slot. */
    for (i = 1u; i < req_count; i++) {
        bh_fleet_move_req_t key = reqs[i];
        uint32_t j = i;
        while (j > 0u && request_before(&key, &reqs[j - 1u])) {
            reqs[j] = reqs[j - 1u];
            j--;
        }
        reqs[j] = key;
    }

    /* Movement arbitration with cell and transition reservations. */
    for (i = 0u; i < req_count; i++) {
        bh_fleet_move_req_t *req = &reqs[i];
        bh_fleet_robot_t *robot = &fleet->robots[req->slot];
        uint32_t to_idx = cell_index(fleet, req->to_x, req->to_y);
        int conflict = 0;
        uint32_t k;

        if (!cell_valid(fleet, req->to_x, req->to_y)) {
            conflict = 1;
        } else {
            if (fleet->grid->cells[to_idx] == BH_NAV_CELL_OCCUPIED) {
                conflict = 1;
            }
            if (owner_slot_at(fleet, req->to_x, req->to_y) >= 0) {
                conflict = 1;
            }
            for (k = 0u; k < claimed_count; k++) {
                if (claimed_cells[k] == to_idx) {
                    conflict = 1;
                    break;
                }
            }
            if (!conflict &&
                cell_reserved_by_other(fleet, req->slot, robot->generation,
                                       req->to_x, req->to_y, cur_step)) {
                conflict = 1;
            }
            if (!conflict &&
                edge_reserved_by_other(fleet, req->slot, robot->generation,
                                       req->from_x, req->from_y,
                                       req->to_x, req->to_y, cur_step)) {
                conflict = 1;
            }
            if (!conflict &&
                !reserve_edge_internal(fleet, req->slot, robot->generation,
                                       req->from_x, req->from_y,
                                       req->to_x, req->to_y, cur_step)) {
                conflict = 1;
            }
        }
        if (conflict) {
            req->denied = 1u;
            robot->wait_steps++;
            fleet->metrics.reservation_conflicts++;
            fleet->metrics.total_wait_steps++;
        } else {
            req->granted = 1u;
            claimed_cells[claimed_count++] = to_idx;
        }
    }

    /* Commit granted movement simultaneously. */
    for (i = 0u; i < req_count; i++) {
        bh_fleet_move_req_t *req = &reqs[i];
        bh_fleet_robot_t *robot;
        int dx;
        int dy;
        if (!req->granted) {
            continue;
        }
        robot = &fleet->robots[req->slot];
        set_owner_at(fleet, robot->cell_x, robot->cell_y, -1);
        release_cell_reservation(fleet, req->slot, robot->cell_x, robot->cell_y);
        set_owner_at(fleet, req->to_x, req->to_y, (int)req->slot);
        dx = (int)req->to_x - (int)robot->cell_x;
        dy = (int)req->to_y - (int)robot->cell_y;
        robot->cell_x = req->to_x;
        robot->cell_y = req->to_y;
        robot->path_index++;
        robot->moved_this_step = 1u;
        robot_set_cell_pose(fleet, robot, req->to_x, req->to_y,
                            direction_angle(dx, dy), now_ns);
        robot->battery_pct -= fleet->config.battery_drain_per_move;
        if (robot->battery_pct < 0.0f) {
            robot->battery_pct = 0.0f;
        }
        robot->wait_steps = 0u;
        robot->no_progress_steps = 0u;
        fleet->metrics.total_moves++;
    }

    /* Deadlock detection on denied movements only. */
    for (slot = 0u; slot < fleet->config.max_robots; slot++) {
        wait_for[slot] = -1;
    }
    for (i = 0u; i < req_count; i++) {
        bh_fleet_move_req_t *req = &reqs[i];
        int owner;
        if (!req->denied) {
            continue;
        }
        owner = owner_slot_at(fleet, req->to_x, req->to_y);
        if (owner >= 0 && (uint32_t)owner != req->slot) {
            wait_for[req->slot] = (int32_t)owner;
        }
    }
    if (find_deadlock_cycle(fleet, wait_for, cycle, &cycle_count)) {
        uint32_t victim = 0u;
        uint32_t victim_priority = UINT32_MAX;
        uint32_t victim_robot_id = 0u;
        fleet->metrics.deadlocks_detected++;
        for (i = 0u; i < cycle_count; i++) {
            uint32_t member = (uint32_t)cycle[i];
            bh_fleet_robot_t *robot = &fleet->robots[member];
            bh_fleet_job_t *job = robot_job(fleet, robot);
            uint32_t priority = (job != 0) ? job->priority : 0u;
            if (i == 0u || priority < victim_priority ||
                (priority == victim_priority && robot->robot_id > victim_robot_id)) {
                victim = member;
                victim_priority = priority;
                victim_robot_id = robot->robot_id;
            }
        }
        resolve_deadlock_victim(fleet, victim, now_ns);
    }

    /* Refresh occupancy-derived cell reservations for all active robots. */
    for (slot = 0u; slot < fleet->config.max_robots; slot++) {
        bh_fleet_robot_t *robot = &fleet->robots[slot];
        if (!robot->active) {
            continue;
        }
        (void)reserve_cell_internal(fleet, slot, robot->generation,
                                    robot->cell_x, robot->cell_y, cur_step);
        if (robot->moved_this_step && robot->status == BH_FLEET_ROBOT_ACTIVE) {
            float linear = (step_s > 0.0f) ? (cell_size / step_s) : 0.0f;
            (void)bh_diff_drive_inverse_kinematics(&robot->config, linear, 0.0f,
                                                   &robot->twist.left_wheel_velocity_mps,
                                                   &robot->twist.right_wheel_velocity_mps);
            robot->twist.linear_mps = linear;
            robot->twist.angular_radps = 0.0f;
            robot->pose.linear_velocity_mps = linear;
            robot->pose.vx_mps = linear;
            robot->pose.angular_velocity_radps = 0.0f;
            robot->pose.omega_radps = 0.0f;
        } else {
            robot_stop_twist(robot);
        }
        robot_sync_odometry(fleet, robot, robot->moved_this_step ? cell_size : 0.0f,
                            now_ns);
    }

    /* Stall detection for active robots that do not make progress. */
    for (slot = 0u; slot < fleet->config.max_robots; slot++) {
        bh_fleet_robot_t *robot = &fleet->robots[slot];
        if (!robot->active || robot->status != BH_FLEET_ROBOT_ACTIVE ||
            robot->job_slot < 0) {
            continue;
        }
        if (robot->moved_this_step) {
            robot->no_progress_steps = 0u;
        } else if (robot->cell_x != robot->leg_goal_x ||
                   robot->cell_y != robot->leg_goal_y) {
            if (robot->no_progress_steps < UINT32_MAX) {
                robot->no_progress_steps++;
            }
            if (robot->no_progress_steps > fleet->config.max_stall_steps) {
                (void)trigger_fault_impl(fleet, slot, BH_FLEET_FAULT_STALLED);
            }
        }
    }

    /* Low battery handling after battery drain. */
    for (slot = 0u; slot < fleet->config.max_robots; slot++) {
        bh_fleet_robot_t *robot = &fleet->robots[slot];
        if (!robot->active) {
            continue;
        }
        if ((robot->status == BH_FLEET_ROBOT_ACTIVE ||
             robot->status == BH_FLEET_ROBOT_IDLE) &&
            !robot->charging &&
            robot->battery_pct <= fleet->config.low_battery_threshold &&
            robot->fault != BH_FLEET_FAULT_LOW_BATTERY) {
            (void)trigger_fault_impl(fleet, slot, BH_FLEET_FAULT_LOW_BATTERY);
        }
    }

    /* Idle time accounting. */
    for (slot = 0u; slot < fleet->config.max_robots; slot++) {
        if (fleet->robots[slot].active &&
            fleet->robots[slot].status == BH_FLEET_ROBOT_IDLE) {
            fleet->metrics.robot_idle_steps++;
        }
    }

    {
        clock_t clock_end = clock();
        if (clock_end >= clock_start) {
            uint64_t delta = (uint64_t)(clock_end - clock_start);
            fleet->metrics.coordinator_time_us +=
                (delta * 1000000ull) / (uint64_t)CLOCKS_PER_SEC;
        }
    }
    return BH_OK;
}

bh_status_t bh_fleet_get_metrics(const bh_fleet_t *fleet, bh_fleet_metrics_t *out)
{
    if (fleet == 0 || !fleet->valid || out == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    *out = fleet->metrics;
    return BH_OK;
}

uint32_t bh_fleet_reservation_count(const bh_fleet_t *fleet)
{
    if (fleet == 0 || !fleet->valid) {
        return 0u;
    }
    return count_active_reservations(fleet);
}

static const char *const robot_status_names[] = {
    "DISABLED", "IDLE", "ACTIVE", "PAUSED", "CHARGING",
    "COMM_LOSS", "LOW_BATTERY", "STALLED", "SENSOR_FAULT", "ESTOP", "FAILED"
};

const char *bh_fleet_robot_status_name(bh_fleet_robot_status_t status)
{
    if ((uint32_t)status <= (uint32_t)BH_FLEET_ROBOT_FAILED) {
        return robot_status_names[status];
    }
    return "UNKNOWN";
}

const char *bh_fleet_job_kind_name(bh_fleet_job_kind_t kind)
{
    switch (kind) {
    case BH_FLEET_JOB_MOVE: return "MOVE";
    case BH_FLEET_JOB_PICKUP: return "PICKUP";
    case BH_FLEET_JOB_DELIVERY: return "DELIVERY";
    case BH_FLEET_JOB_PARK: return "PARK";
    case BH_FLEET_JOB_CHARGE: return "CHARGE";
    default: return "UNKNOWN";
    }
}

const char *bh_fleet_job_state_name(bh_fleet_job_state_t state)
{
    switch (state) {
    case BH_FLEET_JOB_FREE: return "FREE";
    case BH_FLEET_JOB_QUEUED: return "QUEUED";
    case BH_FLEET_JOB_ACTIVE: return "ACTIVE";
    case BH_FLEET_JOB_PAUSED: return "PAUSED";
    case BH_FLEET_JOB_COMPLETED: return "COMPLETED";
    case BH_FLEET_JOB_FAILED: return "FAILED";
    case BH_FLEET_JOB_CANCELLED: return "CANCELLED";
    default: return "UNKNOWN";
    }
}

const char *bh_fleet_fault_name(bh_fleet_fault_t fault)
{
    switch (fault) {
    case BH_FLEET_FAULT_NONE: return "NONE";
    case BH_FLEET_FAULT_UNEXPECTED_OBSTACLE: return "UNEXPECTED_OBSTACLE";
    case BH_FLEET_FAULT_BLOCKED_ROUTE: return "BLOCKED_ROUTE";
    case BH_FLEET_FAULT_COMMUNICATION_LOSS: return "COMMUNICATION_LOSS";
    case BH_FLEET_FAULT_LOW_BATTERY: return "LOW_BATTERY";
    case BH_FLEET_FAULT_STALLED: return "STALLED";
    case BH_FLEET_FAULT_SENSOR_FAILURE: return "SENSOR_FAILURE";
    case BH_FLEET_FAULT_EMERGENCY_STOP: return "EMERGENCY_STOP";
    case BH_FLEET_FAULT_CHARGING_STATION_CONTENTION: return "CHARGING_STATION_CONTENTION";
    case BH_FLEET_FAULT_MISSION_TIMEOUT: return "MISSION_TIMEOUT";
    case BH_FLEET_FAULT_DEADLOCK: return "DEADLOCK";
    case BH_FLEET_FAULT_UNREACHABLE: return "UNREACHABLE";
    case BH_FLEET_FAULT_ROBOT_REMOVED: return "ROBOT_REMOVED";
    default: return "UNKNOWN";
    }
}
