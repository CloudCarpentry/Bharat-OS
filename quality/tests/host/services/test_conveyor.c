/* The conveyor from its sensor to its drive, without the programs around it: the real sensor
 * hub, controller and actuator policy with the simulated belt, on a clock that the test moves. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "actuator_policy.h"
#include "belt_control.h"
#include "conveyor_model.h"
#include "sensor_hub.h"

#define MS 1000000ULL
#define SENSOR 24u
#define DRIVE 1u

static const bh_belt_control_t g_settings = {.target = 0.5f, .full_speed = 1.0f, .gain = 0.5f,
                                             .sensor = SENSOR, .max_age_ns = 50u * MS};

static bh_sensor_sample_t sample_at(uint64_t time_ns, float speed) {
    return (bh_sensor_sample_t){.sensor = SENSOR, .type = BH_SENSOR_SPEED, .timestamp_ns = time_ns,
                                .flags = BH_SENSOR_SAMPLE_VALID, .value_count = 1u, .values = {speed}};
}

static void test_control(void) {
    bh_belt_control_t belt = g_settings;
    /* Nothing to go by: off */
    assert(bh_belt_command(&belt, 100u * MS).flags == BH_ACTUATOR_COMMAND_DISARM);

    bh_sensor_sample_t sample = sample_at(100u * MS, 0.5f);
    bh_belt_sample(&belt, &sample, 101u * MS);
    bh_actuator_command_t command = bh_belt_command(&belt, 110u * MS);
    assert(command.flags == BH_ACTUATOR_COMMAND_NORMALIZED && fabsf(command.value - 0.5f) < 1e-5f);
    assert(command.request_id == 100u * MS); /* the age of the sample, not of the command */

    /* Only for as long as the sample is new */
    assert(bh_belt_command(&belt, 150u * MS).flags == BH_ACTUATOR_COMMAND_NORMALIZED);
    assert(bh_belt_command(&belt, 151u * MS).flags == BH_ACTUATOR_COMMAND_DISARM);
    assert(bh_belt_command(&belt, 99u * MS).flags == BH_ACTUATOR_COMMAND_DISARM);

    /* An older sample, and one of another sensor, change nothing */
    sample = sample_at(90u * MS, 0.0f);
    bh_belt_sample(&belt, &sample, 111u * MS);
    sample = sample_at(110u * MS, 0.0f);
    sample.sensor = SENSOR + 1u;
    bh_belt_sample(&belt, &sample, 111u * MS);
    assert(belt.sample_ns == 100u * MS && belt.speed == 0.5f);

    /* Too slow gets more power, too fast less, and never outside of 0 to 1 */
    static const float speeds[] = {0.4f, 0.6f, -100.0f, 100.0f};
    static const float powers[] = {0.55f, 0.45f, 1.0f, 0.0f};
    for (uint32_t i = 0; i < 4u; ++i) {
        sample = sample_at((120u + i) * MS, speeds[i]);
        bh_belt_sample(&belt, &sample, 124u * MS);
        assert(fabsf(bh_belt_command(&belt, 124u * MS).value - powers[i]) < 1e-5f);
    }

    /* A sample that is not good also ends the last good one */
    for (uint32_t kind = 0; kind < 7u; ++kind) {
        bh_sensor_sample_t good = sample_at(200u * MS, 0.5f);
        belt = g_settings;
        bh_belt_sample(&belt, &good, 200u * MS);
        assert(bh_belt_command(&belt, 200u * MS).flags == BH_ACTUATOR_COMMAND_NORMALIZED);
        bh_sensor_sample_t bad = sample_at(201u * MS, 0.5f);
        switch (kind) {
        case 0: bad.flags = BH_SENSOR_SAMPLE_FAULT; break;
        case 1: bad.flags = BH_SENSOR_SAMPLE_VALID | BH_SENSOR_SAMPLE_STALE; break;
        case 2: bad.values[0] = NAN; break;
        case 3: bad.values[0] = INFINITY; break;
        case 4: bad.timestamp_ns = 203u * MS; break; /* from the future */
        case 5: bad.value_count = 0u; break;
        default: bad.type = BH_SENSOR_DISTANCE; break;
        }
        bh_belt_sample(&belt, &bad, 202u * MS);
        assert(bh_belt_command(&belt, 202u * MS).flags == BH_ACTUATOR_COMMAND_DISARM);
    }
}

