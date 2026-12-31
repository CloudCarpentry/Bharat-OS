#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "core/stacks/robotics/robotics_demo.h"
#include "core/drivers/sensor/virtual/virtual_encoder.h"

#define STEP_NS 10000000ull

static float fabs_local(float value)
{
    return (value < 0.0f) ? -value : value;
}

static float make_nan(void)
{
    uint32_t bits = 0x7fc00000u;
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static uint64_t run_steps(bh_robotics_demo_t *demo, uint64_t now_ns, uint32_t steps)
{
    uint32_t i;
    for (i = 0u; i < steps; i++) {
        now_ns += STEP_NS;
        assert(bh_robotics_demo_closed_loop_step(demo, now_ns) == BH_OK);
    }
    return now_ns;
}

static uint64_t run_until_latched(bh_robotics_demo_t *demo, uint64_t now_ns, uint32_t max_steps)
{
    uint32_t i;
    bh_robotics_control_report_t report;
    for (i = 0u; i < max_steps; i++) {
        now_ns += STEP_NS;
        assert(bh_robotics_demo_closed_loop_step(demo, now_ns) == BH_OK);
        assert(bh_robotics_demo_get_control_report(demo, &report) == BH_OK);
        if (report.fault_latched != 0u) {
            break;
        }
    }
    return now_ns;
}

static void test_encoder_direction_and_wrapping(void)
{
    bh_virtual_encoder_t encoder;
    bh_sensor_sample_t sample;

    bh_virtual_encoder_init(&encoder, 360u);
    assert(encoder.position_counts == 0);
    assert(encoder.direction == BH_ENCODER_DIRECTION_STOPPED);

    bh_virtual_encoder_update(&encoder, 100, 10000000ull);
    assert(encoder.position_counts == 100);
    assert(encoder.direction == BH_ENCODER_DIRECTION_FORWARD);
    assert(fabs_local(encoder.velocity_counts_per_sec - 10000.0f) < 1.0f);

    /* Forward wrap past one revolution. */
    bh_virtual_encoder_update(&encoder, 300, 20000000ull);
    assert(encoder.position_counts == 40);
    assert(encoder.direction == BH_ENCODER_DIRECTION_FORWARD);

    /* Reverse wrap below zero. */
    bh_virtual_encoder_update(&encoder, -100, 30000000ull);
    assert(encoder.position_counts == 300);
    assert(encoder.direction == BH_ENCODER_DIRECTION_REVERSE);
    assert(encoder.velocity_counts_per_sec < 0.0f);

    /* Stop keeps position and reports zero velocity. */
    bh_virtual_encoder_update(&encoder, 0, 40000000ull);
    assert(encoder.position_counts == 300);
    assert(encoder.direction == BH_ENCODER_DIRECTION_STOPPED);
    assert(encoder.velocity_counts_per_sec == 0.0f);

    assert(bh_virtual_encoder_read(&encoder, &sample) == BH_OK);
    assert(sample.type == (uint32_t)BH_SENSOR_SPEED);
    assert(sample.timestamp_ns == 40000000ull);
    assert((sample.flags & BH_SENSOR_SAMPLE_VALID) != 0u);
    assert(sample.value_count == 3u);
    assert(sample.values[0] == 0.0f);
    assert(sample.values[1] == 300.0f);
    assert(sample.values[2] == 0.0f);

    /* Multiple whole turns wrap cleanly. */
    bh_virtual_encoder_update(&encoder, 100000, 50000000ull);
    assert(encoder.position_counts >= 0 && encoder.position_counts < 360);
    assert(encoder.position_counts == 220);
    assert(encoder.direction == BH_ENCODER_DIRECTION_FORWARD);
}

static void test_encoder_sample_validation_contract(void)
{
    bh_sensor_sample_t sample = {
        .sensor = (bh_sensor_id_t)BH_SENSOR_SPEED,
        .type = (uint32_t)BH_SENSOR_SPEED,
        .timestamp_ns = 1000000000ull,
        .flags = BH_SENSOR_SAMPLE_VALID,
        .value_count = 3u,
        .values = {1000.0f, 100.0f, 1.0f, 0.0f}
    };
    bh_robotics_fault_reason_t reason;

    assert(bh_robotics_validate_encoder_sample(&sample, 1000000000ull, 100000000ull,
                                               2000.0f, 360, &reason) == BH_OK);
    assert(reason == BH_ROBOTICS_FAULT_NONE);

    sample.timestamp_ns = 1000000001ull;
    assert(bh_robotics_validate_encoder_sample(&sample, 1000000000ull, 100000000ull,
                                               2000.0f, 360, &reason) != BH_OK);
    assert(reason == BH_ROBOTICS_FAULT_FUTURE_TIMESTAMP);

    sample.timestamp_ns = 800000000ull;
    assert(bh_robotics_validate_encoder_sample(&sample, 1000000000ull, 100000000ull,
                                               2000.0f, 360, &reason) != BH_OK);
    assert(reason == BH_ROBOTICS_FAULT_STALE_TIMESTAMP);

    sample.timestamp_ns = 1000000000ull;
    sample.value_count = 2u;
    assert(bh_robotics_validate_encoder_sample(&sample, 1000000000ull, 100000000ull,
                                               2000.0f, 360, &reason) != BH_OK);
    assert(reason == BH_ROBOTICS_FAULT_VALUE_COUNT);
    sample.value_count = 3u;

    sample.values[0] = make_nan();
    assert(bh_robotics_validate_encoder_sample(&sample, 1000000000ull, 100000000ull,
                                               2000.0f, 360, &reason) != BH_OK);
    assert(reason == BH_ROBOTICS_FAULT_INVALID_FLOAT);
    sample.values[0] = 1000.0f;

    sample.values[0] = 5000.0f;
    assert(bh_robotics_validate_encoder_sample(&sample, 1000000000ull, 100000000ull,
                                               2000.0f, 360, &reason) != BH_OK);
    assert(reason == BH_ROBOTICS_FAULT_OUT_OF_RANGE);
    sample.values[0] = 1000.0f;

    sample.values[1] = 360.0f;
    assert(bh_robotics_validate_encoder_sample(&sample, 1000000000ull, 100000000ull,
                                               2000.0f, 360, &reason) != BH_OK);
    assert(reason == BH_ROBOTICS_FAULT_OUT_OF_RANGE);
    sample.values[1] = 100.0f;

    sample.values[2] = 2.0f;
    assert(bh_robotics_validate_encoder_sample(&sample, 1000000000ull, 100000000ull,
                                               2000.0f, 360, &reason) != BH_OK);
    assert(reason == BH_ROBOTICS_FAULT_OUT_OF_RANGE);
    sample.values[2] = 1.0f;

    sample.flags = BH_SENSOR_SAMPLE_FAULT;
    assert(bh_robotics_validate_encoder_sample(&sample, 1000000000ull, 100000000ull,
                                               2000.0f, 360, &reason) != BH_OK);
    assert(reason == BH_ROBOTICS_FAULT_DISCONNECTED);

    sample.flags = 0u;
    assert(bh_robotics_validate_encoder_sample(&sample, 1000000000ull, 100000000ull,
                                               2000.0f, 360, &reason) != BH_OK);
    assert(reason == BH_ROBOTICS_FAULT_INVALID_FLAGS);
}

static void test_closed_loop_init_uses_calculated_command(void)
{
    bh_robotics_demo_t demo;
    bh_robotics_control_report_t report;
    uint32_t index;

    assert(bh_robotics_demo_init_closed_loop(&demo, 0) == BH_OK);
    for (index = 0u; index < BH_VIRTUAL_MOTOR_COUNT; index++) {
        assert(demo.platform.motors.motors[index].armed == 0u);
        assert(demo.platform.motors.motors[index].output == 0.0f);
    }
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.outputs_enabled == 0u);
    assert(report.fault_latched == 0u);

    assert(bh_robotics_demo_set_speed(&demo, 1.0f) == BH_OK);
    assert(bh_robotics_demo_closed_loop_step(&demo, 0u) == BH_OK);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.outputs_enabled == 1u);
    assert(report.fault_latched == 0u);
    /* First calculated output is kp * error, not the old fixed 0.72 command. */
    assert(fabs_local(report.controller_output - 0.6f) < 1e-4f);
    assert(fabs_local(report.motor_output - 0.6f) < 1e-4f);
    assert(demo.platform.motors.motors[0].armed == 1u);
    for (index = 1u; index < BH_VIRTUAL_MOTOR_COUNT; index++) {
        assert(demo.platform.motors.motors[index].armed == 0u);
        assert(demo.platform.motors.motors[index].output == 0.0f);
    }
}

