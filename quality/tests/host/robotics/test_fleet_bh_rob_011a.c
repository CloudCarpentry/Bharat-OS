#include <stdio.h>
#include <string.h>
#include <time.h>

#include "core/stacks/robotics/fleet.h"
#include "core/stacks/robotics/fleet_oracle.h"
#include "core/stacks/robotics/fleet_warehouse.h"

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { failures++; printf("FAIL: %s\n", msg); } } while (0)
#define FABS(x) ((x) < 0.0f ? -(x) : (x))

static void init_map(bh_occupancy_grid_t *grid, uint32_t w, uint32_t h, float cell)
{
    (void)bh_occupancy_grid_init(grid, w, h, cell);
    (void)bh_occupancy_grid_clear(grid, BH_NAV_CELL_FREE);
}

static void default_fleet_config(bh_fleet_config_t *cfg)
{
    bh_fleet_config_default(cfg);
    cfg->max_robots = 4u;
    cfg->max_jobs = 16u;
    cfg->max_reservations = 32u;
    cfg->max_replans = 4u;
    cfg->max_deadlock_recoveries = 8u;
    cfg->max_mission_attempts = 3u;
    cfg->max_stall_steps = 200u;
    cfg->stale_state_steps = 5u;
    cfg->default_timeout_steps = 500u;
    cfg->reservation_ttl_steps = 2u;
    cfg->fairness_interval_steps = 3u;
    cfg->fairness_max_boost = 8u;
    cfg->robot_radius_m = 0.15f;
    cfg->battery_drain_per_move = 0.01f;
    cfg->charge_rate_per_step = 10.0f;
    cfg->low_battery_threshold = 5.0f;
    cfg->charge_target_pct = 100.0f;
    cfg->step_interval_ns = 100000000ull;
}

