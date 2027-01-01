#include "navigation.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int nav_finite(float v)
{
    unsigned int u;
    memcpy(&u, &v, sizeof(u));
    return (u & 0x7f800000u) != 0x7f800000u;
}

static float nav_absf(float v) { return v < 0.0f ? -v : v; }
static float nav_sqrtf(float v)
{
    float r, x;
    if (v < 0.0f) v = 0.0f;
    if (v == 0.0f) return 0.0f;
    x = v;
    r = v * 0.5f;
    /* Newton iterations */
    r = 0.5f * (r + v / r);
    r = 0.5f * (r + v / r);
    r = 0.5f * (r + v / r);
    (void)x;
    return r;
}
static float nav_hypotf(float dx, float dy) { return nav_sqrtf(dx*dx + dy*dy); }

static float nav_atan2f(float y, float x)
{
    float a, atan;
    const float PI = 3.14159265358979323846f;
    if (x == 0.0f) {
        if (y > 0.0f) return PI * 0.5f;
        if (y < 0.0f) return -PI * 0.5f;
        return 0.0f;
    }
    a = y / x;
    atan = a / (1.0f + 0.28f * nav_absf(a));
    if (x < 0.0f) {
        if (y >= 0.0f) atan += PI;
        else atan -= PI;
    }
    return atan;
}

static bh_status_t grid_validate_dims(uint32_t width, uint32_t height)
{
    if (width == 0u || height == 0u) return BH_ERR_INVALID_ARGUMENT;
    if (width > BH_NAV_MAX_GRID_DIM || height > BH_NAV_MAX_GRID_DIM) return BH_ERR_INVALID_ARGUMENT;
    return BH_OK;
}

bh_status_t bh_occupancy_grid_init(bh_occupancy_grid_t *grid, uint32_t width, uint32_t height,
                                  float cell_size_m)
{
    if (grid == 0) return BH_ERR_INVALID_ARGUMENT;
    if (grid_validate_dims(width, height) != BH_OK) return BH_ERR_INVALID_ARGUMENT;
    if (!nav_finite(cell_size_m) || cell_size_m <= 0.0f) return BH_ERR_INVALID_ARGUMENT;
    memset(grid, 0, sizeof(*grid));
    grid->width = width;
    grid->height = height;
    grid->cell_size_m = cell_size_m;
    grid->footprint_cells = 0u;
    grid->valid = 1u;
    return BH_OK;
}

bh_status_t bh_grid_init(bh_occupancy_grid_t *grid, uint32_t width, uint32_t height, float cell_size_m)
{
    return bh_occupancy_grid_init(grid, width, height, cell_size_m);
}

bh_status_t bh_occupancy_grid_validate(const bh_occupancy_grid_t *grid)
{
    if (grid == 0 || !grid->valid) return BH_ERR_INVALID_ARGUMENT;
    if (grid_validate_dims(grid->width, grid->height) != BH_OK) return BH_ERR_INVALID_ARGUMENT;
    if (!nav_finite(grid->cell_size_m) || grid->cell_size_m <= 0.0f) return BH_ERR_INVALID_ARGUMENT;
    return BH_OK;
}

bh_status_t bh_occupancy_grid_clear(bh_occupancy_grid_t *grid, bh_nav_cell_t cell)
{
    uint32_t i;
    if (bh_occupancy_grid_validate(grid) != BH_OK) return BH_ERR_INVALID_ARGUMENT;
    if (cell != BH_NAV_CELL_FREE && cell != BH_NAV_CELL_OCCUPIED && cell != BH_NAV_CELL_UNKNOWN)
        return BH_ERR_INVALID_ARGUMENT;
    for (i = 0u; i < grid->width * grid->height; i++) grid->cells[i] = (uint8_t)cell;
    return BH_OK;
}

bh_status_t bh_occupancy_grid_set(bh_occupancy_grid_t *grid, uint32_t x, uint32_t y,
                                 bh_nav_cell_t cell)
{
    if (bh_occupancy_grid_validate(grid) != BH_OK) return BH_ERR_INVALID_ARGUMENT;
    if (!bh_occupancy_grid_in_bounds(grid, x, y)) return BH_ERR_INVALID_ARGUMENT;
    if (cell != BH_NAV_CELL_FREE && cell != BH_NAV_CELL_OCCUPIED && cell != BH_NAV_CELL_UNKNOWN)
        return BH_ERR_INVALID_ARGUMENT;
    grid->cells[y * grid->width + x] = (uint8_t)cell;
    return BH_OK;
}

bh_status_t bh_occupancy_grid_get(const bh_occupancy_grid_t *grid, uint32_t x, uint32_t y,
                                 bh_nav_cell_t *cell)
{
    if (cell == 0 || bh_occupancy_grid_validate(grid) != BH_OK) return BH_ERR_INVALID_ARGUMENT;
    if (!bh_occupancy_grid_in_bounds(grid, x, y)) return BH_ERR_INVALID_ARGUMENT;
    *cell = (bh_nav_cell_t)grid->cells[y * grid->width + x];
    return BH_OK;
}

int bh_occupancy_grid_in_bounds(const bh_occupancy_grid_t *grid, uint32_t x, uint32_t y)
{
    if (grid == 0 || !grid->valid) return 0;
    if (x >= grid->width || y >= grid->height) return 0;
    return 1;
}