static void test_speed_convergence_and_report(void)
{
    bh_robotics_demo_t demo;
    bh_robotics_control_report_t report;
    char output[1024];
    uint64_t now = 0u;

    assert(bh_robotics_demo_init_closed_loop(&demo, 0) == BH_OK);
    assert(bh_robotics_demo_set_speed(&demo, 1.0f) == BH_OK);
    now = run_steps(&demo, now, 400u); /* 4 seconds at 100 Hz */

    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_latched == 0u);
    assert(report.fault_reason == BH_ROBOTICS_FAULT_NONE);
    assert(report.outputs_enabled == 1u);
    assert(report.state == BH_ROBOTICS_STATE_NORMAL);
    assert(fabs_local(report.measured_speed_mps - 1.0f) < 0.05f);
    assert(fabs_local(report.tracking_error_mps) < 0.05f);
    assert(report.controller_output >= 0.0f && report.controller_output <= 1.0f);
    assert(report.encoder_direction == BH_ENCODER_DIRECTION_FORWARD);
    assert(report.valid_feedback >= 400u);
    assert(report.rejected_samples == 0u);
    printf("tracking result: requested=%.3f measured=%.3f output=%.3f error=%.3f\n",
           report.requested_speed_mps, report.measured_speed_mps,
           report.controller_output, report.tracking_error_mps);

    assert(bh_robotics_demo_render_control_report(&demo, output, sizeof(output)) == BH_OK);
    assert(strstr(output, "requested_speed_mps=1.000") != 0);
    assert(strstr(output, "fault_state=NONE") != 0);
    assert(strstr(output, "outputs_enabled=1") != 0);
    assert(strstr(output, "measured_speed_mps=") != 0);
    assert(strstr(output, "controller_output=") != 0);
    assert(strstr(output, "tracking_error_mps=") != 0);

    /* Setpoint change converges too. */
    assert(bh_robotics_demo_set_speed(&demo, 0.5f) == BH_OK);
    now = run_steps(&demo, now, 400u);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(fabs_local(report.measured_speed_mps - 0.5f) < 0.05f);
}

