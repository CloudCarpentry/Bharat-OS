#include "fleet_oracle.h"

#include <string.h>

static int oracle_finite(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return (bits & 0x7f800000u) != 0x7f800000u;
}

static float oracle_absf(float value)
{
    return value < 0.0f ? -value : value;
}

static float oracle_sqrtf(float value)
{
    float r;
    uint32_t i;
    if (!(value > 0.0f)) {
        return 0.0f;
    }
    r = value * 0.5f;
    for (i = 0u; i < 8u; i++) {
        r = 0.5f * (r + value / r);
    }
    return r;
}

static float segment_point_distance(float ax, float ay, float bx, float by,
                                    float px, float py)
{
    float dx = bx - ax;
    float dy = by - ay;
    float length_sq = dx * dx + dy * dy;
    float t;
    float cx;
    float cy;
    float ex;
    float ey;
    if (length_sq <= 1e-12f) {
        ex = px - ax;
        ey = py - ay;
        return oracle_sqrtf(ex * ex + ey * ey);
    }
    t = ((px - ax) * dx + (py - ay) * dy) / length_sq;
    if (t < 0.0f) {
        t = 0.0f;
    } else if (t > 1.0f) {
        t = 1.0f;
    }
    cx = ax + t * dx;
    cy = ay + t * dy;
    ex = px - cx;
    ey = py - cy;
    return oracle_sqrtf(ex * ex + ey * ey);
}

static float cross2(float ax, float ay, float bx, float by)
{
    return ax * by - ay * bx;
}

static int segments_intersect(float ax, float ay, float bx, float by,
                              float cx, float cy, float dx, float dy)
{
    float d1 = cross2(dx - cx, dy - cy, ax - cx, ay - cy);
    float d2 = cross2(dx - cx, dy - cy, bx - cx, by - cy);
    float d3 = cross2(bx - ax, by - ay, cx - ax, cy - ay);
    float d4 = cross2(bx - ax, by - ay, dx - ax, dy - ay);
    if (((d1 > 0.0f && d2 < 0.0f) || (d1 < 0.0f && d2 > 0.0f)) &&
        ((d3 > 0.0f && d4 < 0.0f) || (d3 < 0.0f && d4 > 0.0f))) {
        return 1;
    }
    return 0;
}

static float segment_segment_distance(float ax, float ay, float bx, float by,
                                      float cx, float cy, float dx, float dy)
{
    float d1;
    float d2;
    float d3;
    float d4;
    if (segments_intersect(ax, ay, bx, by, cx, cy, dx, dy)) {
        return 0.0f;
    }
    d1 = segment_point_distance(ax, ay, bx, by, cx, cy);
    d2 = segment_point_distance(ax, ay, bx, by, dx, dy);
    d3 = segment_point_distance(cx, cy, dx, dy, ax, ay);
    d4 = segment_point_distance(cx, cy, dx, dy, bx, by);
    if (d2 < d1) d1 = d2;
    if (d3 < d1) d1 = d3;
    if (d4 < d1) d1 = d4;
    return d1;
}

static int oracle_pose_changed(const bh_fleet_oracle_entry_t *entry,
                               const bh_fleet_observation_robot_t *robot)
{
    if (entry->cell_x != robot->cell_x || entry->cell_y != robot->cell_y) {
        return 1;
    }
    if (oracle_absf(entry->x_m - robot->x_m) > 1e-4f ||
        oracle_absf(entry->y_m - robot->y_m) > 1e-4f) {
        return 1;
    }
    return 0;
}

void bh_fleet_oracle_init(bh_fleet_oracle_t *oracle, float cell_size_m,
                          float min_separation_m)
{
    if (oracle == 0) {
        return;
    }
    memset(oracle, 0, sizeof(*oracle));
    oracle->cell_size_m = cell_size_m;
    oracle->min_separation_m = min_separation_m;
    oracle->capacity = BH_FLEET_ORACLE_MAX_ROBOTS;
}