bh_status_t bh_occupancy_grid_world_to_cell(const bh_occupancy_grid_t *grid, float x_m, float y_m,
                                           uint32_t *cell_x, uint32_t *cell_y)
{
    float fx, fy;
    int ix, iy;
    if (cell_x == 0 || cell_y == 0 || bh_occupancy_grid_validate(grid) != BH_OK) return BH_ERR_INVALID_ARGUMENT;
    if (!nav_finite(x_m) || !nav_finite(y_m)) return BH_ERR_INVALID_ARGUMENT;
    fx = (x_m - grid->origin_x_m) / grid->cell_size_m;
    fy = (y_m - grid->origin_y_m) / grid->cell_size_m;
    ix = (int)fx;
    if ((float)ix > fx) ix--;
    iy = (int)fy;
    if ((float)iy > fy) iy--;
    if (ix < 0 || iy < 0) return BH_ERR_INVALID_ARGUMENT;
    if ((uint32_t)ix >= grid->width || (uint32_t)iy >= grid->height) return BH_ERR_INVALID_ARGUMENT;
    *cell_x = (uint32_t)ix;
    *cell_y = (uint32_t)iy;
    return BH_OK;
}

bh_status_t bh_occupancy_grid_cell_to_world(const bh_occupancy_grid_t *grid, uint32_t cell_x,
                                           uint32_t cell_y, float *x_m, float *y_m)
{
    if (x_m == 0 || y_m == 0 || bh_occupancy_grid_validate(grid) != BH_OK) return BH_ERR_INVALID_ARGUMENT;
    if (!bh_occupancy_grid_in_bounds(grid, cell_x, cell_y)) return BH_ERR_INVALID_ARGUMENT;
    *x_m = grid->origin_x_m + ((float)cell_x + 0.5f) * grid->cell_size_m;
    *y_m = grid->origin_y_m + ((float)cell_y + 0.5f) * grid->cell_size_m;
    return BH_OK;
}

bh_status_t bh_occupancy_grid_set_footprint(bh_occupancy_grid_t *grid, uint32_t footprint_cells)
{
    if (bh_occupancy_grid_validate(grid) != BH_OK) return BH_ERR_INVALID_ARGUMENT;
    if (footprint_cells > BH_NAV_MAX_GRID_DIM) return BH_ERR_INVALID_ARGUMENT;
    grid->footprint_cells = footprint_cells;
    return BH_OK;
}

/* Path planning */
bh_status_t bh_path_planner_init(bh_path_planner_t *planner, uint32_t max_iterations)
{
    if (planner == 0) return BH_ERR_INVALID_ARGUMENT;
    if (max_iterations == 0u) max_iterations = BH_NAV_MAX_GRID_CELLS;
    if (max_iterations > BH_NAV_MAX_GRID_CELLS * 4u) return BH_ERR_INVALID_ARGUMENT;
    memset(planner, 0, sizeof(*planner));
    planner->max_iterations = max_iterations;
    planner->tie_break = 1u;
    planner->valid = 1u;
    return BH_OK;
}

bh_status_t bh_path_clear(bh_nav_path_t *path)
{
    if (path == 0) return BH_ERR_INVALID_ARGUMENT;
    memset(path, 0, sizeof(*path));
    return BH_OK;
}

static int cell_blocked(const bh_occupancy_grid_t *grid, uint32_t x, uint32_t y, uint32_t footprint)
{
    uint32_t fx, fy;
    if (!bh_occupancy_grid_in_bounds(grid, x, y)) return 1;
    if (grid->cells[y * grid->width + x] == BH_NAV_CELL_OCCUPIED) return 1;
    /* footprint clearance */
    for (fy = 0; fy <= footprint && fy < grid->height; fy++) {
        for (fx = 0; fx <= footprint && fx < grid->width; fx++) {
            uint32_t cx = (x >= fx) ? x - fx : 0u;
            uint32_t cy = (y >= fy) ? y - fy : 0u;
            if (cx < grid->width && cy < grid->height) {
                if (grid->cells[cy * grid->width + cx] == BH_NAV_CELL_OCCUPIED) return 1;
            }
            if (x + fx < grid->width && y + fy < grid->height) {
                if (grid->cells[(y+fy)*grid->width + (x+fx)] == BH_NAV_CELL_OCCUPIED) return 1;
            }
        }
    }
    return 0;
}

/* A* fixed workspace */
typedef struct {
    float g;
    float f;
    int32_t parent;
    uint8_t closed;
    uint8_t open;
} nav_node_t;