static void test_output_saturation_and_anti_windup(void)
{
    bh_robotics_demo_t demo;
    bh_robotics_control_report_t report;
    uint64_t now = 0u;
    uint32_t i;

    assert(bh_robotics_demo_init_closed_loop(&demo, 0) == BH_OK);
    assert(bh_robotics_demo_set_speed(&demo, 5.0f) == BH_OK); /* above plant maximum */
    for (i = 0u; i < 100u; i++) {
        now += STEP_NS;
        assert(bh_robotics_demo_closed_loop_step(&demo, now) == BH_OK);
        assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
        assert(report.controller_output <= 1.0f);
        assert(report.controller_output >= 0.0f);
    }
    assert(report.fault_latched == 0u);
    assert(report.output_saturated != 0u);
    assert(fabs_local(report.controller_output - 1.0f) < 1e-6f);
    assert(report.saturation_count > 0u);
    assert(report.anti_windup_count > 0u);
    assert(fabs_local(report.measured_speed_mps - 2.0f) < 0.05f);

    /* After saturation, a lower setpoint converges without a large overshoot. */
    assert(bh_robotics_demo_set_speed(&demo, 0.5f) == BH_OK);
    for (i = 0u; i < 400u; i++) {
        now += STEP_NS;
        assert(bh_robotics_demo_closed_loop_step(&demo, now) == BH_OK);
        assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
        assert(report.measured_speed_mps <= 2.05f);
    }
    assert(report.fault_latched == 0u);
    assert(fabs_local(report.measured_speed_mps - 0.5f) < 0.05f);
}