static void observe_fleet(bh_fleet_oracle_t *oracle, const bh_fleet_t *fleet,
                          uint64_t step)
{
    bh_fleet_observation_t observation;
    uint32_t slot;
    memset(&observation, 0, sizeof(observation));
    observation.step = step;
    observation.cell_size_m = fleet->grid->cell_size_m;
    for (slot = 0u; slot < fleet->config.max_robots; slot++) {
        bh_fleet_robot_info_t info;
        uint32_t handle;
        if (bh_fleet_robot_handle_at(fleet, slot, &handle) != BH_OK) {
            continue;
        }
        if (bh_fleet_get_robot(fleet, handle, &info) != BH_OK) {
            continue;
        }
        {
            bh_fleet_observation_robot_t *robot =
                &observation.robots[observation.robot_count++];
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
    CHECK(bh_fleet_oracle_observe(oracle, &observation) == BH_OK, "oracle observe");
}

static bh_status_t step_fleet(bh_fleet_t *fleet, uint64_t *time_ns, uint64_t dt)
{
    *time_ns += dt;
    return bh_fleet_step(fleet, *time_ns);
}

static int register_robot(bh_fleet_t *fleet, uint32_t id, uint32_t x, uint32_t y,
                          float battery, uint32_t *handle)
{
    bh_robot_config_t rc;
    bh_robot_config_default(&rc);
    return bh_fleet_register_robot(fleet, id, x, y, &rc, battery, handle) == BH_OK;
}

static void test_config_and_registration(void)
{
    bh_occupancy_grid_t grid;
    bh_occupancy_grid_t bad_grid;
    bh_fleet_config_t cfg;
    bh_fleet_t fleet;
    uint32_t h1, h2, h3;
    bh_fleet_robot_info_t info;

    memset(&bad_grid, 0, sizeof(bad_grid));
    init_map(&grid, 6u, 6u, 0.5f);
    default_fleet_config(&cfg);
    CHECK(bh_fleet_init(&fleet, &cfg, &bad_grid) != BH_OK, "uninitialized grid rejected");
    CHECK(bh_fleet_init(0, &cfg, &grid) != BH_OK, "null fleet rejected");
    CHECK(bh_fleet_init(&fleet, 0, &grid) == BH_OK, "null config uses default");
    {
        bh_fleet_config_t bad = cfg;
        bad.max_robots = 0u;
        CHECK(bh_fleet_init(&fleet, &bad, &grid) != BH_OK, "zero robots rejected");
        bad = cfg;
        bad.max_robots = BH_FLEET_MAX_ROBOTS + 1u;
        CHECK(bh_fleet_init(&fleet, &bad, &grid) != BH_OK, "oversized robots rejected");
        bad = cfg;
        bad.max_jobs = BH_FLEET_MAX_JOBS + 1u;
        CHECK(bh_fleet_init(&fleet, &bad, &grid) != BH_OK, "oversized jobs rejected");
        bad = cfg;
        bad.max_reservations = 1u;
        CHECK(bh_fleet_init(&fleet, &bad, &grid) != BH_OK, "small reservation pool rejected");
        bad = cfg;
        bad.robot_radius_m = 0.4f;
        CHECK(bh_fleet_init(&fleet, &bad, &grid) != BH_OK, "overlarge radius rejected");
        bad = cfg;
        bad.charger_count = 1u;
        bad.charger_x[0] = 2u;
        bad.charger_y[0] = 2u;
        bh_occupancy_grid_set(&grid, 2u, 2u, BH_NAV_CELL_OCCUPIED);
        CHECK(bh_fleet_init(&fleet, &bad, &grid) != BH_OK, "charger on shelf rejected");
        bh_occupancy_grid_set(&grid, 2u, 2u, BH_NAV_CELL_FREE);
    }

    CHECK(bh_fleet_init(&fleet, &cfg, &grid) == BH_OK, "fleet init");
    CHECK(bh_fleet_validate(&fleet) == BH_OK, "fleet validate");
    cfg.max_robots = 2u;
    cfg.max_reservations = 4u;
    CHECK(bh_fleet_init(&fleet, &cfg, &grid) == BH_OK, "two robot init");

    CHECK(register_robot(&fleet, 7u, 0u, 0u, 80.0f, &h1), "register robot one");
    CHECK(register_robot(&fleet, 8u, 1u, 0u, 80.0f, &h2), "register robot two");
    CHECK(!register_robot(&fleet, 7u, 2u, 0u, 80.0f, &h3), "duplicate robot id rejected");
    CHECK(!register_robot(&fleet, 9u, 0u, 0u, 80.0f, &h3), "occupied cell rejected");
    CHECK(!register_robot(&fleet, 9u, 99u, 0u, 80.0f, &h3), "out of bounds rejected");
    CHECK(bh_fleet_register_robot(&fleet, 9u, 2u, 0u, 0, 101.0f, &h3) != BH_OK,
          "invalid battery rejected");
    CHECK(bh_fleet_register_robot(&fleet, 9u, 2u, 0u, 0, 80.0f, 0) != BH_OK,
          "null out handle rejected");
    CHECK(bh_fleet_active_robot_count(&fleet) == 2u, "active count two");

    CHECK(bh_fleet_robot_handle_at(&fleet, 0u, &h3) == BH_OK && h3 == h1, "handle at slot 0");
    CHECK(bh_fleet_robot_handle_at(&fleet, 2u, &h3) != BH_OK, "handle at invalid slot rejected");
    CHECK(bh_fleet_get_robot(&fleet, h1, &info) == BH_OK, "get robot info");
    CHECK(info.robot_id == 7u && info.slot == 0u, "robot identity");
    CHECK(info.status == BH_FLEET_ROBOT_IDLE && info.operational == 1u, "robot idle");
    CHECK(FABS(info.pose.x_m - 0.25f) < 1e-4f && FABS(info.pose.y_m - 0.25f) < 1e-4f,
          "initial pose at cell center");
    CHECK(info.battery_pct > 79.9f && info.battery_pct < 80.1f, "initial battery");
    CHECK(bh_fleet_get_robot(&fleet, 0u, &info) != BH_OK, "bad handle rejected");

    CHECK(!register_robot(&fleet, 9u, 2u, 0u, 80.0f, &h3), "capacity overflow rejected");
    CHECK(bh_fleet_remove_robot(&fleet, h1) == BH_OK, "remove robot one");
    CHECK(bh_fleet_get_robot(&fleet, h1, &info) == BH_ERR_NOT_FOUND, "removed handle rejected");
    CHECK(bh_fleet_robot_handle_at(&fleet, 0u, &h3) == BH_ERR_NOT_FOUND,
          "removed slot handle rejected");
    CHECK(register_robot(&fleet, 9u, 0u, 0u, 80.0f, &h3), "reuse slot and cell");
    CHECK(h3 != h1, "handle changes on reuse");
    CHECK(bh_fleet_get_robot(&fleet, h1, &info) == BH_ERR_STALE_CAPABILITY,
          "old handle stale after reuse");
    CHECK(bh_fleet_get_robot(&fleet, h3, &info) == BH_OK && info.robot_id == 9u,
          "new handle accepted");
    CHECK(info.generation >= 2u, "generation advanced");
    CHECK(bh_fleet_remove_robot(&fleet, h1) == BH_ERR_STALE_CAPABILITY,
          "double remove rejected");
    CHECK(bh_fleet_remove_robot(&fleet, h3) == BH_OK, "remove reused robot");
    CHECK(bh_fleet_remove_robot(&fleet, h3) == BH_ERR_NOT_FOUND,
          "second remove rejected");
    CHECK(bh_fleet_remove_robot(&fleet, 0u) != BH_OK, "null handle rejected");
}

static void test_missions_and_queue(void)
{
    bh_occupancy_grid_t grid;
    bh_fleet_config_t cfg;
    bh_fleet_t fleet;
    bh_robot_config_t rc;
    uint32_t h;
    uint32_t job1, job2, job3;
    bh_fleet_job_info_t jinfo;
    bh_fleet_robot_info_t info;
    bh_fleet_metrics_t metrics;
    uint64_t t = 0u;
    uint32_t i;
    int phase_one_seen = 0;

    bh_robot_config_default(&rc);
    init_map(&grid, 8u, 1u, 0.5f);
    default_fleet_config(&cfg);
    cfg.max_robots = 1u;
    cfg.max_jobs = 2u;
    cfg.max_reservations = 2u;
    CHECK(bh_fleet_init(&fleet, &cfg, &grid) == BH_OK, "mission fleet init");
    CHECK(register_robot(&fleet, 1u, 0u, 0u, 80.0f, &h), "mission robot register");

    /* Bounded queue exhaustion. */
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0, 0, 1, 0, 1u, 0u, &job1) == BH_OK,
          "submit job one");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_PARK, 0, 0, 2, 0, 2u, 0u, &job2) == BH_OK,
          "submit job two");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0, 0, 3, 0, 1u, 0u, &job3) ==
          BH_ERR_OVERFLOW, "bounded queue rejects overflow");
    CHECK(bh_fleet_submit_job(&fleet, (bh_fleet_job_kind_t)99, 0, 0, 1, 0, 1u, 0u, &job3) !=
          BH_OK, "invalid job kind rejected");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0, 0, 99, 0, 1u, 0u, &job3) !=
          BH_OK, "out of bounds job rejected");

    /* Cancel queued job and run the other. */
    CHECK(bh_fleet_cancel_job(&fleet, job2) == BH_OK, "cancel queued job");
    CHECK(bh_fleet_get_job(&fleet, job2, &jinfo) == BH_OK &&
          jinfo.state == BH_FLEET_JOB_CANCELLED, "cancelled state");
    for (i = 0u; i < 20u; i++) {
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "mission step");
    }
    CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK &&
          jinfo.state == BH_FLEET_JOB_COMPLETED, "move mission completed");
    CHECK(bh_fleet_get_robot(&fleet, h, &info) == BH_OK && info.cell_x == 1u &&
          info.status == BH_FLEET_ROBOT_IDLE, "robot reached destination");
    CHECK(bh_fleet_get_metrics(&fleet, &metrics) == BH_OK, "metrics");
    CHECK(metrics.jobs_completed == 1u && metrics.missions_completed == 1u,
          "completion counters");
    CHECK(metrics.mission_completion_steps_sum > 0u, "completion time measured");
    CHECK(metrics.total_moves == 1u, "move count");
    CHECK(bh_fleet_cancel_job(&fleet, job1) == BH_ERR_BAD_STATE, "cancel terminal rejected");

    /* Delivery: pickup then drop, pauses/resumes, cleanup. */
    CHECK(bh_fleet_init(&fleet, &cfg, &grid) == BH_OK, "delivery init");
    CHECK(register_robot(&fleet, 2u, 0u, 0u, 80.0f, &h), "delivery robot");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_DELIVERY, 2u, 0u, 5u, 0u, 3u, 0u,
                              &job1) == BH_OK, "submit delivery");
    for (i = 0u; i < 40u; i++) {
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "delivery step");
        CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK, "delivery job lookup");
        if (jinfo.state == BH_FLEET_JOB_ACTIVE && jinfo.phase == 1u &&
            jinfo.picked_up == 1u) {
            phase_one_seen = 1;
        }
        if (jinfo.state == BH_FLEET_JOB_COMPLETED) {
            break;
        }
    }
    CHECK(phase_one_seen, "delivery pickup phase observed");
    CHECK(jinfo.state == BH_FLEET_JOB_COMPLETED, "delivery completed");
    CHECK(bh_fleet_get_robot(&fleet, h, &info) == BH_OK && info.cell_x == 5u,
          "delivery final cell");
    CHECK(bh_fleet_get_metrics(&fleet, &metrics) == BH_OK && metrics.total_moves == 5u,
          "delivery move count");

    /* Pause and resume. */
    CHECK(bh_fleet_init(&fleet, &cfg, &grid) == BH_OK, "pause init");
    CHECK(register_robot(&fleet, 3u, 0u, 0u, 80.0f, &h), "pause robot");
    CHECK(bh_fleet_pause_robot(&fleet, h) == BH_ERR_BAD_STATE, "pause idle rejected");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_PARK, 0u, 0u, 6u, 0u, 1u, 0u,
                              &job1) == BH_OK, "submit pause job");
    for (i = 0u; i < 2u; i++) {
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "pause pre-step");
    }
    CHECK(bh_fleet_get_robot(&fleet, h, &info) == BH_OK, "pause info");
    {
        uint32_t paused_x = info.cell_x;
        CHECK(bh_fleet_pause_robot(&fleet, h) == BH_OK, "pause active");
        CHECK(bh_fleet_get_robot(&fleet, h, &info) == BH_OK &&
              info.status == BH_FLEET_ROBOT_PAUSED, "paused status");
        CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK &&
              jinfo.state == BH_FLEET_JOB_PAUSED, "paused job state");
        for (i = 0u; i < 4u; i++) {
            CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "paused step");
        }
        CHECK(bh_fleet_get_robot(&fleet, h, &info) == BH_OK &&
              info.cell_x == paused_x, "paused robot does not move");
        CHECK(bh_fleet_resume_robot(&fleet, h) == BH_OK, "resume active");
        CHECK(bh_fleet_resume_robot(&fleet, h) == BH_ERR_BAD_STATE, "resume active rejected");
    }
    for (i = 0u; i < 20u; i++) {
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "resume step");
        CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK, "resume job lookup");
        if (jinfo.state == BH_FLEET_JOB_COMPLETED) {
            break;
        }
    }
    CHECK(jinfo.state == BH_FLEET_JOB_COMPLETED, "resumed job completed");

    /* Pickup, park and charging missions. */
    CHECK(bh_fleet_init(&fleet, &cfg, &grid) == BH_OK, "pickup init");
    CHECK(register_robot(&fleet, 4u, 0u, 0u, 70.0f, &h), "pickup robot");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_PICKUP, 3u, 0u, 3u, 0u, 1u, 0u,
                              &job1) == BH_OK, "submit pickup");
    for (i = 0u; i < 20u; i++) {
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "pickup step");
        CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK, "pickup lookup");
        if (jinfo.state == BH_FLEET_JOB_COMPLETED) {
            break;
        }
    }
    CHECK(jinfo.state == BH_FLEET_JOB_COMPLETED, "pickup completed");
    CHECK(bh_fleet_get_robot(&fleet, h, &info) == BH_OK && info.cell_x == 3u,
          "pickup cell");

    /* Charging station. */
    {
        bh_occupancy_grid_t cgrid;
        bh_fleet_config_t ccfg;
        init_map(&cgrid, 6u, 1u, 0.5f);
        ccfg = cfg;
        ccfg.charger_count = 1u;
        ccfg.charger_x[0] = 4u;
        ccfg.charger_y[0] = 0u;
        CHECK(bh_fleet_init(&fleet, &ccfg, &cgrid) == BH_OK, "charge init");
        CHECK(register_robot(&fleet, 5u, 0u, 0u, 50.0f, &h), "charge robot");
        CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_CHARGE, 0u, 0u, 4u, 0u, 5u, 0u,
                                  &job1) == BH_OK, "submit charge");
        CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_CHARGE, 0u, 0u, 5u, 0u, 5u, 0u,
                                  &job2) != BH_OK, "charge unknown station rejected");
        for (i = 0u; i < 40u; i++) {
            CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "charge step");
            CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK, "charge lookup");
            if (jinfo.state == BH_FLEET_JOB_COMPLETED) {
                break;
            }
        }
        CHECK(jinfo.state == BH_FLEET_JOB_COMPLETED, "charge completed");
        CHECK(bh_fleet_get_robot(&fleet, h, &info) == BH_OK && info.charging == 0u &&
              info.battery_pct > 99.9f, "charged battery restored");
        CHECK(fleet.chargers[0].occupied_by_slot == -1, "charger released");
        CHECK(bh_fleet_get_metrics(&fleet, &metrics) == BH_OK &&
              metrics.jobs_completed == 1u, "charge completion counter");
    }

    /* Unreachable destination must fail and release the robot. */
    {
        bh_occupancy_grid_t ugrid;
        bh_fleet_config_t ucfg;
        init_map(&ugrid, 5u, 5u, 0.5f);
        for (i = 0u; i < 5u; i++) {
            bh_occupancy_grid_set(&ugrid, 2u, i, BH_NAV_CELL_OCCUPIED);
        }
        ucfg = cfg;
        ucfg.max_robots = 1u;
        ucfg.max_reservations = 2u;
        CHECK(bh_fleet_init(&fleet, &ucfg, &ugrid) == BH_OK, "unreachable init");
        CHECK(register_robot(&fleet, 6u, 0u, 0u, 80.0f, &h), "unreachable robot");
        CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0u, 0u, 4u, 4u, 1u, 0u,
                                  &job1) == BH_OK, "submit unreachable");
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "unreachable step");
        CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK &&
              jinfo.state == BH_FLEET_JOB_FAILED &&
              jinfo.fault == BH_FLEET_FAULT_UNREACHABLE, "unreachable job failed");
        CHECK(bh_fleet_get_robot(&fleet, h, &info) == BH_OK &&
              info.status == BH_FLEET_ROBOT_IDLE, "robot stays operational");
        CHECK(bh_fleet_get_metrics(&fleet, &metrics) == BH_OK &&
              metrics.unreachable_destinations >= 1u, "unreachable metric");
    }
}

