#ifndef BHARAT_STACKS_ROBOTICS_NAVIGATION_H
#define BHARAT_STACKS_ROBOTICS_NAVIGATION_H

#include "robotics_demo.h"

#include <stddef.h>
#include <stdint.h>

/* Fixed limits for bounded, caller-owned navigation state. */
#define BH_NAV_MAX_GRID_DIM 64u
#define BH_NAV_MAX_GRID_CELLS (BH_NAV_MAX_GRID_DIM * BH_NAV_MAX_GRID_DIM)
#define BH_NAV_MAX_PATH 256u
#define BH_NAV_MAX_REPLANS 8u
#define BH_NAV_MAX_WAREHOUSE_DESTINATIONS 8u

typedef enum bh_nav_cell_type {
    BH_NAV_CELL_FREE = 0,
    BH_NAV_CELL_OCCUPIED = 1,
    BH_NAV_CELL_UNKNOWN = 2
} bh_nav_cell_t;

typedef enum bh_nav_mission_state {
    BH_NAV_MISSION_IDLE = 0,
    BH_NAV_MISSION_PLANNING = 1,
    BH_NAV_MISSION_EXECUTING = 2,
    BH_NAV_MISSION_PAUSED = 3,
    BH_NAV_MISSION_REPLANNING = 4,
    BH_NAV_MISSION_COMPLETED = 5,
    BH_NAV_MISSION_FAILED = 6,
    BH_NAV_MISSION_SIMULATED_SAFE_STATE = 7
} bh_nav_mission_state_t;

typedef struct bh_nav_point {
    float x_m;
    float y_m;
    uint32_t grid_x;
    uint32_t grid_y;
} bh_nav_point_t;

typedef struct bh_nav_path {
    bh_nav_point_t points[BH_NAV_MAX_PATH];
    uint32_t count;
    float total_distance_m;
    uint8_t valid;
} bh_nav_path_t;

typedef struct bh_nav_plan_metrics {
    uint32_t visited_nodes;
    uint32_t path_length;
    float planned_distance_m;
    uint32_t replans;
    uint64_t planning_time_ns;
    uint8_t exhausted;
    uint8_t unreachable;
} bh_nav_plan_metrics_t;

typedef struct bh_occupancy_grid {
    uint32_t width;
    uint32_t height;
    float cell_size_m;
    float origin_x_m;
    float origin_y_m;
    uint32_t footprint_cells;
    uint8_t cells[BH_NAV_MAX_GRID_CELLS];
    uint8_t valid;
} bh_occupancy_grid_t;

typedef struct bh_path_planner {
    uint32_t max_iterations;
    uint32_t tie_break;
    uint8_t valid;
} bh_path_planner_t;

typedef struct bh_waypoint_tracker {
    bh_robot_config_t config;
    bh_nav_path_t path;
    uint32_t current_index;
    float destination_tolerance_m;
    float heading_tolerance_rad;
    float max_linear_velocity_mps;
    float max_angular_velocity_radps;
    float linear_gain;
    float angular_gain;
    uint64_t timeout_ns;
    uint64_t start_time_ns;
    uint8_t has_start_time;
    uint8_t arrived;
    uint8_t timed_out;
    uint8_t invalid_pose;
    uint8_t valid;
    uint32_t progression_count;
} bh_waypoint_tracker_t;

typedef struct bh_nav_mission {
    bh_nav_mission_state_t state;
    bh_occupancy_grid_t *grid;
    bh_path_planner_t planner;
    bh_waypoint_tracker_t tracker;
    bh_nav_path_t current_path;
    bh_nav_point_t start;
    bh_nav_point_t goal;
    uint32_t replan_count;
    uint32_t max_replans;
    uint8_t has_goal;
    uint8_t valid;
    uint8_t safe_state;
    uint8_t last_fault;
    float destination_error_m;
    float heading_error_rad;
    uint32_t collision_count;
    uint64_t started_ns;
    uint8_t has_started;
} bh_nav_mission_t;

typedef struct bh_nav_warehouse_report {
    char text[2048];
    uint32_t completed_destinations;
    uint32_t replans;
    uint32_t collisions;
    float final_error_m;
} bh_nav_warehouse_report_t;

/* Occupancy grid */
bh_status_t bh_occupancy_grid_init(bh_occupancy_grid_t *grid, uint32_t width, uint32_t height,
                                  float cell_size_m);
bh_status_t bh_occupancy_grid_validate(const bh_occupancy_grid_t *grid);
bh_status_t bh_occupancy_grid_clear(bh_occupancy_grid_t *grid, bh_nav_cell_t cell);
bh_status_t bh_occupancy_grid_set(bh_occupancy_grid_t *grid, uint32_t x, uint32_t y,
                                 bh_nav_cell_t cell);
bh_status_t bh_occupancy_grid_get(const bh_occupancy_grid_t *grid, uint32_t x, uint32_t y,
                                 bh_nav_cell_t *cell);
int bh_occupancy_grid_in_bounds(const bh_occupancy_grid_t *grid, uint32_t x, uint32_t y);
bh_status_t bh_occupancy_grid_world_to_cell(const bh_occupancy_grid_t *grid, float x_m, float y_m,
                                           uint32_t *cell_x, uint32_t *cell_y);
