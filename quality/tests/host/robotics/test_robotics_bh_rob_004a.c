#include <stdio.h>
#include <string.h>

#include "core/stacks/robotics/robotics_demo.h"
#define FABS(x) ((x) < 0.0f ? -(x) : (x))

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { failures++; printf("FAIL: %s\n", msg); } } while (0)

int main(void)
{
    bh_robot_config_t cfg;
    float lin, ang, wl, wr;
    bh_odometry_t odom;
    bh_robot_pose_t pose = {0};
    bh_robot_simulation_t sim;
    uint32_t seed = 123u;
    float noise;
    uint64_t t;
    int i;

    CHECK(bh_robot_config_default(&cfg) == BH_OK, "config default");
    CHECK(bh_robot_config_validate(&cfg) == BH_OK, "config valid");
    cfg.wheel_radius_m = 0.0f;
    CHECK(bh_robot_config_validate(&cfg) != BH_OK, "invalid config rejected");
    bh_robot_config_default(&cfg);

    /* Kinematics: straight line. */
    CHECK(bh_diff_drive_forward_kinematics(&cfg, 1.0f, 1.0f, &lin, &ang) == BH_OK, "fk straight");
    CHECK(lin > 0.999f && lin < 1.001f, "straight linear velocity");
    CHECK(FABS(ang) < 0.0001f, "straight angular velocity");

    /* In-place rotation. */
    CHECK(bh_diff_drive_forward_kinematics(&cfg, -1.0f, 1.0f, &lin, &ang) == BH_OK, "fk rotate");
    CHECK(FABS(lin) < 0.0001f, "rotation linear velocity");
    CHECK(ang > 0.0f, "rotation angular velocity");

    /* Inverse round trip. */
    CHECK(bh_diff_drive_inverse_kinematics(&cfg, 0.5f, 0.25f, &wl, &wr) == BH_OK, "ik");
    CHECK(bh_diff_drive_forward_kinematics(&cfg, wl, wr, &lin, &ang) == BH_OK, "fk2");
    CHECK(FABS(lin - 0.5f) < 0.001f && FABS(ang - 0.25f) < 0.001f, "round trip");

    /* Odometry straight line. */
    CHECK(bh_odometry_init(&odom, &cfg, 0) == BH_OK, "odom init");
    CHECK(bh_odometry_update_counts(&odom, 0, 0, 1000000ull) == BH_OK, "odom first");
    CHECK(bh_odometry_update_counts(&odom, 1000, 1000, 2000000ull) == BH_OK, "odom second");
    CHECK(odom.pose.x_m > 0.0f, "odom moved forward");
    CHECK(FABS(odom.pose.y_m) < 0.001f, "odom no lateral drift");

    /* Encoder wrap. */
    {
        bh_odometry_t w;
        bh_odometry_init(&w, &cfg, 0);
        bh_odometry_update_counts(&w, 4000, 4000, 1000000ull);
        bh_odometry_update_counts(&w, 100, 100, 2000000ull);
        CHECK(w.pose.x_m > 0.0f, "wrap handled");
    }

    /* Timestamp discontinuity. */
    {
        bh_odometry_t ts;
        bh_odometry_init(&ts, &cfg, 0);
        bh_odometry_update_counts(&ts, 0, 0, 1000000ull);
        CHECK(bh_odometry_update_counts(&ts, 10, 10, 900000ull) != BH_OK, "bad timestamp rejected");
        CHECK(ts.valid == 0u || ts.timestamp_valid == 0u, "timestamp invalid status");
    }

    /* Noise helper deterministic. */
    seed = 999u;
    noise = bh_robotics_uniform_noise(&seed, 1.0f);
    {
        uint32_t seed2 = 999u;
        float noise2 = bh_robotics_uniform_noise(&seed2, 1.0f);
        CHECK(noise == noise2, "deterministic noise");
    }

    /* Simulation and 10,000 iterations. */
    CHECK(bh_robot_simulation_init(&sim, &cfg, 10000000ull, 7u) == BH_OK, "sim init");
    for (i = 0; i < 10000; i++) {
        CHECK(bh_robot_simulation_step(&sim, 0.5f, 0.1f) == BH_OK, "sim step");
    }
    CHECK(sim.steps == 10000u, "10k steps");
    CHECK(sim.estimated_pose.valid, "estimated pose valid");

    /* Fault injection. */
    CHECK(bh_robot_simulation_inject_slip(&sim, 0.2f) == BH_OK, "slip inject");
    CHECK(bh_robot_simulation_inject_sensor_disconnect(&sim) == BH_OK, "disconnect inject");
    CHECK(bh_robot_simulation_step(&sim, 0.5f, 0.1f) == BH_OK, "step while disconnected");
    CHECK(sim.sensor_connected == 0u, "disconnect latched");
    CHECK(bh_robot_simulation_clear_faults(&sim) == BH_OK, "clear faults");
    CHECK(sim.sensor_connected == 1u, "reconnected");

    /* CSV output. */
    {
        char buf[256];
        CHECK(bh_robot_simulation_render_csv(&sim, buf, sizeof(buf)) == BH_OK, "csv");
        CHECK(strstr(buf, ",") != 0, "csv has comma");
    }

    /* Invalid LBA-like config and null checks. */
    CHECK(bh_odometry_init(0, &cfg, 0) != BH_OK, "null odometry rejected");
    CHECK(bh_sensor_fusion_init(0, &cfg, 0.5f) != BH_OK, "null fusion rejected");

    printf("BH-ROB-004A self-test failures: %d\n", failures);
    return failures == 0 ? 0 : 1;
}