static void test_model(void) {
    bh_conveyor_model_t belt = {0};
    bh_conveyor_drive_t drive = {.power = BH_CONVEYOR_FULL_DRIVE, .alive = 7u};
    uint64_t now = 1000u * MS;
    /* What was in the registers before does not start it */
    for (uint32_t i = 0; i < 10u; ++i, now += 5u * MS) bh_conveyor_step(&belt, &drive, false, now);
    assert(!belt.drive_is_on && belt.speed_um_s == 0);
    for (uint32_t i = 0; i < 400u; ++i, now += 5u * MS) {
        ++drive.alive;
        bh_conveyor_step(&belt, &drive, false, now);
    }
    assert(belt.drive_is_on && belt.speed_um_s > 980000 && belt.speed_um_s <= BH_CONVEYOR_FULL_SPEED_UM_S);

    /* Goes off by itself without writes, and the belt runs out */
    const uint64_t last = now - 5u * MS;
    while (belt.drive_is_on) {
        bh_conveyor_step(&belt, &drive, false, now);
        now += 5u * MS;
    }
    assert(belt.changed_ns - last > 100u * MS && belt.changed_ns - last <= 105u * MS);
    assert(belt.speed_um_s > 500000);
    for (uint32_t i = 0; i < 400u; ++i, now += 5u * MS) bh_conveyor_step(&belt, &drive, false, now);
    assert(belt.speed_um_s == 0);

    /* The emergency stop needs nobody else, and a power that does not exist is off */
    ++drive.alive;
    bh_conveyor_step(&belt, &drive, false, now);
    assert(belt.drive_is_on);
    ++drive.alive;
    bh_conveyor_step(&belt, &drive, true, now + MS);
    assert(!belt.drive_is_on);
    drive = (bh_conveyor_drive_t){.power = BH_CONVEYOR_FULL_DRIVE + 1u, .alive = drive.alive + 1u};
    bh_conveyor_step(&belt, &drive, false, now + 2u * MS);
    assert(!belt.drive_is_on);
}

/* ---- All of it together ---- */

static bh_belt_control_t g_belt;
static bh_conveyor_drive_t g_drive;
static uint64_t g_now;

static void to_control(uint32_t subscriber, const bh_sensor_reading_t *reading, void *context) {
    (void)subscriber;
    (void)context;
    bh_sensor_sample_t sample = sample_at(reading->timestamp_ns, reading->value);
    if (!reading->valid) sample.flags = BH_SENSOR_SAMPLE_FAULT;
    bh_belt_sample(&g_belt, &sample, g_now);
}

static int to_drive(uint32_t actuator, float output, bool safe, void *context) {
    (void)actuator;
    (void)context;
    g_drive.power = safe ? 0u : (uint32_t)(output * (float)BH_CONVEYOR_FULL_DRIVE);
    return 0;
}

typedef enum { NOTHING, SENSOR_STOPS, SENSOR_LIES, CONTROL_STOPS, FAULTS } fault_t;