bh_status_t bh_path_plan_a_star(const bh_occupancy_grid_t *grid, uint32_t start_x, uint32_t start_y,
                               uint32_t goal_x, uint32_t goal_y, bh_nav_path_t *path,
                               bh_nav_plan_metrics_t *metrics)
{
    nav_node_t nodes[BH_NAV_MAX_GRID_CELLS];
    uint32_t open_list[BH_NAV_MAX_GRID_CELLS];
    uint32_t open_count = 0u;
    uint32_t visited = 0u;
    uint32_t i, iterations = 0u, max_iter;
    uint8_t exhausted = 0u, unreachable = 0u;
    uint64_t t0 = 0u; /* host timing not available; leave 0 */

    if (path == 0) return BH_ERR_INVALID_ARGUMENT;
    if (bh_occupancy_grid_validate(grid) != BH_OK) return BH_ERR_INVALID_ARGUMENT;
    if (!bh_occupancy_grid_in_bounds(grid, start_x, start_y)) return BH_ERR_INVALID_ARGUMENT;
    if (!bh_occupancy_grid_in_bounds(grid, goal_x, goal_y)) return BH_ERR_INVALID_ARGUMENT;
    if (grid->cells[start_y * grid->width + start_x] == BH_NAV_CELL_OCCUPIED) return BH_ERR_INVALID_ARGUMENT;
    if (grid->cells[goal_y * grid->width + goal_x] == BH_NAV_CELL_OCCUPIED) return BH_ERR_INVALID_ARGUMENT;

    bh_path_clear(path);
    if (metrics) memset(metrics, 0, sizeof(*metrics));

    max_iter = BH_NAV_MAX_GRID_CELLS * 4u;

    for (i = 0u; i < grid->width * grid->height; i++) {
        nodes[i].g = 1e9f;
        nodes[i].f = 1e9f;
        nodes[i].parent = -1;
        nodes[i].closed = 0u;
        nodes[i].open = 0u;
    }

    {
        uint32_t start_idx = start_y * grid->width + start_x;
        uint32_t goal_idx = goal_y * grid->width + goal_x;
        nodes[start_idx].g = 0.0f;
        nodes[start_idx].f = nav_hypotf((float)goal_x - (float)start_x, (float)goal_y - (float)start_y);
        nodes[start_idx].open = 1u;
        open_list[open_count++] = start_idx;

        while (open_count > 0u && iterations < max_iter) {
            /* select lowest f, tie-break by index */
            uint32_t best_pos = 0u;
            uint32_t current;
            uint32_t nx, ny, idx;
            float best_f = nodes[open_list[0]].f;
            uint32_t best_idx = open_list[0];
            for (i = 1u; i < open_count; i++) {
                uint32_t oi = open_list[i];
                if (nodes[oi].f < best_f - 1e-9f || (nodes[oi].f <= best_f + 1e-9f && oi < best_idx)) {
                    best_f = nodes[oi].f;
                    best_idx = oi;
                    best_pos = i;
                }
            }
            /* remove best */
            current = best_idx;
            for (i = best_pos; i + 1u < open_count; i++) open_list[i] = open_list[i+1];
            open_count--;
            nodes[current].open = 0u;
            nodes[current].closed = 1u;
            visited++;

            if (current == goal_idx) break;

            idx = current;
            nx = idx % grid->width;
            ny = idx / grid->width;

            /* neighbors 4-dir + diagonals? Use 4-dir for predictable */
            {
                int dxs[4] = {1,-1,0,0};
                int dys[4] = {0,0,1,-1};
                int d;
                for (d = 0; d < 4; d++) {
                    int nnx = (int)nx + dxs[d];
                    int nny = (int)ny + dys[d];
                    uint32_t nidx;
                    float ng, heuristic;
                    if (nnx < 0 || nny < 0) continue;
                    if ((uint32_t)nnx >= grid->width || (uint32_t)nny >= grid->height) continue;
                    nidx = (uint32_t)nny * grid->width + (uint32_t)nnx;
                    if (nodes[nidx].closed) continue;
                    if (cell_blocked(grid, (uint32_t)nnx, (uint32_t)nny, grid->footprint_cells)) continue;
                    ng = nodes[current].g + 1.0f;
                    if (ng + 1e-9f < nodes[nidx].g) {
                        nodes[nidx].g = ng;
                        heuristic = nav_hypotf((float)goal_x - (float)nnx, (float)goal_y - (float)nny);
                        nodes[nidx].f = ng + heuristic;
                        nodes[nidx].parent = (int32_t)current;
                        if (!nodes[nidx].open) {
                            if (open_count < BH_NAV_MAX_GRID_CELLS) {
                                nodes[nidx].open = 1u;
                                open_list[open_count++] = nidx;
                            }
                        }
                    }
                }
            }
            iterations++;
        }

        if (nodes[goal_idx].parent == -1 && start_idx != goal_idx) {
            /* maybe unreachable */
            if (nodes[goal_idx].g > 1e8f) unreachable = 1u;
        }
    }

    /* Reconstruct path */
    if (!unreachable) {
        uint32_t idx = goal_y * grid->width + goal_x;
        uint32_t seq[BH_NAV_MAX_PATH];
        uint32_t seq_count = 0u;
        while (idx != (start_y * grid->width + start_x) && seq_count < BH_NAV_MAX_PATH) {
            seq[seq_count++] = idx;
            if (nodes[idx].parent < 0) { unreachable = 1u; break; }
            idx = (uint32_t)nodes[idx].parent;
        }
        if (!unreachable) {
            seq[seq_count++] = start_y * grid->width + start_x;
            /* reverse */
            if (seq_count > BH_NAV_MAX_PATH) { exhausted = 1u; seq_count = BH_NAV_MAX_PATH; }
            path->count = seq_count;
            for (i = 0u; i < seq_count; i++) {
                uint32_t cell = seq[seq_count - 1u - i];
                uint32_t cx = cell % grid->width;
                uint32_t cy = cell / grid->width;
                bh_occupancy_grid_cell_to_world(grid, cx, cy, &path->points[i].x_m, &path->points[i].y_m);
                path->points[i].grid_x = cx;
                path->points[i].grid_y = cy;
            }
            path->valid = 1u;
            /* distance */
            path->total_distance_m = 0.0f;
            for (i = 1u; i < path->count; i++) {
                path->total_distance_m += nav_hypotf(path->points[i].x_m - path->points[i-1].x_m,
                                                    path->points[i].y_m - path->points[i-1].y_m);
            }
        }
    }

    if (unreachable) path->valid = 0u;

    if (metrics) {
        metrics->visited_nodes = visited;
        metrics->path_length = path->count;
        metrics->planned_distance_m = path->total_distance_m;
        metrics->replans = 0u;
        metrics->planning_time_ns = 0u;
        metrics->exhausted = exhausted;
        metrics->unreachable = unreachable;
    }

    if (exhausted) return BH_ERR_OVERFLOW;
    if (unreachable) return BH_ERR_NOT_FOUND;
    return BH_OK;
}