static void test_traffic_and_oracle(void)
{
    bh_occupancy_grid_t grid;
    bh_fleet_config_t cfg;
    bh_fleet_t fleet;
    bh_fleet_oracle_t oracle;
    uint32_t h1, h2;
    uint32_t job1, job2;
    bh_fleet_job_info_t j1;
    bh_fleet_job_info_t j2;
    bh_fleet_robot_info_t i1;
    bh_fleet_robot_info_t i2;
    bh_fleet_metrics_t metrics;
    uint64_t t = 0u;
    uint32_t step;

    default_fleet_config(&cfg);
    cfg.max_robots = 2u;
    cfg.max_jobs = 8u;
    cfg.max_reservations = 8u;
    cfg.default_timeout_steps = 400u;
    cfg.max_deadlock_recoveries = 10u;

    /* Head-on corridor with a side row for retreat. */
    init_map(&grid, 7u, 2u, 0.5f);
    CHECK(bh_fleet_init(&fleet, &cfg, &grid) == BH_OK, "head-on init");
    CHECK(register_robot(&fleet, 1u, 0u, 0u, 90.0f, &h1), "head-on robot A");
    CHECK(register_robot(&fleet, 2u, 6u, 0u, 90.0f, &h2), "head-on robot B");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0u, 0u, 6u, 0u, 5u, 0u,
                              &job1) == BH_OK, "head-on job A");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0u, 0u, 0u, 0u, 1u, 0u,
                              &job2) == BH_OK, "head-on job B");
    bh_fleet_oracle_init(&oracle, grid.cell_size_m, cfg.robot_radius_m * 2.0f);
    for (step = 0u; step < 300u; step++) {
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "head-on step");
        observe_fleet(&oracle, &fleet, fleet.step);
        CHECK(bh_fleet_get_job(&fleet, job1, &j1) == BH_OK, "head-on job A lookup");
        CHECK(bh_fleet_get_job(&fleet, job2, &j2) == BH_OK, "head-on job B lookup");
        if (j1.state == BH_FLEET_JOB_COMPLETED && j2.state == BH_FLEET_JOB_COMPLETED) {
            break;
        }
    }
    CHECK(j1.state == BH_FLEET_JOB_COMPLETED && j2.state == BH_FLEET_JOB_COMPLETED,
          "head-on both complete");
    CHECK(bh_fleet_oracle_total_violations(&oracle) == 0u, "head-on oracle clean");
    CHECK(oracle.head_on_violations == 0u && oracle.cell_overlap_violations == 0u,
          "no head-on or overlap violations");
    CHECK(bh_fleet_get_metrics(&fleet, &metrics) == BH_OK, "head-on metrics");
    CHECK(metrics.deadlocks_detected > 0u && metrics.deadlock_recoveries > 0u,
          "deadlock detected and resolved");
    CHECK(metrics.reservation_conflicts > 0u, "reservation conflicts observed");
    CHECK(metrics.edge_reservations_created > 0u && metrics.reservations_expired > 0u,
          "transition reservations expire");
    CHECK(bh_fleet_get_robot(&fleet, h1, &i1) == BH_OK && i1.cell_x == 6u,
          "robot A final cell");
    CHECK(bh_fleet_get_robot(&fleet, h2, &i2) == BH_OK && i2.cell_x == 0u,
          "robot B final cell");

    /* Crossing intersection. */
    init_map(&grid, 7u, 7u, 0.5f);
    CHECK(bh_fleet_init(&fleet, &cfg, &grid) == BH_OK, "intersection init");
    CHECK(register_robot(&fleet, 11u, 0u, 3u, 90.0f, &h1), "intersection robot A");
    CHECK(register_robot(&fleet, 12u, 3u, 0u, 90.0f, &h2), "intersection robot B");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0u, 0u, 6u, 3u, 2u, 0u,
                              &job1) == BH_OK, "intersection job A");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0u, 0u, 3u, 6u, 2u, 0u,
                              &job2) == BH_OK, "intersection job B");
    bh_fleet_oracle_init(&oracle, grid.cell_size_m, cfg.robot_radius_m * 2.0f);
    for (step = 0u; step < 100u; step++) {
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "intersection step");
        observe_fleet(&oracle, &fleet, fleet.step);
        CHECK(bh_fleet_get_job(&fleet, job1, &j1) == BH_OK, "intersection A lookup");
        CHECK(bh_fleet_get_job(&fleet, job2, &j2) == BH_OK, "intersection B lookup");
        if (j1.state == BH_FLEET_JOB_COMPLETED && j2.state == BH_FLEET_JOB_COMPLETED) {
            break;
        }
    }
    CHECK(j1.state == BH_FLEET_JOB_COMPLETED && j2.state == BH_FLEET_JOB_COMPLETED,
          "intersection both complete");
    CHECK(bh_fleet_oracle_total_violations(&oracle) == 0u, "intersection oracle clean");
    CHECK(bh_fleet_oracle_total_violations(&oracle) == 0u, "intersection oracle clean 2");

    /* Priority arbitration on a shared target cell. */
    init_map(&grid, 3u, 3u, 0.5f);
    CHECK(bh_fleet_init(&fleet, &cfg, &grid) == BH_OK, "priority init");
    CHECK(register_robot(&fleet, 21u, 1u, 0u, 90.0f, &h1), "priority robot A");
    CHECK(register_robot(&fleet, 22u, 0u, 1u, 90.0f, &h2), "priority robot B");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0u, 0u, 1u, 2u, 5u, 0u,
                              &job1) == BH_OK, "priority job A");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0u, 0u, 2u, 1u, 1u, 0u,
                              &job2) == BH_OK, "priority job B");
    CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "priority step");
    CHECK(bh_fleet_get_robot(&fleet, h1, &i1) == BH_OK && i1.cell_x == 1u &&
          i1.cell_y == 1u, "higher priority robot enters shared cell");
    CHECK(bh_fleet_get_robot(&fleet, h2, &i2) == BH_OK && i2.cell_x == 0u &&
          i2.cell_y == 1u && i2.wait_steps == 1u, "lower priority robot waits");
    CHECK(bh_fleet_get_metrics(&fleet, &metrics) == BH_OK &&
          metrics.reservation_conflicts >= 1u, "priority conflict counted");
    bh_fleet_oracle_init(&oracle, grid.cell_size_m, cfg.robot_radius_m * 2.0f);
    for (step = 0u; step < 40u; step++) {
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "priority finish step");
        observe_fleet(&oracle, &fleet, fleet.step);
        CHECK(bh_fleet_get_job(&fleet, job1, &j1) == BH_OK, "priority A lookup");
        CHECK(bh_fleet_get_job(&fleet, job2, &j2) == BH_OK, "priority B lookup");
        if (j1.state == BH_FLEET_JOB_COMPLETED && j2.state == BH_FLEET_JOB_COMPLETED) {
            break;
        }
    }
    CHECK(j1.state == BH_FLEET_JOB_COMPLETED && j2.state == BH_FLEET_JOB_COMPLETED,
          "priority both complete");
    CHECK(bh_fleet_oracle_total_violations(&oracle) == 0u, "priority oracle clean");

    /* Emergency stop blocks occupancy while a following robot times out. */
    init_map(&grid, 8u, 1u, 0.5f);
    CHECK(bh_fleet_init(&fleet, &cfg, &grid) == BH_OK, "estop occupancy init");
    CHECK(register_robot(&fleet, 31u, 0u, 0u, 90.0f, &h1), "estop robot A");
    CHECK(register_robot(&fleet, 32u, 5u, 0u, 90.0f, &h2), "estop robot B");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0u, 0u, 6u, 0u, 5u, 0u,
                              &job1) == BH_OK, "estop job A");
    CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "estop pre-step one");
    CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "estop pre-step two");
    CHECK(bh_fleet_get_robot(&fleet, h1, &i1) == BH_OK && i1.cell_x == 2u,
          "estop robot reached cell two");
    CHECK(bh_fleet_emergency_stop(&fleet, h1) == BH_OK, "emergency stop robot A");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0u, 0u, 0u, 0u, 1u, 12u,
                              &job2) == BH_OK, "blocked robot job B");
    bh_fleet_oracle_init(&oracle, grid.cell_size_m, cfg.robot_radius_m * 2.0f);
    for (step = 0u; step < 25u; step++) {
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "estop step");
        observe_fleet(&oracle, &fleet, fleet.step);
        CHECK(bh_fleet_get_robot(&fleet, h1, &i1) == BH_OK && i1.cell_x == 2u,
              "estop robot stays in place");
        CHECK(i1.estop == 1u && i1.twist.linear_mps == 0.0f,
              "estop commands zero motion");
        CHECK(bh_fleet_get_robot(&fleet, h2, &i2) == BH_OK && i2.cell_x >= 3u,
              "following robot cannot enter stopped robot cell");
    }
    CHECK(bh_fleet_get_robot(&fleet, h2, &i2) == BH_OK && i2.cell_x == 3u,
          "following robot held adjacent to stopped robot");
    CHECK(bh_fleet_oracle_total_violations(&oracle) == 0u, "estop oracle clean");
    CHECK(oracle.estop_motion_violations == 0u, "no motion during estop");
    CHECK(bh_fleet_get_job(&fleet, job2, &j2) == BH_OK &&
          j2.state == BH_FLEET_JOB_FAILED && j2.fault == BH_FLEET_FAULT_MISSION_TIMEOUT,
          "blocked mission times out");
    CHECK(bh_fleet_get_metrics(&fleet, &metrics) == BH_OK &&
          metrics.mission_timeouts >= 1u, "timeout metric");
    CHECK(bh_fleet_recover_robot(&fleet, h2) == BH_ERR_BAD_STATE, "idle recover rejected");
    CHECK(bh_fleet_remove_robot(&fleet, h2) == BH_OK, "remove blocking robot B");
    CHECK(bh_fleet_recover_robot(&fleet, h1) == BH_OK, "estop recovery");
    for (step = 0u; step < 20u; step++) {
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "estop resume step");
        observe_fleet(&oracle, &fleet, fleet.step);
        CHECK(bh_fleet_get_job(&fleet, job1, &j1) == BH_OK, "estop job A lookup");
        if (j1.state == BH_FLEET_JOB_COMPLETED) {
            break;
        }
    }
    CHECK(j1.state == BH_FLEET_JOB_COMPLETED, "estop job resumes and completes");
    CHECK(bh_fleet_oracle_total_violations(&oracle) == 0u, "estop resume oracle clean");
}