static void test_loop(void) {
    static bh_sensor_hub_t hub;
    static bh_act_policy_mgr_t policy;
    const bh_sensor_caller_t reader = {.caller_id = 1u, .rights = 0x1Fu};
    const bh_act_caller_t supervisor = {.caller_id = 1u, .rights = BH_ACT_RIGHT_REGISTER |
        BH_ACT_RIGHT_SAFE_STATE | BH_ACT_RIGHT_FAULT_ADMIN};
    const bh_act_caller_t controller = {.caller_id = 2u, .rights = BH_ACT_RIGHT_OWN |
        BH_ACT_RIGHT_CONTROL | BH_ACT_RIGHT_SAFE_STATE};
    const bh_sensor_config_t sensor = {.sample_rate_hz = 100u, .staleness_timeout_ns = 50u * MS,
        .min_valid = -0.1f, .max_valid = 1.2f, .check_bounds = true};
    const bh_sensor_calibration_t scale = {.scale = 0.000001f, .enabled = true};
    const bh_act_policy_cfg_t drive = {.max_output = 1.0f, .max_rate_per_sec = 2.0f,
        .max_rate_interval_ns = 20u * MS, .heartbeat_timeout_ns = 100u * MS, .exclusive_ownership = true};
    bh_conveyor_model_t belt = {0};
    g_belt = g_settings;
    g_now = 1000u * MS;
    bh_sensor_hub_init(&hub);
    assert(bh_sensor_hub_register(&hub, &reader, SENSOR, "belt", BH_SENSOR_BACKEND_VIRTUAL,
                                  BH_SENSOR_UNIT_MPS, &sensor) == BH_SENSOR_OK);
    assert(bh_sensor_hub_set_calibration(&hub, &reader, SENSOR, &scale) == BH_SENSOR_OK);
    assert(bh_sensor_hub_subscribe(&hub, &reader, SENSOR, to_control, NULL) == BH_SENSOR_OK);
    bh_act_policy_init(&policy, to_drive, NULL);
    assert(bh_act_policy_register(&policy, &supervisor, DRIVE, "belt", BH_ACT_KIND_MOTOR, &drive) == BH_ACT_OK);
    assert(bh_act_policy_acquire(&policy, &controller, DRIVE, g_now) == BH_ACT_OK);
    assert(bh_act_policy_enter_safe_state(&policy, &supervisor, DRIVE, BH_ACT_FAULT_REQUESTED) == BH_ACT_OK);

    uint32_t last_power = 0u;
    for (fault_t fault = NOTHING; fault < FAULTS; ++fault) {
        uint64_t failed = 0u;
        /* 3 s to get to the speed, 2 s with the fault, 1 s without it but not released */
        for (uint32_t step = 0; step < 600u; ++step, g_now += 10u * MS) {
            const bool is_on = step >= 300u && step < 500u;
            const fault_t now = is_on ? fault : NOTHING;
            if (step == 10u) assert(bh_act_policy_clear_fault(&policy, &supervisor, DRIVE) == BH_ACT_OK);
            if (step == 300u) {
                assert(belt.speed_um_s > 480000 && belt.speed_um_s < 520000);
                failed = g_now;
            }

            ++g_drive.alive;
            bh_conveyor_step(&belt, &g_drive, false, g_now);
            if (now != SENSOR_STOPS)
                (void)bh_sensor_hub_publish(&hub, &reader, SENSOR,
                    now == SENSOR_LIES ? 2.0e9f : (float)belt.speed_um_s, g_now, g_now, NULL);
            (void)bh_sensor_hub_check_silence(&hub, g_now);
            if (now != CONTROL_STOPS) {
                const bh_actuator_command_t command = bh_belt_command(&g_belt, g_now);
                if (command.flags == BH_ACTUATOR_COMMAND_NORMALIZED) {
                    (void)bh_act_policy_command(&policy, &controller, DRIVE,
                        bh_act_policy_ramp(&policy, DRIVE, command.value, g_now), g_now,
                        command.request_id + 100u * MS);
                } else {
                    (void)bh_act_policy_enter_safe_state(&policy, &controller, DRIVE, BH_ACT_FAULT_REQUESTED);
                }
            }
            (void)bh_act_policy_tick(&policy, g_now);

            /* Never a jump up: at most 2.0 per second, and 20 ms of that after a pause */
            assert(g_drive.power <= last_power + (step < 12u ? 401u : 201u));
            last_power = g_drive.power;
            if (failed != 0u && fault != NOTHING && g_now - failed > 110u * MS) assert(g_drive.power == 0u);
        }
        if (fault == NOTHING) {
            assert(belt.drive_is_on);
            assert(bh_act_policy_enter_safe_state(&policy, &supervisor, DRIVE, BH_ACT_FAULT_REQUESTED) == BH_ACT_OK);
        } else {
            assert(!belt.drive_is_on && belt.speed_um_s == 0);
        }
    }
}

int main(void) {
    test_control();
    test_model();
    test_loop();
    printf("PASS: test_conveyor\n");
    return 0;
}
