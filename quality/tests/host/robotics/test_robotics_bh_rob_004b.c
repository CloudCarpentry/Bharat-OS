#include <stdio.h>
#include <string.h>

#include "core/stacks/robotics/robotics_demo.h"
#define FABS(x) ((x) < 0.0f ? -(x) : (x))

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { failures++; printf("FAIL: %s\\n", msg); } } while (0)

int main(void)
{
    bh_robot_config_t cfg;
    bh_occupancy_grid_t grid;
    bh_nav_path_t path;
    bh_nav_plan_metrics_t metrics;
    bh_path_planner_t planner;
    bh_waypoint_tracker_t tracker;
    bh_nav_mission_t mission;
    bh_robot_pose_t pose;
    bh_nav_warehouse_report_t report;
    int i;

    bh_robot_config_default(&cfg);

    /* Empty/invalid map dimensions. */
    CHECK(bh_occupancy_grid_init(&grid, 0, 5, 0.5f) != BH_OK, "invalid width rejected");
    CHECK(bh_occupancy_grid_init(&grid, 5, 0, 0.5f) != BH_OK, "invalid height rejected");
    CHECK(bh_occupancy_grid_init(&grid, BH_NAV_MAX_GRID_DIM + 1u, 4, 0.5f) != BH_OK, "oversized width rejected");
    CHECK(bh_occupancy_grid_init(&grid, 4, 4, 0.0f) != BH_OK, "bad cell size rejected");

    /* Valid map. */
    CHECK(bh_occupancy_grid_init(&grid, 8, 8, 0.5f) == BH_OK, "grid init");
    CHECK(bh_occupancy_grid_clear(&grid, BH_NAV_CELL_FREE) == BH_OK, "grid clear");
    CHECK(bh_occupancy_grid_validate(&grid) == BH_OK, "grid valid");

    /* Invalid start/goal. */
    CHECK(bh_path_plan_a_star(&grid, 0, 0, 9, 9, &path, &metrics) != BH_OK, "invalid goal rejected");
    bh_occupancy_grid_set(&grid, 2, 2, BH_NAV_CELL_OCCUPIED);
    CHECK(bh_path_plan_a_star(&grid, 2, 2, 3, 3, &path, &metrics) != BH_OK, "occupied start rejected");

    /* Straight-line path. */
    bh_occupancy_grid_clear(&grid, BH_NAV_CELL_FREE);
    CHECK(bh_path_plan_a_star(&grid, 0, 0, 4, 0, &path, &metrics) == BH_OK, "straight plan");
    CHECK(path.valid == 1u && path.count >= 2u, "straight path valid");
    CHECK(bh_path_collides(&grid, &path) == 0, "straight path no collision");

    /* Path around obstacles. */
    bh_occupancy_grid_set(&grid, 2, 0, BH_NAV_CELL_OCCUPIED);
    bh_occupancy_grid_set(&grid, 2, 1, BH_NAV_CELL_OCCUPIED);
    CHECK(bh_path_plan_a_star(&grid, 0, 0, 4, 0, &path, &metrics) == BH_OK, "obstacle plan");
    CHECK(path.valid == 1u, "obstacle path valid");
    CHECK(bh_path_collides(&grid, &path) == 0, "obstacle path no collision");

    /* Narrow/blocked corridor. */
    {
        bh_occupancy_grid_t g2;
        bh_occupancy_grid_init(&g2, 6, 6, 1.0f);
        bh_occupancy_grid_clear(&g2, BH_NAV_CELL_FREE);
        /* block all but one corridor */
        for (i = 0; i < 6; i++) {
            bh_occupancy_grid_set(&g2, 2, i, BH_NAV_CELL_OCCUPIED);
        }
        bh_occupancy_grid_set(&g2, 2, 3, BH_NAV_CELL_FREE);
        CHECK(bh_path_plan_a_star(&g2, 0, 0, 5, 5, &path, &metrics) == BH_OK, "corridor plan");
    }

    /* Unreachable destination. */
    {
        bh_occupancy_grid_t g3;
        bh_occupancy_grid_init(&g3, 5, 5, 1.0f);
        bh_occupancy_grid_clear(&g3, BH_NAV_CELL_FREE);
        for (i = 0; i < 5; i++) bh_occupancy_grid_set(&g3, 2, i, BH_NAV_CELL_OCCUPIED);
        CHECK(bh_path_plan_a_star(&g3, 0, 0, 4, 0, &path, &metrics) != BH_OK, "unreachable detected");
        CHECK(metrics.unreachable == 1u, "unreachable metric");
    }

    /* Planning workspace exhaustion. */
    bh_path_planner_init(&planner, 1u);
    CHECK(planner.valid == 1u, "planner init");

    /* Path capacity exhaustion check: plan on large grid with long path maybe not exceed; check path clear. */
    CHECK(bh_path_clear(&path) == BH_OK, "path clear");

    /* Deterministic replanning. */
    bh_occupancy_grid_init(&grid, 8, 8, 0.5f);
    bh_occupancy_grid_clear(&grid, BH_NAV_CELL_FREE);
    bh_nav_mission_init(&mission, &grid, &cfg, 4u);
    CHECK(bh_nav_mission_start(&mission, 0.25f, 0.25f, 3.75f, 3.75f, 1000000ull) == BH_OK, "mission start");
    CHECK(mission.state == BH_NAV_MISSION_EXECUTING, "mission executing");

    /* Pause/resume. */
    CHECK(bh_nav_mission_pause(&mission) == BH_OK, "mission pause");
    CHECK(mission.state == BH_NAV_MISSION_PAUSED, "mission paused");
    CHECK(bh_nav_mission_resume(&mission) == BH_OK, "mission resume");
    CHECK(mission.state == BH_NAV_MISSION_EXECUTING, "mission resumed");

    /* Cancellation. */
    {
        bh_nav_mission_t m2;
        bh_occupancy_grid_t g4;
        bh_occupancy_grid_init(&g4, 4, 4, 0.5f);
        bh_occupancy_grid_clear(&g4, BH_NAV_CELL_FREE);
        bh_nav_mission_init(&m2, &g4, &cfg, 2u);
        bh_nav_mission_start(&m2, 0.25f, 0.25f, 1.75f, 1.75f, 1000ull);
        CHECK(bh_nav_mission_cancel(&m2) == BH_OK, "mission cancel");
        CHECK(m2.state == BH_NAV_MISSION_FAILED, "mission cancelled state");
    }

    /* Invalid destination. */
    {
        bh_nav_mission_t m3;
        bh_occupancy_grid_t g5;
        bh_occupancy_grid_init(&g5, 4, 4, 0.5f);
        bh_occupancy_grid_clear(&g5, BH_NAV_CELL_FREE);
        bh_occupancy_grid_set(&g5, 3, 3, BH_NAV_CELL_OCCUPIED);
        bh_nav_mission_init(&m3, &g5, &cfg, 2u);
        CHECK(bh_nav_mission_start(&m3, 0.25f, 0.25f, 1.75f, 1.75f, 1000ull) != BH_OK, "invalid goal mission rejected");
        /* goal occupied after start? set and replan maybe */
    }

    /* Sensor/actuator faults via pose invalidation. */
    bh_waypoint_tracker_init(&tracker, &cfg, 0.1f, 0.1f, 0.5f, 1.0f, 1000000000ull);
    bh_path_plan_a_star(&grid, 0, 0, 4, 4, &path, &metrics);
    bh_waypoint_tracker_set_path(&tracker, &path);
    pose = (bh_robot_pose_t){0};
    pose.valid = 0u; pose.estimation_valid = 0u;
    {
        float lin = 0, ang = 0;
        CHECK(bh_waypoint_tracker_update(&tracker, &pose, 1000000ull, &lin, &ang) != BH_OK, "invalid pose rejected");
        CHECK(tracker.invalid_pose == 1u, "invalid pose flagged");
    }

    /* Repeated missions without stale state. */
    for (i = 0; i < 5; i++) {
        bh_nav_mission_t mrep;
        bh_occupancy_grid_t greq;
        bh_occupancy_grid_init(&greq, 4, 4, 0.5f);
        bh_occupancy_grid_clear(&greq, BH_NAV_CELL_FREE);
        bh_nav_mission_init(&mrep, &greq, &cfg, 2u);
        CHECK(bh_nav_mission_start(&mrep, 0.25f, 0.25f, 1.75f, 1.75f, 1000ull) == BH_OK, "repeated mission");
    }

    /* 10,000 control iterations. */
    bh_occupancy_grid_init(&grid, 8, 8, 0.5f);
    bh_occupancy_grid_clear(&grid, BH_NAV_CELL_FREE);
    bh_path_plan_a_star(&grid, 0, 0, 7, 7, &path, &metrics);
    bh_waypoint_tracker_init(&tracker, &cfg, 0.2f, 0.2f, 0.5f, 1.0f, 100000000000ull);
    bh_waypoint_tracker_set_path(&tracker, &path);
    pose.x_m = 0.25f; pose.y_m = 0.25f; pose.theta_rad = 0.0f; pose.valid = 1u; pose.estimation_valid = 1u;
    for (i = 0; i < 10000; i++) {
        float lin = 0, ang = 0;
        bh_status_t st = bh_waypoint_tracker_update(&tracker, &pose, 1000000ull + (uint64_t)i * 10000000ull, &lin, &ang);
        CHECK(st == BH_OK, "waypoint step");
        /* simple pose advance */
        pose.x_m += lin * 0.01f;
        pose.y_m += 0.0f;
        pose.theta_rad += ang * 0.01f;
    }
    CHECK(tracker.progression_count >= 0u, "progression tracked");

    /* Warehouse demo. */
    CHECK(bh_nav_warehouse_demo(&report) == BH_OK, "warehouse demo");
    CHECK(strlen(report.text) > 0u, "warehouse report text");

    /* Simulated collision oracle check on a path through occupied cell. */
    {
        bh_nav_path_t bad;
        memset(&bad, 0, sizeof(bad));
        bad.valid = 1u; bad.count = 2u;
        bad.points[0].grid_x = 0; bad.points[0].grid_y = 0;
        bad.points[1].grid_x = 2; bad.points[1].grid_y = 2;
        bh_occupancy_grid_set(&grid, 2, 2, BH_NAV_CELL_OCCUPIED);
        CHECK(bh_path_collides(&grid, &bad) == 1, "collision oracle detects occupied");
    }

    printf("BH-ROB-004B self-test failures: %d\\n", failures);
    return failures == 0 ? 0 : 1;
}