bh_status_t bh_occupancy_grid_cell_to_world(const bh_occupancy_grid_t *grid, uint32_t cell_x,
                                           uint32_t cell_y, float *x_m, float *y_m);
bh_status_t bh_occupancy_grid_set_footprint(bh_occupancy_grid_t *grid, uint32_t footprint_cells);

/* Path planning */
bh_status_t bh_path_planner_init(bh_path_planner_t *planner, uint32_t max_iterations);
bh_status_t bh_path_plan(const bh_occupancy_grid_t *grid, const bh_path_planner_t *planner,
                        uint32_t start_x, uint32_t start_y, uint32_t goal_x, uint32_t goal_y,
                        bh_nav_path_t *path, bh_nav_plan_metrics_t *metrics);
bh_status_t bh_path_plan_a_star(const bh_occupancy_grid_t *grid, uint32_t start_x, uint32_t start_y,
                               uint32_t goal_x, uint32_t goal_y, bh_nav_path_t *path,
                               bh_nav_plan_metrics_t *metrics);
bh_status_t bh_path_smooth(const bh_occupancy_grid_t *grid, bh_nav_path_t *path);
int bh_path_collides(const bh_occupancy_grid_t *grid, const bh_nav_path_t *path);
bh_status_t bh_path_clear(bh_nav_path_t *path);

/* Waypoint tracking */
bh_status_t bh_waypoint_tracker_init(bh_waypoint_tracker_t *tracker, const bh_robot_config_t *config,
                                   float destination_tolerance_m, float heading_tolerance_rad,
                                   float max_linear_velocity_mps, float max_angular_velocity_radps,
                                   uint64_t timeout_ns);
bh_status_t bh_waypoint_tracker_set_path(bh_waypoint_tracker_t *tracker, const bh_nav_path_t *path);
bh_status_t bh_waypoint_tracker_reset(bh_waypoint_tracker_t *tracker);
bh_status_t bh_waypoint_tracker_update(bh_waypoint_tracker_t *tracker, const bh_robot_pose_t *pose,
                                     uint64_t now_ns, float *linear_velocity_mps,
                                     float *angular_velocity_radps);
bh_status_t bh_waypoint_tracker_get_status(const bh_waypoint_tracker_t *tracker, uint8_t *arrived,
                                         uint8_t *timed_out, uint8_t *invalid_pose,
                                         uint32_t *current_index);

/* Mission supervision */
bh_status_t bh_nav_mission_init(bh_nav_mission_t *mission, bh_occupancy_grid_t *grid,
                                const bh_robot_config_t *config, uint32_t max_replans);
bh_status_t bh_nav_mission_start(bh_nav_mission_t *mission, float start_x_m, float start_y_m,
                                float goal_x_m, float goal_y_m, uint64_t now_ns);
bh_status_t bh_nav_mission_update(bh_nav_mission_t *mission, const bh_robot_pose_t *pose,
                                 uint64_t now_ns, float *linear_velocity_mps,
                                 float *angular_velocity_radps);
bh_status_t bh_nav_mission_pause(bh_nav_mission_t *mission);
bh_status_t bh_nav_mission_resume(bh_nav_mission_t *mission);
bh_status_t bh_nav_mission_cancel(bh_nav_mission_t *mission);
bh_status_t bh_nav_mission_replan(bh_nav_mission_t *mission, uint64_t now_ns);
bh_nav_mission_state_t bh_nav_mission_get_state(const bh_nav_mission_t *mission);
bh_status_t bh_nav_mission_enter_safe_state(bh_nav_mission_t *mission);

/* Obstacle scenarios */
bh_status_t bh_nav_inject_obstacle(bh_occupancy_grid_t *grid, uint32_t x, uint32_t y);
bh_status_t bh_nav_clear_obstacle(bh_occupancy_grid_t *grid, uint32_t x, uint32_t y);
bh_status_t bh_nav_simulate_blocked_route(bh_nav_mission_t *mission, uint32_t x, uint32_t y,
                                         uint64_t now_ns);

/* Warehouse demonstration */
bh_status_t bh_nav_warehouse_demo(bh_nav_warehouse_report_t *report);

/* Alias-ish convenience names */
bh_status_t bh_grid_init(bh_occupancy_grid_t *grid, uint32_t width, uint32_t height, float cell_size_m);
bh_status_t bh_plan_path(const bh_occupancy_grid_t *grid, uint32_t start_x, uint32_t start_y,
                        uint32_t goal_x, uint32_t goal_y, bh_nav_path_t *path,
                        bh_nav_plan_metrics_t *metrics);
bh_status_t bh_follow_waypoints(bh_waypoint_tracker_t *tracker, const bh_robot_pose_t *pose,
                               uint64_t now_ns, float *linear_velocity_mps,
                               float *angular_velocity_radps);
bh_status_t bh_mission_start(bh_nav_mission_t *mission, float start_x_m, float start_y_m,
                            float goal_x_m, float goal_y_m, uint64_t now_ns);
bh_status_t bh_mission_update(bh_nav_mission_t *mission, const bh_robot_pose_t *pose,
                             uint64_t now_ns, float *linear_velocity_mps,
                             float *angular_velocity_radps);
bh_status_t bh_mission_pause(bh_nav_mission_t *mission);
bh_status_t bh_mission_resume(bh_nav_mission_t *mission);
bh_status_t bh_mission_cancel(bh_nav_mission_t *mission);

#endif