static void test_failures_and_charging(void)
{
    bh_occupancy_grid_t grid;
    bh_fleet_config_t cfg;
    bh_fleet_t fleet;
    bh_fleet_oracle_t oracle;
    bh_fleet_metrics_t metrics;
    bh_fleet_robot_info_t info;
    bh_fleet_job_info_t jinfo;
    uint32_t h1, h2;
    uint32_t job1, job2;
    uint64_t t = 0u;
    uint32_t i;
    int charging_max = 0;

    default_fleet_config(&cfg);
    cfg.max_robots = 2u;
    cfg.max_jobs = 8u;
    cfg.max_reservations = 8u;
    cfg.default_timeout_steps = 300u;

    /* Temporary obstacle triggers replan; clearing restores the base map. */
    init_map(&grid, 8u, 3u, 0.5f);
    CHECK(bh_fleet_init(&fleet, &cfg, &grid) == BH_OK, "obstacle init");
    CHECK(register_robot(&fleet, 41u, 0u, 1u, 90.0f, &h1), "obstacle robot");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0u, 0u, 7u, 1u, 2u, 0u,
                              &job1) == BH_OK, "obstacle job");
    CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "obstacle pre-step");
    CHECK(bh_fleet_inject_obstacle(&fleet, 2u, 1u) == BH_OK, "inject obstacle");
    CHECK(bh_fleet_inject_obstacle(&fleet, 2u, 1u) == BH_OK, "re-inject obstacle idempotent");
    for (i = 0u; i < 40u; i++) {
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "obstacle step");
        CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK, "obstacle lookup");
        if (jinfo.state == BH_FLEET_JOB_COMPLETED) {
            break;
        }
    }
    CHECK(jinfo.state == BH_FLEET_JOB_COMPLETED, "obstacle route completed");
    CHECK(bh_fleet_get_metrics(&fleet, &metrics) == BH_OK &&
          metrics.obstacles_injected >= 1u && metrics.blocked_routes >= 1u &&
          metrics.replans >= 1u, "obstacle replan metrics");
    CHECK(bh_fleet_clear_obstacle(&fleet, 2u, 1u) == BH_OK, "clear obstacle");
    CHECK(grid.cells[1u * grid.width + 2u] == BH_NAV_CELL_FREE, "base map restored");

    /* Blocked sole corridor fails cleanly. */
    {
        bh_occupancy_grid_t cgrid;
        bh_fleet_config_t ccfg = cfg;
        ccfg.max_robots = 1u;
        ccfg.max_reservations = 2u;
        init_map(&cgrid, 4u, 1u, 0.5f);
        CHECK(bh_fleet_init(&fleet, &ccfg, &cgrid) == BH_OK, "blocked route init");
        CHECK(register_robot(&fleet, 42u, 0u, 0u, 90.0f, &h1), "blocked route robot");
        CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0u, 0u, 3u, 0u, 1u, 0u,
                                  &job1) == BH_OK, "blocked route job");
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "blocked pre-step");
        CHECK(bh_fleet_inject_obstacle(&fleet, 2u, 0u) == BH_OK, "blocked inject");
        for (i = 0u; i < 5u; i++) {
            CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "blocked step");
            CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK, "blocked lookup");
            if (jinfo.state == BH_FLEET_JOB_FAILED) {
                break;
            }
        }
        CHECK(jinfo.state == BH_FLEET_JOB_FAILED, "blocked route mission failed");
        CHECK(bh_fleet_get_robot(&fleet, h1, &info) == BH_OK &&
              info.status == BH_FLEET_ROBOT_IDLE, "blocked route robot idle");
    }

    /* Communication loss: short outage resumes the same mission. */
    init_map(&grid, 8u, 1u, 0.5f);
    CHECK(bh_fleet_init(&fleet, &cfg, &grid) == BH_OK, "comm short init");
    CHECK(register_robot(&fleet, 43u, 0u, 0u, 90.0f, &h1), "comm short robot");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0u, 0u, 6u, 0u, 2u, 0u,
                              &job1) == BH_OK, "comm short job");
    CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "comm short pre-step");
    CHECK(bh_fleet_simulate_fault(&fleet, h1, BH_FLEET_FAULT_COMMUNICATION_LOSS) == BH_OK,
          "comm loss inject");
    CHECK(bh_fleet_get_robot(&fleet, h1, &info) == BH_OK &&
          info.status == BH_FLEET_ROBOT_COMM_LOSS && info.pose_valid == 0u,
          "comm loss state");
    CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK &&
          jinfo.state == BH_FLEET_JOB_PAUSED, "comm loss pauses job");
    for (i = 0u; i < 2u; i++) {
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "comm short step");
    }
    CHECK(bh_fleet_get_robot(&fleet, h1, &info) == BH_OK && info.cell_x == 1u,
          "comm loss robot holds cell");
    CHECK(bh_fleet_recover_robot(&fleet, h1) == BH_OK, "comm short recover");
    for (i = 0u; i < 20u; i++) {
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "comm short resume step");
        CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK, "comm short lookup");
        if (jinfo.state == BH_FLEET_JOB_COMPLETED) {
            break;
        }
    }
    CHECK(jinfo.state == BH_FLEET_JOB_COMPLETED, "comm short job resumed and completed");
    CHECK(bh_fleet_get_metrics(&fleet, &metrics) == BH_OK &&
          metrics.comm_loss_events >= 1u && metrics.recoveries >= 1u,
          "comm loss metrics");

    /* Communication loss past stale window reassigns mission to another robot. */
    cfg.stale_state_steps = 2u;
    init_map(&grid, 8u, 1u, 0.5f);
    CHECK(bh_fleet_init(&fleet, &cfg, &grid) == BH_OK, "comm reassign init");
    CHECK(register_robot(&fleet, 44u, 0u, 0u, 90.0f, &h1), "comm reassign robot A");
    CHECK(register_robot(&fleet, 45u, 7u, 0u, 90.0f, &h2), "comm reassign robot B");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0u, 0u, 5u, 0u, 5u, 0u,
                              &job1) == BH_OK, "comm reassign job");
    CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "comm reassign pre-step");
    CHECK(bh_fleet_get_robot(&fleet, h1, &info) == BH_OK && info.cell_x == 1u,
          "comm reassign A moved once");
    CHECK(bh_fleet_simulate_fault(&fleet, h1, BH_FLEET_FAULT_COMMUNICATION_LOSS) == BH_OK,
          "comm reassign inject");
    for (i = 0u; i < 10u; i++) {
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "comm reassign step");
        CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK, "comm reassign lookup");
        if (jinfo.state == BH_FLEET_JOB_COMPLETED) {
            break;
        }
    }
    CHECK(jinfo.state == BH_FLEET_JOB_COMPLETED, "reassigned mission completed");
    CHECK(bh_fleet_get_metrics(&fleet, &metrics) == BH_OK &&
          metrics.jobs_interrupted >= 1u && metrics.jobs_reassigned >= 1u,
          "mission interrupted and reassigned");
    CHECK(bh_fleet_get_robot(&fleet, h1, &info) == BH_OK &&
          info.status == BH_FLEET_ROBOT_COMM_LOSS && info.cell_x == 1u,
          "stale failed robot remains obstacle");
    CHECK(!register_robot(&fleet, 46u, 1u, 0u, 50.0f, &job2),
          "obstacle cell still owned by failed robot");
    CHECK(bh_fleet_recover_robot(&fleet, h1) == BH_OK, "comm reassign recover");
    CHECK(bh_fleet_get_robot(&fleet, h1, &info) == BH_OK &&
          info.status == BH_FLEET_ROBOT_IDLE, "recovered robot idle");
    cfg.stale_state_steps = 5u;

    /* Low battery, stall and sensor fault handling and recovery. */
    init_map(&grid, 10u, 2u, 0.5f);
    CHECK(bh_fleet_init(&fleet, &cfg, &grid) == BH_OK, "low battery init");
    CHECK(register_robot(&fleet, 47u, 0u, 0u, 5.005f, &h1), "low battery robot");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0u, 0u, 6u, 0u, 1u, 0u,
                              &job1) == BH_OK, "low battery job");
    CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "low battery step");
    CHECK(bh_fleet_get_robot(&fleet, h1, &info) == BH_OK &&
          info.status == BH_FLEET_ROBOT_LOW_BATTERY, "low battery state");
    CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK &&
          jinfo.state == BH_FLEET_JOB_QUEUED, "low battery job requeued");
    CHECK(bh_fleet_recover_robot(&fleet, h1) == BH_ERR_BAD_STATE,
          "recovery refuses low battery");
    CHECK(bh_fleet_set_battery(&fleet, h1, 80.0f) == BH_OK, "battery set");
    CHECK(bh_fleet_recover_robot(&fleet, h1) == BH_OK, "low battery recovery");
    for (i = 0u; i < 20u; i++) {
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "low battery resume step");
        CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK, "low battery lookup");
        if (jinfo.state == BH_FLEET_JOB_COMPLETED) {
            break;
        }
    }
    CHECK(jinfo.state == BH_FLEET_JOB_COMPLETED, "low battery mission completed after recovery");

    /* Explicit stall and sensor failure faults. */
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0u, 0u, 9u, 0u, 1u, 0u,
                              &job1) == BH_OK, "stall job");
    CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "stall pre-step");
    CHECK(bh_fleet_simulate_fault(&fleet, h1, BH_FLEET_FAULT_STALLED) == BH_OK,
          "stalled inject");
    CHECK(bh_fleet_get_robot(&fleet, h1, &info) == BH_OK &&
          info.status == BH_FLEET_ROBOT_STALLED && info.twist.linear_mps == 0.0f,
          "stalled state");
    CHECK(bh_fleet_recover_robot(&fleet, h1) == BH_OK, "stalled recover");
    CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "stall reassign step");
    CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK &&
          jinfo.state == BH_FLEET_JOB_ACTIVE, "requeued job active again");
    CHECK(bh_fleet_simulate_fault(&fleet, h1, BH_FLEET_FAULT_SENSOR_FAILURE) == BH_OK,
          "sensor fault inject");
    CHECK(bh_fleet_get_robot(&fleet, h1, &info) == BH_OK &&
          info.status == BH_FLEET_ROBOT_SENSOR_FAULT && info.pose_valid == 0u &&
          info.twist.linear_mps == 0.0f, "sensor fault state");
    CHECK(bh_fleet_step(&fleet, t) == BH_OK, "sensor fault step same time");
    CHECK(bh_fleet_get_robot(&fleet, h1, &info) == BH_OK &&
          info.status == BH_FLEET_ROBOT_SENSOR_FAULT, "sensor fault holds");
    CHECK(bh_fleet_recover_robot(&fleet, h1) == BH_OK, "sensor fault recover");
    for (i = 0u; i < 20u; i++) {
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "sensor resume step");
        CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK, "sensor job lookup");
        if (jinfo.state == BH_FLEET_JOB_COMPLETED) {
            break;
        }
    }
    CHECK(jinfo.state == BH_FLEET_JOB_COMPLETED, "sensor mission completed after recovery");
    CHECK(bh_fleet_get_metrics(&fleet, &metrics) == BH_OK &&
          metrics.low_battery_events >= 1u && metrics.stalled_events >= 1u &&
          metrics.sensor_failure_events >= 1u, "fault metrics");

    /* Charging station contention and single charger occupancy. */
    init_map(&grid, 6u, 2u, 0.5f);
    cfg.max_robots = 2u;
    cfg.max_reservations = 8u;
    cfg.charger_count = 1u;
    cfg.charger_x[0] = 4u;
    cfg.charger_y[0] = 0u;
    cfg.charge_rate_per_step = 10.0f;
    cfg.default_timeout_steps = 300u;
    CHECK(bh_fleet_init(&fleet, &cfg, &grid) == BH_OK, "charging contention init");
    CHECK(register_robot(&fleet, 51u, 0u, 0u, 50.0f, &h1), "charger robot one");
    CHECK(register_robot(&fleet, 52u, 1u, 1u, 50.0f, &h2), "charger robot two");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_CHARGE, 0u, 0u, 4u, 0u, 2u, 0u,
                              &job1) == BH_OK, "charge job one");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_CHARGE, 0u, 0u, 4u, 0u, 1u, 0u,
                              &job2) == BH_OK, "charge job two");
    bh_fleet_oracle_init(&oracle, grid.cell_size_m, cfg.robot_radius_m * 2.0f);
    for (i = 0u; i < 120u; i++) {
        uint32_t slot;
        uint32_t charging_now = 0u;
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "charging step");
        observe_fleet(&oracle, &fleet, fleet.step);
        for (slot = 0u; slot < 2u; slot++) {
            uint32_t handle;
            if (bh_fleet_robot_handle_at(&fleet, slot, &handle) == BH_OK &&
                bh_fleet_get_robot(&fleet, handle, &info) == BH_OK &&
                info.charging) {
                charging_now++;
            }
        }
        if ((int)charging_now > charging_max) {
            charging_max = (int)charging_now;
        }
        CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK, "charge one lookup");
        if (bh_fleet_get_job(&fleet, job2, &jinfo) == BH_OK &&
            jinfo.state == BH_FLEET_JOB_COMPLETED) {
            CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK, "charge one final lookup");
            if (jinfo.state == BH_FLEET_JOB_COMPLETED) {
                break;
            }
        }
    }
    CHECK(charging_max <= 1, "only one robot charges at a time");
    CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK &&
          jinfo.state == BH_FLEET_JOB_COMPLETED, "charge job one completed");
    CHECK(bh_fleet_get_job(&fleet, job2, &jinfo) == BH_OK &&
          jinfo.state == BH_FLEET_JOB_COMPLETED, "charge job two completed");
    CHECK(bh_fleet_get_metrics(&fleet, &metrics) == BH_OK &&
          metrics.charging_station_contention >= 1u, "charging contention metric");
    CHECK(fleet.chargers[0].occupied_by_slot == -1, "single charger released");
    CHECK(bh_fleet_oracle_total_violations(&oracle) == 0u, "charging oracle clean");

    /* Mission timeout leaves no leaked resources and allows new work. */
    cfg.charger_count = 0u;
    init_map(&grid, 10u, 1u, 0.5f);
    cfg.max_robots = 1u;
    cfg.max_reservations = 2u;
    CHECK(bh_fleet_init(&fleet, &cfg, &grid) == BH_OK, "timeout init");
    CHECK(register_robot(&fleet, 61u, 0u, 0u, 90.0f, &h1), "timeout robot");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0u, 0u, 8u, 0u, 1u, 3u,
                              &job1) == BH_OK, "timeout job");
    for (i = 0u; i < 10u; i++) {
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "timeout step");
        CHECK(bh_fleet_get_job(&fleet, job1, &jinfo) == BH_OK, "timeout lookup");
        if (jinfo.state == BH_FLEET_JOB_FAILED) {
            break;
        }
    }
    CHECK(jinfo.state == BH_FLEET_JOB_FAILED &&
          jinfo.fault == BH_FLEET_FAULT_MISSION_TIMEOUT, "timeout job failed");
    CHECK(bh_fleet_get_robot(&fleet, h1, &info) == BH_OK &&
          info.status == BH_FLEET_ROBOT_IDLE && info.job_id == 0u &&
          info.path_count == 0u, "timeout robot cleaned up");
    CHECK(bh_fleet_submit_job(&fleet, BH_FLEET_JOB_MOVE, 0u, 0u, 1u, 0u, 1u, 10u,
                              &job2) == BH_OK, "timeout job slot reusable");
    for (i = 0u; i < 10u; i++) {
        CHECK(step_fleet(&fleet, &t, 100000000ull) == BH_OK, "timeout recovery step");
        CHECK(bh_fleet_get_job(&fleet, job2, &jinfo) == BH_OK, "timeout job two lookup");
        if (jinfo.state == BH_FLEET_JOB_COMPLETED) {
            break;
        }
    }
    CHECK(jinfo.state == BH_FLEET_JOB_COMPLETED, "new job completes after timeout");
}