static void test_missing_and_malformed_feedback(void)
{
    bh_robotics_demo_t demo;
    bh_robotics_control_report_t report;
    uint64_t now = 0u;

    assert(bh_robotics_demo_init_closed_loop(&demo, 0) == BH_OK);
    assert(bh_robotics_demo_set_speed(&demo, 1.0f) == BH_OK);
    now = run_steps(&demo, now, 200u);

    /* Encoder disconnect injection. */
    assert(bh_robotics_demo_inject_fault(&demo, BH_ROBOTICS_INJECT_ENCODER_DISCONNECT) == BH_OK);
    now = run_until_latched(&demo, now, 5u);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_latched != 0u);
    assert(report.fault_reason == BH_ROBOTICS_FAULT_DISCONNECTED);
    assert(report.outputs_enabled == 0u);
    assert(report.motor_output == 0.0f);
    assert(demo.platform.motors.motors[0].armed == 0u);
    assert(report.rejected_samples > 0u);
    assert(report.safe_state_entries > 0u);

    /* Clear injection but do not step: the cached sample is still invalid. */
    assert(bh_robotics_demo_clear_injection(&demo) == BH_OK);
    assert(bh_robotics_demo_recover(&demo) != BH_OK);
    assert(demo.fault_latched != 0u);

    /* A fresh step updates the encoder, then recovery succeeds. */
    now = run_steps(&demo, now, 1u);
    assert(bh_robotics_demo_recover(&demo) == BH_OK);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_latched == 0u);
    assert(report.outputs_enabled == 0u);
    now = run_steps(&demo, now, 1u);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.outputs_enabled == 1u);
    assert(report.fault_latched == 0u);

    /* Malformed sample (wrong value count). */
    assert(bh_robotics_demo_inject_fault(&demo, BH_ROBOTICS_INJECT_MALFORMED) == BH_OK);
    now = run_until_latched(&demo, now, 5u);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_reason == BH_ROBOTICS_FAULT_VALUE_COUNT);
    assert(report.outputs_enabled == 0u);
    assert(bh_robotics_demo_clear_injection(&demo) == BH_OK);
    now = run_steps(&demo, now, 1u);
    assert(bh_robotics_demo_recover(&demo) == BH_OK);
}

static void test_future_stale_and_timing_failures(void)
{
    bh_robotics_demo_t demo;
    bh_robotics_control_report_t report;
    uint64_t now = 0u;

    assert(bh_robotics_demo_init_closed_loop(&demo, 0) == BH_OK);
    assert(bh_robotics_demo_set_speed(&demo, 1.0f) == BH_OK);
    now = run_steps(&demo, now, 200u);

    /* Future-dated timestamp injection. */
    assert(bh_robotics_demo_inject_fault(&demo, BH_ROBOTICS_INJECT_TIMING_FUTURE) == BH_OK);
    now = run_until_latched(&demo, now, 5u);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_reason == BH_ROBOTICS_FAULT_FUTURE_TIMESTAMP);
    assert(report.outputs_enabled == 0u);
    assert(report.safe_state_entries > 0u);
    assert(bh_robotics_demo_clear_injection(&demo) == BH_OK);
    now = run_steps(&demo, now, 1u);
    assert(bh_robotics_demo_recover(&demo) == BH_OK);

    /* Stale timestamp injection. */
    assert(bh_robotics_demo_inject_fault(&demo, BH_ROBOTICS_INJECT_TIMING_STALE) == BH_OK);
    now = run_until_latched(&demo, now, 5u);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_reason == BH_ROBOTICS_FAULT_STALE_TIMESTAMP);
    assert(bh_robotics_demo_clear_injection(&demo) == BH_OK);
    now = run_steps(&demo, now, 1u);
    assert(bh_robotics_demo_recover(&demo) == BH_OK);
    now = run_steps(&demo, now, 1u);

    /* Injected step overrun. */
    assert(bh_robotics_demo_inject_fault(&demo, BH_ROBOTICS_INJECT_TIMING_MAX_DT) == BH_OK);
    now = run_until_latched(&demo, now, 2u);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_reason == BH_ROBOTICS_FAULT_TIMING);
    assert(bh_robotics_demo_clear_injection(&demo) == BH_OK);
    now = run_steps(&demo, now, 2u);
    assert(bh_robotics_demo_recover(&demo) == BH_OK);

    /* Caller step overrun without injection. */
    now += 500000000ull;
    assert(bh_robotics_demo_closed_loop_step(&demo, now) == BH_OK);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_latched != 0u);
    assert(report.fault_reason == BH_ROBOTICS_FAULT_TIMING);

    /* Caller time regression. */
    assert(bh_robotics_demo_clear_injection(&demo) == BH_OK);
    now = run_steps(&demo, now, 2u);
    assert(bh_robotics_demo_recover(&demo) == BH_OK);
    assert(bh_robotics_demo_closed_loop_step(&demo, now - 1000ull) == BH_OK);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_latched != 0u);
    assert(report.fault_reason == BH_ROBOTICS_FAULT_TIMING);
}