bh_status_t bh_fleet_oracle_observe(bh_fleet_oracle_t *oracle,
                                    const bh_fleet_observation_t *observation)
{
    uint8_t updated[BH_FLEET_ORACLE_MAX_ROBOTS];
    uint32_t i;
    uint32_t j;

    if (oracle == 0 || observation == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!oracle_finite(oracle->cell_size_m) || oracle->cell_size_m <= 0.0f ||
        !oracle_finite(oracle->min_separation_m) || oracle->min_separation_m < 0.0f) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (observation->robot_count > BH_FLEET_ORACLE_MAX_ROBOTS) {
        oracle->invalid_observation_violations++;
        return BH_ERR_INVALID_ARGUMENT;
    }

    memset(updated, 0, sizeof(updated));
    oracle->steps++;

    for (i = 0u; i < observation->robot_count; i++) {
        const bh_fleet_observation_robot_t *robot = &observation->robots[i];
        bh_fleet_oracle_entry_t *entry = 0;
        uint32_t k;

        if (!robot->present) {
            continue;
        }
        if (!oracle_finite(robot->x_m) || !oracle_finite(robot->y_m)) {
            oracle->invalid_observation_violations++;
            continue;
        }
        /* One observation per robot identity. */
        for (k = 0u; k < i; k++) {
            if (observation->robots[k].present &&
                observation->robots[k].robot_id == robot->robot_id) {
                oracle->invalid_observation_violations++;
                entry = 0;
                break;
            }
        }
        if (k < i) {
            continue;
        }
        for (k = 0u; k < BH_FLEET_ORACLE_MAX_ROBOTS; k++) {
            if (oracle->entries[k].present &&
                oracle->entries[k].robot_id == robot->robot_id &&
                oracle->entries[k].generation == robot->generation) {
                entry = &oracle->entries[k];
                break;
            }
        }
        if (entry == 0) {
            for (k = 0u; k < BH_FLEET_ORACLE_MAX_ROBOTS; k++) {
                if (!updated[k] && (!oracle->entries[k].present ||
                    oracle->entries[k].robot_id == robot->robot_id)) {
                    entry = &oracle->entries[k];
                    entry->present = 1u;
                    entry->has_previous = 0u;
                    entry->robot_id = robot->robot_id;
                    entry->generation = robot->generation;
                    entry->cell_x = robot->cell_x;
                    entry->cell_y = robot->cell_y;
                    entry->x_m = robot->x_m;
                    entry->y_m = robot->y_m;
                    entry->estop = robot->estop;
                    updated[k] = 1u;
                    break;
                }
            }
            if (entry == 0) {
                oracle->invalid_observation_violations++;
                continue;
            }
            continue;
        }
        {
            uint32_t index = (uint32_t)(entry - &oracle->entries[0]);
            updated[index] = 1u;
            if (entry->present) {
                if (robot->estop && oracle_pose_changed(entry, robot)) {
                    oracle->estop_motion_violations++;
                }
                entry->previous_cell_x = entry->cell_x;
                entry->previous_cell_y = entry->cell_y;
                entry->previous_x_m = entry->x_m;
                entry->previous_y_m = entry->y_m;
                entry->has_previous = 1u;
            } else {
                entry->has_previous = 0u;
            }
            entry->cell_x = robot->cell_x;
            entry->cell_y = robot->cell_y;
            entry->x_m = robot->x_m;
            entry->y_m = robot->y_m;
            entry->estop = robot->estop;
            entry->present = 1u;
        }
    }

    for (i = 0u; i < BH_FLEET_ORACLE_MAX_ROBOTS; i++) {
        if (!updated[i]) {
            oracle->entries[i].present = 0u;
            oracle->entries[i].has_previous = 0u;
        }
    }

    for (i = 0u; i < BH_FLEET_ORACLE_MAX_ROBOTS; i++) {
        const bh_fleet_oracle_entry_t *a = &oracle->entries[i];
        if (!a->present) {
            continue;
        }
        for (j = i + 1u; j < BH_FLEET_ORACLE_MAX_ROBOTS; j++) {
            const bh_fleet_oracle_entry_t *b = &oracle->entries[j];
            float ax0;
            float ay0;
            float bx0;
            float by0;
            float separation;

            if (!b->present) {
                continue;
            }
            if (a->cell_x == b->cell_x && a->cell_y == b->cell_y) {
                oracle->cell_overlap_violations++;
            }
            if (a->has_previous && b->has_previous &&
                a->previous_cell_x == b->cell_x && a->previous_cell_y == b->cell_y &&
                b->previous_cell_x == a->cell_x && b->previous_cell_y == a->cell_y &&
                (a->previous_cell_x != a->cell_x || a->previous_cell_y != a->cell_y) &&
                (b->previous_cell_x != b->cell_x || b->previous_cell_y != b->cell_y)) {
                oracle->head_on_violations++;
            }
            ax0 = a->has_previous ? a->previous_x_m : a->x_m;
            ay0 = a->has_previous ? a->previous_y_m : a->y_m;
            bx0 = b->has_previous ? b->previous_x_m : b->x_m;
            by0 = b->has_previous ? b->previous_y_m : b->y_m;
            separation = segment_segment_distance(ax0, ay0, a->x_m, a->y_m,
                                                  bx0, by0, b->x_m, b->y_m);
            if (separation + 1e-4f < oracle->min_separation_m) {
                oracle->separation_violations++;
            }
        }
    }
    return BH_OK;
}

uint32_t bh_fleet_oracle_total_violations(const bh_fleet_oracle_t *oracle)
{
    if (oracle == 0) {
        return 0u;
    }
    return oracle->cell_overlap_violations +
           oracle->head_on_violations +
           oracle->separation_violations +
           oracle->estop_motion_violations +
           oracle->invalid_observation_violations;
}