bh_status_t bh_path_plan(const bh_occupancy_grid_t *grid, const bh_path_planner_t *planner,
                        uint32_t start_x, uint32_t start_y, uint32_t goal_x, uint32_t goal_y,
                        bh_nav_path_t *path, bh_nav_plan_metrics_t *metrics)
{
    (void)planner;
    return bh_path_plan_a_star(grid, start_x, start_y, goal_x, goal_y, path, metrics);
}

bh_status_t bh_plan_path(const bh_occupancy_grid_t *grid, uint32_t start_x, uint32_t start_y,
                        uint32_t goal_x, uint32_t goal_y, bh_nav_path_t *path,
                        bh_nav_plan_metrics_t *metrics)
{
    return bh_path_plan_a_star(grid, start_x, start_y, goal_x, goal_y, path, metrics);
}

bh_status_t bh_path_smooth(const bh_occupancy_grid_t *grid, bh_nav_path_t *path)
{
    (void)grid;
    if (path == 0) return BH_ERR_INVALID_ARGUMENT;
    return BH_OK;
}

int bh_path_collides(const bh_occupancy_grid_t *grid, const bh_nav_path_t *path)
{
    uint32_t i;
    if (bh_occupancy_grid_validate(grid) != BH_OK || path == 0 || !path->valid) return 1;
    for (i = 0u; i < path->count; i++) {
        uint32_t cx = path->points[i].grid_x;
        uint32_t cy = path->points[i].grid_y;
        if (!bh_occupancy_grid_in_bounds(grid, cx, cy)) return 1;
        if (grid->cells[cy * grid->width + cx] == BH_NAV_CELL_OCCUPIED) return 1;
    }
    return 0;
}

/* Waypoint tracking */
bh_status_t bh_waypoint_tracker_init(bh_waypoint_tracker_t *tracker, const bh_robot_config_t *config,
                                   float destination_tolerance_m, float heading_tolerance_rad,
                                   float max_linear_velocity_mps, float max_angular_velocity_radps,
                                   uint64_t timeout_ns)
{
    bh_robot_config_t c;
    if (tracker == 0) return BH_ERR_INVALID_ARGUMENT;
    c = (config != 0 && config->valid) ? *config : (bh_robot_config_t){0};
    if (config == 0 || !config->valid) {
        bh_robot_config_default(&c);
    }
    if (bh_robot_config_validate(&c) != BH_OK) return BH_ERR_INVALID_ARGUMENT;
    if (!nav_finite(destination_tolerance_m) || destination_tolerance_m < 0.0f) return BH_ERR_INVALID_ARGUMENT;
    if (!nav_finite(heading_tolerance_rad) || heading_tolerance_rad < 0.0f) return BH_ERR_INVALID_ARGUMENT;
    if (!nav_finite(max_linear_velocity_mps) || max_linear_velocity_mps < 0.0f) return BH_ERR_INVALID_ARGUMENT;
    if (!nav_finite(max_angular_velocity_radps) || max_angular_velocity_radps < 0.0f) return BH_ERR_INVALID_ARGUMENT;
    memset(tracker, 0, sizeof(*tracker));
    tracker->config = c;
    tracker->destination_tolerance_m = destination_tolerance_m > 0.0f ? destination_tolerance_m : 0.1f;
    tracker->heading_tolerance_rad = heading_tolerance_rad > 0.0f ? heading_tolerance_rad : 0.1f;
    tracker->max_linear_velocity_mps = max_linear_velocity_mps > 0.0f ? max_linear_velocity_mps : c.max_linear_velocity_mps;
    tracker->max_angular_velocity_radps = max_angular_velocity_radps > 0.0f ? max_angular_velocity_radps : c.max_angular_velocity_radps;
    tracker->timeout_ns = timeout_ns;
    tracker->linear_gain = 0.8f;
    tracker->angular_gain = 1.5f;
    tracker->valid = 1u;
    return BH_OK;
}