static void test_actuator_command_failure(void)
{
    bh_robotics_demo_t demo;
    bh_robotics_control_report_t report;
    uint64_t now = 0u;

    assert(bh_robotics_demo_init_closed_loop(&demo, 0) == BH_OK);
    assert(bh_robotics_demo_set_speed(&demo, 1.0f) == BH_OK);
    now = run_steps(&demo, now, 200u);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.outputs_enabled == 1u);

    /* Revoke the actuator grant: the manager rejects the calculated write. */
    assert(bh_robotics_demo_inject_fault(&demo, BH_ROBOTICS_INJECT_ACTUATOR_REJECT) == BH_OK);
    now += STEP_NS;
    assert(bh_robotics_demo_closed_loop_step(&demo, now) == BH_OK);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_latched != 0u);
    assert(report.fault_reason == BH_ROBOTICS_FAULT_ACTUATOR_REJECTED);
    assert(report.outputs_enabled == 0u);
    assert(report.motor_output == 0.0f);
    assert(demo.platform.motors.motors[0].armed == 0u);
    assert(demo.counters.actuator_rejections > 0u);

    assert(bh_robotics_demo_clear_injection(&demo) == BH_OK);
    now = run_steps(&demo, now, 1u);
    assert(bh_robotics_demo_recover(&demo) == BH_OK);
    now = run_steps(&demo, now, 1u);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.outputs_enabled == 1u);
    assert(report.fault_latched == 0u);
}

static void test_frozen_feedback_and_stall(void)
{
    bh_robotics_demo_t demo;
    bh_robotics_control_report_t report;
    uint64_t now = 0u;

    assert(bh_robotics_demo_init_closed_loop(&demo, 0) == BH_OK);
    assert(bh_robotics_demo_set_speed(&demo, 1.0f) == BH_OK);
    now = run_steps(&demo, now, 200u);

    /* Frozen encoder feedback. */
    assert(bh_robotics_demo_inject_fault(&demo, BH_ROBOTICS_INJECT_FROZEN_FEEDBACK) == BH_OK);
    now = run_until_latched(&demo, now, 30u);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_latched != 0u);
    assert(report.fault_reason == BH_ROBOTICS_FAULT_FROZEN_FEEDBACK);
    assert(report.outputs_enabled == 0u);
    assert(report.safe_state_entries > 0u);
    assert(demo.counters.frozen_feedback > 0u);

    assert(bh_robotics_demo_clear_injection(&demo) == BH_OK);
    now = run_steps(&demo, now, 1u);
    assert(bh_robotics_demo_recover(&demo) == BH_OK);
    now = run_steps(&demo, now, 400u);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_latched == 0u);
    assert(fabs_local(report.measured_speed_mps - 1.0f) < 0.05f);

    /* Simulated motor stall. */
    assert(bh_robotics_demo_inject_fault(&demo, BH_ROBOTICS_INJECT_MOTOR_STALL) == BH_OK);
    now = run_until_latched(&demo, now, 60u);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_latched != 0u);
    assert(report.fault_reason == BH_ROBOTICS_FAULT_MOTOR_STALL);
    assert(report.outputs_enabled == 0u);
    assert(report.motor_output == 0.0f);
    assert(demo.counters.motor_stalls > 0u);

    assert(bh_robotics_demo_clear_injection(&demo) == BH_OK);
    now = run_steps(&demo, now, 1u);
    assert(bh_robotics_demo_recover(&demo) == BH_OK);
    now = run_steps(&demo, now, 400u);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_latched == 0u);
    assert(report.outputs_enabled == 1u);
    assert(fabs_local(report.measured_speed_mps - 1.0f) < 0.05f);
}