static void print_warehouse_json(const bh_fleet_warehouse_result_t *r)
{
    printf("{\"seed\":%u,\"robots\":%u,\"missions_submitted\":%u,"
           "\"missions_completed\":%u,\"missions_failed\":%u,"
           "\"failure_scenarios\":%u,\"recovery_events\":%u,"
           "\"obstacle_events\":%u,\"charging_contention_events\":%u,"
           "\"oracle_violations\":%u,\"oracle_cell_overlap\":%u,"
           "\"oracle_head_on\":%u,\"oracle_separation\":%u,"
           "\"oracle_estop_motion\":%u,\"oracle_invalid\":%u,"
           "\"steps_executed\":%llu,\"minimum_steps\":%llu,"
           "\"memory_fleet_bytes\":%llu,\"memory_robot_bytes\":%llu,"
           "\"memory_oracle_bytes\":%llu,\"memory_job_bytes\":%llu,"
           "\"memory_reservation_bytes\":%llu,\"checksum\":%u,"
           "\"total_moves\":%u,\"replans\":%u,\"reservation_conflicts\":%u,"
           "\"deadlocks_detected\":%u,\"deadlock_recoveries\":%u,"
           "\"jobs_interrupted\":%u,\"jobs_reassigned\":%u,"
           "\"mission_timeouts\":%u,\"idle_steps\":%llu,"
           "\"wait_steps\":%llu,\"mission_completion_steps_sum\":%llu,"
           "\"coordinator_time_us\":%llu}\n",
           r->seed, r->robots, r->missions_submitted, r->missions_completed,
           r->missions_failed, r->failure_scenarios, r->recovery_events,
           r->obstacle_events, r->charging_contention_events, r->oracle_violations,
           r->oracle_cell_overlap, r->oracle_head_on, r->oracle_separation,
           r->oracle_estop_motion, r->oracle_invalid,
           (unsigned long long)r->steps_executed,
           (unsigned long long)r->minimum_steps,
           (unsigned long long)r->memory_fleet_bytes,
           (unsigned long long)r->memory_robot_bytes,
           (unsigned long long)r->memory_oracle_bytes,
           (unsigned long long)r->memory_job_bytes,
           (unsigned long long)r->memory_reservation_bytes,
           r->final_checksum, r->metrics.total_moves, r->metrics.replans,
           r->metrics.reservation_conflicts, r->metrics.deadlocks_detected,
           r->metrics.deadlock_recoveries, r->metrics.jobs_interrupted,
           r->metrics.jobs_reassigned, r->metrics.mission_timeouts,
           (unsigned long long)r->metrics.robot_idle_steps,
           (unsigned long long)r->metrics.total_wait_steps,
           (unsigned long long)r->metrics.mission_completion_steps_sum,
           (unsigned long long)r->metrics.coordinator_time_us);
}