bh_status_t bh_waypoint_tracker_set_path(bh_waypoint_tracker_t *tracker, const bh_nav_path_t *path)
{
    if (tracker == 0 || !tracker->valid) return BH_ERR_INVALID_ARGUMENT;
    if (path == 0 || !path->valid || path->count == 0u) return BH_ERR_INVALID_ARGUMENT;
    tracker->path = *path;
    tracker->current_index = 0u;
    tracker->arrived = 0u;
    tracker->timed_out = 0u;
    tracker->invalid_pose = 0u;
    tracker->has_start_time = 0u;
    tracker->progression_count = 0u;
    return BH_OK;
}

bh_status_t bh_waypoint_tracker_reset(bh_waypoint_tracker_t *tracker)
{
    if (tracker == 0) return BH_ERR_INVALID_ARGUMENT;
    tracker->current_index = 0u;
    tracker->arrived = 0u;
    tracker->timed_out = 0u;
    tracker->invalid_pose = 0u;
    tracker->has_start_time = 0u;
    tracker->progression_count = 0u;
    return BH_OK;
}

bh_status_t bh_waypoint_tracker_update(bh_waypoint_tracker_t *tracker, const bh_robot_pose_t *pose,
                                     uint64_t now_ns, float *linear_velocity_mps,
                                     float *angular_velocity_radps)
{
    float dx, dy, dist, heading_to_target, heading_error;
    bh_nav_point_t target;
    if (tracker == 0 || !tracker->valid) return BH_ERR_INVALID_ARGUMENT;
    if (pose == 0 || !pose->valid || !pose->estimation_valid) {
        tracker->invalid_pose = 1u;
        if (linear_velocity_mps) *linear_velocity_mps = 0.0f;
        if (angular_velocity_radps) *angular_velocity_radps = 0.0f;
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (linear_velocity_mps == 0 || angular_velocity_radps == 0) return BH_ERR_INVALID_ARGUMENT;
    if (tracker->path.count == 0u) return BH_ERR_INVALID_ARGUMENT;

    if (!tracker->has_start_time) {
        tracker->start_time_ns = now_ns;
        tracker->has_start_time = 1u;
    }
    if (tracker->timeout_ns > 0u && now_ns >= tracker->start_time_ns &&
        (now_ns - tracker->start_time_ns) > tracker->timeout_ns) {
        tracker->timed_out = 1u;
        *linear_velocity_mps = 0.0f;
        *angular_velocity_radps = 0.0f;
        return BH_ERR_TIMEOUT;
    }

    if (tracker->current_index >= tracker->path.count) tracker->current_index = tracker->path.count - 1u;
    target = tracker->path.points[tracker->current_index];
    dx = target.x_m - pose->x_m;
    dy = target.y_m - pose->y_m;
    dist = nav_hypotf(dx, dy);
    heading_to_target = nav_atan2f(dy, dx);
    heading_error = heading_to_target - pose->theta_rad;
    /* normalize to [-pi,pi] */
    while (heading_error > 3.14159265f) heading_error -= 6.2831853f;
    while (heading_error < -3.14159265f) heading_error += 6.2831853f;

    if (dist <= tracker->destination_tolerance_m) {
        /* advance waypoint */
        if (tracker->current_index + 1u < tracker->path.count) {
            tracker->current_index++;
            tracker->progression_count++;
            target = tracker->path.points[tracker->current_index];
            dx = target.x_m - pose->x_m;
            dy = target.y_m - pose->y_m;
            dist = nav_hypotf(dx, dy);
            heading_to_target = nav_atan2f(dy, dx);
            heading_error = heading_to_target - pose->theta_rad;
            while (heading_error > 3.14159265f) heading_error -= 6.2831853f;
            while (heading_error < -3.14159265f) heading_error += 6.2831853f;
        } else {
            tracker->arrived = 1u;
            *linear_velocity_mps = 0.0f;
            *angular_velocity_radps = 0.0f;
            return BH_OK;
        }
    }

    if (nav_absf(heading_error) > tracker->heading_tolerance_rad) {
        *linear_velocity_mps = 0.0f;
        *angular_velocity_radps = tracker->angular_gain * heading_error;
        if (*angular_velocity_radps > tracker->max_angular_velocity_radps) *angular_velocity_radps = tracker->max_angular_velocity_radps;
        if (*angular_velocity_radps < -tracker->max_angular_velocity_radps) *angular_velocity_radps = -tracker->max_angular_velocity_radps;
    } else {
        *linear_velocity_mps = tracker->linear_gain * dist;
        if (*linear_velocity_mps > tracker->max_linear_velocity_mps) *linear_velocity_mps = tracker->max_linear_velocity_mps;
        *angular_velocity_radps = tracker->angular_gain * heading_error;
        if (*angular_velocity_radps > tracker->max_angular_velocity_radps) *angular_velocity_radps = tracker->max_angular_velocity_radps;
        if (*angular_velocity_radps < -tracker->max_angular_velocity_radps) *angular_velocity_radps = -tracker->max_angular_velocity_radps;
    }

    /* Clamp linear */
    if (*linear_velocity_mps > tracker->max_linear_velocity_mps) *linear_velocity_mps = tracker->max_linear_velocity_mps;
    if (*linear_velocity_mps < -tracker->max_linear_velocity_mps) *linear_velocity_mps = -tracker->max_linear_velocity_mps;

    return BH_OK;
}

bh_status_t bh_follow_waypoints(bh_waypoint_tracker_t *tracker, const bh_robot_pose_t *pose,
                               uint64_t now_ns, float *linear_velocity_mps,
                               float *angular_velocity_radps)
{
    return bh_waypoint_tracker_update(tracker, pose, now_ns, linear_velocity_mps, angular_velocity_radps);
}

bh_status_t bh_waypoint_tracker_get_status(const bh_waypoint_tracker_t *tracker, uint8_t *arrived,
                                         uint8_t *timed_out, uint8_t *invalid_pose,
                                         uint32_t *current_index)
{
    if (tracker == 0) return BH_ERR_INVALID_ARGUMENT;
    if (arrived) *arrived = tracker->arrived;
    if (timed_out) *timed_out = tracker->timed_out;
    if (invalid_pose) *invalid_pose = tracker->invalid_pose;
    if (current_index) *current_index = tracker->current_index;
    return BH_OK;
}

/* Mission */
bh_status_t bh_nav_mission_init(bh_nav_mission_t *mission, bh_occupancy_grid_t *grid,
                                const bh_robot_config_t *config, uint32_t max_replans)
{
    if (mission == 0) return BH_ERR_INVALID_ARGUMENT;
    if (grid == 0 || bh_occupancy_grid_validate(grid) != BH_OK) return BH_ERR_INVALID_ARGUMENT;
    memset(mission, 0, sizeof(*mission));
    mission->grid = grid;
    mission->state = BH_NAV_MISSION_IDLE;
    mission->max_replans = max_replans == 0u ? BH_NAV_MAX_REPLANS : max_replans;
    if (mission->max_replans > BH_NAV_MAX_REPLANS) mission->max_replans = BH_NAV_MAX_REPLANS;
    bh_path_planner_init(&mission->planner, BH_NAV_MAX_GRID_CELLS * 2u);
    bh_waypoint_tracker_init(&mission->tracker, config, 0.15f, 0.2f, 0.5f, 1.0f, 10000000000ull);
    mission->valid = 1u;
    return BH_OK;
}

static bh_status_t mission_plan(bh_nav_mission_t *mission, uint64_t now_ns)
{
    bh_nav_plan_metrics_t metrics;
    bh_status_t st;
    uint32_t sx, sy, gx, gy;
    if (bh_occupancy_grid_world_to_cell(mission->grid, mission->start.x_m, mission->start.y_m, &sx, &sy) != BH_OK) {
        mission->state = BH_NAV_MISSION_FAILED;
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (bh_occupancy_grid_world_to_cell(mission->grid, mission->goal.x_m, mission->goal.y_m, &gx, &gy) != BH_OK) {
        mission->state = BH_NAV_MISSION_FAILED;
        return BH_ERR_INVALID_ARGUMENT;
    }
    mission->state = BH_NAV_MISSION_PLANNING;
    st = bh_path_plan(mission->grid, &mission->planner, sx, sy, gx, gy, &mission->current_path, &metrics);
    if (st != BH_OK) {
        mission->state = BH_NAV_MISSION_FAILED;
        return st;
    }
    if (bh_path_collides(mission->grid, &mission->current_path)) {
        mission->collision_count++;
        mission->state = BH_NAV_MISSION_FAILED;
        return BH_ERR_FAULT;
    }
    bh_waypoint_tracker_set_path(&mission->tracker, &mission->current_path);
    mission->state = BH_NAV_MISSION_EXECUTING;
    (void)now_ns;
    return BH_OK;
}

bh_status_t bh_nav_mission_start(bh_nav_mission_t *mission, float start_x_m, float start_y_m,
                                float goal_x_m, float goal_y_m, uint64_t now_ns)
{
    if (mission == 0 || !mission->valid) return BH_ERR_INVALID_ARGUMENT;
    if (!nav_finite(start_x_m) || !nav_finite(start_y_m) || !nav_finite(goal_x_m) || !nav_finite(goal_y_m))
        return BH_ERR_INVALID_ARGUMENT;
    mission->start.x_m = start_x_m;
    mission->start.y_m = start_y_m;
    mission->goal.x_m = goal_x_m;
    mission->goal.y_m = goal_y_m;
    mission->has_goal = 1u;
    mission->replan_count = 0u;
    mission->safe_state = 0u;
    mission->last_fault = 0u;
    mission->collision_count = 0u;
    mission->started_ns = now_ns;
    mission->has_started = 1u;
    mission->destination_error_m = 0.0f;
    mission->heading_error_rad = 0.0f;
    return mission_plan(mission, now_ns);
}

bh_status_t bh_mission_start(bh_nav_mission_t *mission, float start_x_m, float start_y_m,
                            float goal_x_m, float goal_y_m, uint64_t now_ns)
{
    return bh_nav_mission_start(mission, start_x_m, start_y_m, goal_x_m, goal_y_m, now_ns);
}

bh_status_t bh_nav_mission_update(bh_nav_mission_t *mission, const bh_robot_pose_t *pose,
                                 uint64_t now_ns, float *linear_velocity_mps,
                                 float *angular_velocity_radps)
{
    uint8_t arrived, timed_out, invalid_pose;
    uint32_t idx;
    float er;
    if (mission == 0 || !mission->valid) return BH_ERR_INVALID_ARGUMENT;
    if (linear_velocity_mps == 0 || angular_velocity_radps == 0) return BH_ERR_INVALID_ARGUMENT;
    if (mission->state == BH_NAV_MISSION_PAUSED) {
        *linear_velocity_mps = 0.0f;
        *angular_velocity_radps = 0.0f;
        return BH_OK;
    }
    if (mission->state == BH_NAV_MISSION_FAILED || mission->state == BH_NAV_MISSION_SIMULATED_SAFE_STATE) {
        *linear_velocity_mps = 0.0f;
        *angular_velocity_radps = 0.0f;
        return BH_ERR_FAULT;
    }
    if (mission->state == BH_NAV_MISSION_COMPLETED) {
        *linear_velocity_mps = 0.0f;
        *angular_velocity_radps = 0.0f;
        return BH_OK;
    }
    if (mission->state != BH_NAV_MISSION_EXECUTING && mission->state != BH_NAV_MISSION_REPLANNING) {
        *linear_velocity_mps = 0.0f;
        *angular_velocity_radps = 0.0f;
        return BH_ERR_INVALID_ARGUMENT;
    }

    mission->state = BH_NAV_MISSION_EXECUTING;
    if (bh_waypoint_tracker_update(&mission->tracker, pose, now_ns, linear_velocity_mps, angular_velocity_radps) != BH_OK) {
        /* fault */
        mission->state = BH_NAV_MISSION_FAILED;
        *linear_velocity_mps = 0.0f;
        *angular_velocity_radps = 0.0f;
        return BH_ERR_FAULT;
    }
    bh_waypoint_tracker_get_status(&mission->tracker, &arrived, &timed_out, &invalid_pose, &idx);
    if (invalid_pose) {
        mission->state = BH_NAV_MISSION_SIMULATED_SAFE_STATE;
        mission->safe_state = 1u;
        *linear_velocity_mps = 0.0f;
        *angular_velocity_radps = 0.0f;
        return BH_ERR_FAULT;
    }
    if (timed_out) {
        mission->state = BH_NAV_MISSION_FAILED;
        *linear_velocity_mps = 0.0f;
        *angular_velocity_radps = 0.0f;
        return BH_ERR_TIMEOUT;
    }
    if (arrived) {
        mission->state = BH_NAV_MISSION_COMPLETED;
        if (pose) {
            mission->destination_error_m = nav_hypotf(pose->x_m - mission->goal.x_m, pose->y_m - mission->goal.y_m);
            mission->heading_error_rad = pose->theta_rad;
        }
        *linear_velocity_mps = 0.0f;
        *angular_velocity_radps = 0.0f;
    }
    (void)er;
    return BH_OK;
}

bh_status_t bh_mission_update(bh_nav_mission_t *mission, const bh_robot_pose_t *pose,
                             uint64_t now_ns, float *linear_velocity_mps,
                             float *angular_velocity_radps)
{
    return bh_nav_mission_update(mission, pose, now_ns, linear_velocity_mps, angular_velocity_radps);
}

bh_status_t bh_nav_mission_pause(bh_nav_mission_t *mission)
{
    if (mission == 0 || !mission->valid) return BH_ERR_INVALID_ARGUMENT;
    if (mission->state == BH_NAV_MISSION_EXECUTING || mission->state == BH_NAV_MISSION_REPLANNING) {
        mission->state = BH_NAV_MISSION_PAUSED;
    }
    return BH_OK;
}

bh_status_t bh_mission_pause(bh_nav_mission_t *mission) { return bh_nav_mission_pause(mission); }

bh_status_t bh_nav_mission_resume(bh_nav_mission_t *mission)
{
    if (mission == 0 || !mission->valid) return BH_ERR_INVALID_ARGUMENT;
    if (mission->state == BH_NAV_MISSION_PAUSED) {
        mission->state = BH_NAV_MISSION_EXECUTING;
    }
    if (mission->state == BH_NAV_MISSION_SIMULATED_SAFE_STATE) {
        return BH_ERR_FAULT; /* requires recovery */
    }
    return BH_OK;
}

bh_status_t bh_mission_resume(bh_nav_mission_t *mission) { return bh_nav_mission_resume(mission); }

bh_status_t bh_nav_mission_cancel(bh_nav_mission_t *mission)
{
    if (mission == 0 || !mission->valid) return BH_ERR_INVALID_ARGUMENT;
    mission->state = BH_NAV_MISSION_FAILED;
    mission->safe_state = 0u;
    return BH_OK;
}

bh_status_t bh_mission_cancel(bh_nav_mission_t *mission) { return bh_nav_mission_cancel(mission); }

bh_status_t bh_nav_mission_replan(bh_nav_mission_t *mission, uint64_t now_ns)
{
    if (mission == 0 || !mission->valid) return BH_ERR_INVALID_ARGUMENT;
    if (mission->replan_count >= mission->max_replans) {
        mission->state = BH_NAV_MISSION_FAILED;
        return BH_ERR_OVERFLOW;
    }
    mission->replan_count++;
    mission->state = BH_NAV_MISSION_REPLANNING;
    return mission_plan(mission, now_ns);
}

bh_nav_mission_state_t bh_nav_mission_get_state(const bh_nav_mission_t *mission)
{
    if (mission == 0) return BH_NAV_MISSION_FAILED;
    return mission->state;
}

bh_status_t bh_nav_mission_enter_safe_state(bh_nav_mission_t *mission)
{
    if (mission == 0 || !mission->valid) return BH_ERR_INVALID_ARGUMENT;
    mission->state = BH_NAV_MISSION_SIMULATED_SAFE_STATE;
    mission->safe_state = 1u;
    return BH_OK;
}

/* Obstacle scenarios */
bh_status_t bh_nav_inject_obstacle(bh_occupancy_grid_t *grid, uint32_t x, uint32_t y)
{
    return bh_occupancy_grid_set(grid, x, y, BH_NAV_CELL_OCCUPIED);
}

bh_status_t bh_nav_clear_obstacle(bh_occupancy_grid_t *grid, uint32_t x, uint32_t y)
{
    return bh_occupancy_grid_set(grid, x, y, BH_NAV_CELL_FREE);
}

bh_status_t bh_nav_simulate_blocked_route(bh_nav_mission_t *mission, uint32_t x, uint32_t y,
                                         uint64_t now_ns)
{
    if (mission == 0 || mission->grid == 0) return BH_ERR_INVALID_ARGUMENT;
    bh_nav_inject_obstacle(mission->grid, x, y);
    if (mission->current_path.valid && bh_path_collides(mission->grid, &mission->current_path)) {
        mission->collision_count++;
        /* replan */
        return bh_nav_mission_replan(mission, now_ns);
    }
    return BH_OK;
}

/* Warehouse demo */
bh_status_t bh_nav_warehouse_demo(bh_nav_warehouse_report_t *report)
{
    bh_occupancy_grid_t grid;
    bh_robot_config_t cfg;
    bh_nav_mission_t mission;
    bh_robot_pose_t pose;
    bh_nav_path_t path;
    bh_nav_plan_metrics_t metrics;
    float lin, ang;
    uint32_t i;
    int dests[3][2] = {{5,5},{10,2},{3,8}};

    if (report == 0) return BH_ERR_INVALID_ARGUMENT;
    memset(report, 0, sizeof(*report));

    bh_robot_config_default(&cfg);
    bh_occupancy_grid_init(&grid, 16, 16, 0.5f);
    bh_occupancy_grid_clear(&grid, BH_NAV_CELL_FREE);
    /* shelves */
    for (i = 0; i < 16; i++) {
        bh_occupancy_grid_set(&grid, 7, i, BH_NAV_CELL_OCCUPIED);
        bh_occupancy_grid_set(&grid, 12, i, BH_NAV_CELL_OCCUPIED);
    }
    /* openings */
    bh_occupancy_grid_set(&grid, 7, 4, BH_NAV_CELL_FREE);
    bh_occupancy_grid_set(&grid, 7, 10, BH_NAV_CELL_FREE);
    bh_occupancy_grid_set(&grid, 12, 6, BH_NAV_CELL_FREE);

    bh_nav_mission_init(&mission, &grid, &cfg, 4u);

    pose = (bh_robot_pose_t){0};
    pose.x_m = 0.25f; pose.y_m = 0.25f; pose.theta_rad = 0.0f; pose.valid = 1u; pose.estimation_valid = 1u;

    /* destination 1 */
    bh_nav_mission_start(&mission, 0.25f, 0.25f, 2.75f, 2.75f, 1000000ull);
    for (i = 0; i < 200u; i++) {
        bh_nav_mission_update(&mission, &pose, 1000000ull + (uint64_t)i*10000000ull, &lin, &ang);
        /* advance pose slightly toward goal */
        pose.x_m += 0.01f; pose.y_m += 0.01f;
        if (mission.state == BH_NAV_MISSION_COMPLETED) break;
    }
    report->completed_destinations = (mission.state == BH_NAV_MISSION_COMPLETED) ? 1u : 0u;

    /* replanning scenario: block route */
    mission.state = BH_NAV_MISSION_EXECUTING;
    bh_nav_simulate_blocked_route(&mission, 7, 4, 5000000ull);
    report->replans = mission.replan_count;

    /* unreachable destination */
    {
        bh_nav_mission_t m2;
        bh_nav_mission_init(&m2, &grid, &cfg, 2u);
        bh_occupancy_grid_set(&grid, 15, 15, BH_NAV_CELL_OCCUPIED);
        /* surround 15,15? just set goal occupied */
        bh_occupancy_grid_set(&grid, 15, 14, BH_NAV_CELL_OCCUPIED);
        if (bh_nav_mission_start(&m2, 0.25f,0.25f, 7.75f,7.75f, 1000ull) != BH_OK) {
            /* failed */
        }
    }

    snprintf(report->text, sizeof(report->text),
             "warehouse_demo completed=%u replans=%u collisions=%u\n",
             report->completed_destinations, report->replans, mission.collision_count);
    report->collisions = mission.collision_count;
    report->final_error_m = mission.destination_error_m;
    return BH_OK;
}