static void test_sensor_drift(void)
{
    bh_robotics_demo_t demo;
    bh_robotics_control_report_t report;
    uint64_t now = 0u;

    assert(bh_robotics_demo_init_closed_loop(&demo, 0) == BH_OK);
    assert(bh_robotics_demo_set_speed(&demo, 1.0f) == BH_OK);
    now = run_steps(&demo, now, 200u);

    assert(bh_robotics_demo_inject_fault(&demo, BH_ROBOTICS_INJECT_SENSOR_DRIFT) == BH_OK);
    now = run_until_latched(&demo, now, 100u);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_latched != 0u);
    assert(report.fault_reason == BH_ROBOTICS_FAULT_SENSOR_DRIFT);
    assert(report.outputs_enabled == 0u);
    assert(demo.counters.out_of_range > 0u);

    assert(bh_robotics_demo_clear_injection(&demo) == BH_OK);
    now = run_steps(&demo, now, 1u);
    assert(bh_robotics_demo_recover(&demo) == BH_OK);
    now = run_steps(&demo, now, 400u);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_latched == 0u);
    assert(fabs_local(report.measured_speed_mps - 1.0f) < 0.05f);
}

static void test_emergency_stop_and_recovery(void)
{
    bh_robotics_demo_t demo;
    bh_robotics_control_report_t report;
    uint64_t now = 0u;

    assert(bh_robotics_demo_init_closed_loop(&demo, 0) == BH_OK);
    assert(bh_robotics_demo_set_speed(&demo, 1.0f) == BH_OK);
    now = run_steps(&demo, now, 200u);

    assert(bh_robotics_demo_emergency_stop(&demo) == BH_OK);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_latched != 0u);
    assert(report.fault_reason == BH_ROBOTICS_FAULT_EMERGENCY_STOP);
    assert(report.state == BH_ROBOTICS_STATE_SIMULATED_SAFE_STATE);
    assert(report.outputs_enabled == 0u);
    assert(report.motor_output == 0.0f);
    assert(demo.platform.motors.motors[0].armed == 0u);
    assert(report.safe_state_entries > 0u);

    /* Latched: steps keep outputs off. */
    now = run_steps(&demo, now, 5u);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_latched != 0u);
    assert(report.outputs_enabled == 0u);
    assert(report.motor_output == 0.0f);

    /* Explicit recovery requires valid feedback and re-enables on the next step. */
    assert(bh_robotics_demo_recover(&demo) == BH_OK);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.fault_latched == 0u);
    assert(report.fault_reason == BH_ROBOTICS_FAULT_NONE);
    assert(report.outputs_enabled == 0u);

    now = run_steps(&demo, now, 1u);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.outputs_enabled == 1u);
    assert(report.fault_latched == 0u);
    assert(report.motor_output > 0.0f);
    assert(demo.platform.motors.motors[0].armed == 1u);

    now = run_steps(&demo, now, 400u);
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(fabs_local(report.measured_speed_mps - 1.0f) < 0.05f);
}