static void test_warehouse_demo(void)
{
    bh_fleet_warehouse_result_t r1;
    bh_fleet_warehouse_result_t r2;
    bh_fleet_warehouse_result_t r3;
    clock_t start;
    clock_t end;

    start = clock();
    CHECK(bh_fleet_warehouse_demo(1234u, 10000ull, &r1) == BH_OK, "warehouse demo run one");
    end = clock();
    CHECK(bh_fleet_warehouse_demo(1234u, 10000ull, &r2) == BH_OK, "warehouse demo run two");
    {
        bh_fleet_warehouse_result_t c1 = r1;
        bh_fleet_warehouse_result_t c2 = r2;
        c1.metrics.coordinator_time_us = 0u;
        c2.metrics.coordinator_time_us = 0u;
        CHECK(memcmp(&c1, &c2, sizeof(c1)) == 0, "same seed deterministic result");
    }
    CHECK(bh_fleet_warehouse_demo(5678u, 10000ull, &r3) == BH_OK, "warehouse demo seed three");
    CHECK(r3.oracle_violations == 0u, "second seed oracle clean");

    CHECK(r1.robots == 4u, "warehouse four robots");
    CHECK(r1.missions_submitted >= 20u, "warehouse at least twenty missions");
    CHECK(r1.missions_completed + r1.missions_failed == r1.missions_submitted,
          "warehouse mission accounting");
    CHECK(r1.missions_completed >= 20u, "warehouse at least twenty completed");
    CHECK(r1.failure_scenarios >= 1u, "warehouse failure scenario");
    CHECK(r1.recovery_events >= 1u, "warehouse recovery event");
    CHECK(r1.obstacle_events >= 1u, "warehouse obstacle event");
    CHECK(r1.charging_contention_events >= 1u, "warehouse charging contention");
    CHECK(r1.oracle_violations == 0u, "warehouse oracle clean");
    CHECK(r1.oracle_head_on == 0u && r1.oracle_cell_overlap == 0u &&
          r1.oracle_separation == 0u && r1.oracle_estop_motion == 0u,
          "warehouse oracle categories clean");
    CHECK(r1.steps_executed >= 10000u, "warehouse at least ten thousand iterations");
    CHECK(r1.metrics.replans >= 1u, "warehouse replanning measured");
    CHECK(r1.metrics.reservation_conflicts >= 1u, "warehouse conflicts measured");
    CHECK(r1.memory_fleet_bytes < 200000u && r1.memory_robot_bytes > 0u &&
          r1.memory_oracle_bytes > 0u && r1.memory_job_bytes > 0u &&
          r1.memory_reservation_bytes > 0u, "bounded workspace measured");
    CHECK(r1.final_checksum != 0u, "checksum present");
    CHECK(r1.final_checksum != r3.final_checksum, "seed affects demo digest");
    {
        double seconds = (double)(end - start) / (double)CLOCKS_PER_SEC;
        printf("{\"host_demo_seconds\":%.6f,\"coordinator_time_us\":%llu}\n",
               seconds, (unsigned long long)r1.metrics.coordinator_time_us);
    }
    print_warehouse_json(&r1);
}

int main(void)
{
    test_config_and_registration();
    test_missions_and_queue();
    test_traffic_and_oracle();
    test_failures_and_charging();
    test_warehouse_demo();
    printf("{\"test\":\"BH-ROB-011A\",\"failures\":%d}\n", failures);
    return failures == 0 ? 0 : 1;
}