static void run_scripted_scenario(char *out, size_t out_size,
                                  bh_robotics_control_report_t *final_report)
{
    bh_robotics_demo_t demo;
    uint64_t now = 0u;
    uint32_t i;

    assert(bh_robotics_demo_init_closed_loop(&demo, 0) == BH_OK);
    assert(bh_robotics_demo_set_speed(&demo, 0.8f) == BH_OK);
    for (i = 0u; i < 150u; i++) {
        now += STEP_NS;
        assert(bh_robotics_demo_closed_loop_step(&demo, now) == BH_OK);
    }
    assert(bh_robotics_demo_inject_fault(&demo, BH_ROBOTICS_INJECT_FROZEN_FEEDBACK) == BH_OK);
    for (i = 0u; i < 30u; i++) {
        now += STEP_NS;
        assert(bh_robotics_demo_closed_loop_step(&demo, now) == BH_OK);
    }
    assert(bh_robotics_demo_clear_injection(&demo) == BH_OK);
    now += STEP_NS;
    assert(bh_robotics_demo_closed_loop_step(&demo, now) == BH_OK);
    assert(bh_robotics_demo_recover(&demo) == BH_OK);
    assert(bh_robotics_demo_set_speed(&demo, 1.2f) == BH_OK);
    for (i = 0u; i < 200u; i++) {
        now += STEP_NS;
        assert(bh_robotics_demo_closed_loop_step(&demo, now) == BH_OK);
    }
    assert(bh_robotics_demo_get_control_report(&demo, final_report) == BH_OK);
    assert(bh_robotics_demo_render_control_report(&demo, out, out_size) == BH_OK);
}

static void test_repeated_deterministic_scenarios(void)
{
    bh_robotics_control_report_t report_a;
    bh_robotics_control_report_t report_b;
    char text_a[1024];
    char text_b[1024];

    run_scripted_scenario(text_a, sizeof(text_a), &report_a);
    run_scripted_scenario(text_b, sizeof(text_b), &report_b);
    assert(strcmp(text_a, text_b) == 0);
    assert(memcmp(&report_a, &report_b, sizeof(report_a)) == 0);
    assert(report_a.fault_latched == 0u);
    assert(report_a.outputs_enabled == 1u);
    assert(report_a.measured_speed_mps == report_b.measured_speed_mps);
}

static void test_memory_and_execution_bounds(void)
{
    bh_robotics_demo_t demo;
    bh_robotics_control_report_t report;
    clock_t start;
    double elapsed_s;
    uint64_t now = 0u;
    const uint32_t steps = 10000u;
    uint32_t i;

    assert(sizeof(bh_robotics_demo_t) < 8192u);
    assert(sizeof(bh_robotics_control_report_t) < 256u);
    assert(sizeof(bh_virtual_encoder_t) < 64u);
    assert(sizeof(bh_virtual_encoder_bank_t) ==
           sizeof(bh_virtual_encoder_t) * BH_VIRTUAL_ENCODER_COUNT);
    printf("memory footprint: demo=%u encoder=%u report=%u\n",
           (unsigned)sizeof(bh_robotics_demo_t),
           (unsigned)sizeof(bh_virtual_encoder_t),
           (unsigned)sizeof(bh_robotics_control_report_t));

    assert(bh_robotics_demo_init_closed_loop(&demo, 0) == BH_OK);
    assert(bh_robotics_demo_set_speed(&demo, 1.0f) == BH_OK);
    start = clock();
    for (i = 0u; i < steps; i++) {
        now += STEP_NS;
        assert(bh_robotics_demo_closed_loop_step(&demo, now) == BH_OK);
    }
    elapsed_s = (double)(clock() - start) / (double)CLOCKS_PER_SEC;
    assert(bh_robotics_demo_get_control_report(&demo, &report) == BH_OK);
    assert(report.steps == (uint64_t)steps);
    assert(report.fault_latched == 0u);
    assert(report.outputs_enabled == 1u);
    assert(report.state == BH_ROBOTICS_STATE_NORMAL);
    assert(elapsed_s < 5.0);
    printf("execution bound: %u steps in %.3f s CPU\n", (unsigned)steps, elapsed_s);
}

int main(void)
{
    test_encoder_direction_and_wrapping();
    test_encoder_sample_validation_contract();
    test_closed_loop_init_uses_calculated_command();
    test_speed_convergence_and_report();
    test_output_saturation_and_anti_windup();
    test_missing_and_malformed_feedback();
    test_future_stale_and_timing_failures();
    test_actuator_command_failure();
    test_frozen_feedback_and_stall();
    test_sensor_drift();
    test_emergency_stop_and_recovery();
    test_repeated_deterministic_scenarios();
    test_memory_and_execution_bounds();
    return 0;
}
