#include "robotics_demo.h"

#include "../../drivers/sensor/replay/sensor_trace_replay.h"

#include <stdio.h>
#include <string.h>

static bh_status_t demo_step_impl(bh_robotics_demo_t *demo, uint64_t now_ns);
static bh_status_t closed_loop_recover(bh_robotics_demo_t *demo);
static void closed_loop_latch(bh_robotics_demo_t *demo, bh_robotics_fault_reason_t reason);

static bh_status_t open_stream(bh_sensormgr_t *manager,
                               bh_sensor_type_t type,
                               bh_sensor_stream_t *stream)
{
    bh_sensor_handle_t sensor;
    bh_status_t status = bh_sensormgr_open(manager, type, &sensor);
    if (status != BH_OK) {
        return status;
    }
    return bh_sensormgr_subscribe(manager, sensor, 100u, stream);
}

static uint64_t clock_now_demo(const bh_robotics_demo_t *demo)
{
    if (demo == 0) {
        return 0u;
    }
    if (demo->clock_fn != 0) {
        return demo->clock_fn(demo->clock_ctx);
    }
    if (demo->clock_ptr != 0) {
        return *demo->clock_ptr;
    }
    if (demo->has_now != 0u) {
        return demo->now_ns;
    }
    return 0u;
}

static int float_is_finite(float v)
{
    uint32_t u;
    memcpy(&u, &v, sizeof(u));
    return ((u & 0x7f800000u) != 0x7f800000u);
}

uint32_t bh_robotics_expected_value_count(bh_sensor_type_t type)
{
    switch (type) {
    case BH_SENSOR_IMU: return 3u;
    case BH_SENSOR_GPS: return 3u;
    case BH_SENSOR_TEMPERATURE: return 1u;
    case BH_SENSOR_BATTERY: return 2u;
    case BH_SENSOR_DISTANCE: return 1u;
    case BH_SENSOR_SPEED: return 1u;
    default: return 0u;
    }
}

uint64_t bh_robotics_default_freshness_ns(bh_sensor_type_t type)
{
    switch (type) {
    case BH_SENSOR_IMU: return 50000000ull;
    case BH_SENSOR_GPS: return 300000000ull;
    case BH_SENSOR_TEMPERATURE: return 2000000000ull;
    case BH_SENSOR_BATTERY: return 5000000000ull;
    case BH_SENSOR_DISTANCE: return 100000000ull;
    case BH_SENSOR_SPEED: return 100000000ull;
    default: return 1000000000ull;
    }
}

bh_status_t bh_robotics_validate_sample(bh_sensor_type_t type,
                                       const bh_sensor_sample_t *sample,
                                       uint64_t now_ns,
                                       uint64_t max_age_ns,
                                       bh_robotics_fault_reason_t *reason)
{
    uint32_t expected;
    uint32_t i;

    if (reason != 0) {
        *reason = BH_ROBOTICS_FAULT_NONE;
    }
    if (sample == 0) {
        if (reason != 0) *reason = BH_ROBOTICS_FAULT_UNKNOWN;
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!(sample->flags & BH_SENSOR_SAMPLE_VALID)) {
        if (reason != 0) *reason = BH_ROBOTICS_FAULT_INVALID_FLAGS;
        return BH_ERR_FAULT;
    }
    if (sample->flags & (BH_SENSOR_SAMPLE_STALE | BH_SENSOR_SAMPLE_FAULT)) {
        if (reason != 0) *reason = BH_ROBOTICS_FAULT_INVALID_FLAGS;
        return BH_ERR_FAULT;
    }
    expected = bh_robotics_expected_value_count(type);
    if (expected != 0u && sample->value_count != expected) {
        if (reason != 0) *reason = BH_ROBOTICS_FAULT_VALUE_COUNT;
        return BH_ERR_FAULT;
    }
    for (i = 0u; i < sample->value_count && i < BH_SENSOR_MAX_VALUES; i++) {
        if (!float_is_finite(sample->values[i])) {
            if (reason != 0) *reason = BH_ROBOTICS_FAULT_INVALID_FLOAT;
            return BH_ERR_FAULT;
        }
    }
    if (max_age_ns == 0u) {
        max_age_ns = bh_robotics_default_freshness_ns(type);
    }
    if (now_ns >= sample->timestamp_ns) {
        if ((now_ns - sample->timestamp_ns) > max_age_ns) {
            if (reason != 0) *reason = BH_ROBOTICS_FAULT_STALE_TIMESTAMP;
            return BH_ERR_FAULT;
        }
    }
    return BH_OK;
}

bh_status_t bh_robotics_check_sample(bh_sensor_type_t type,
                                    const bh_sensor_sample_t *sample,
                                    uint64_t now_ns,
                                    uint64_t max_age_ns,
                                    bh_robotics_fault_reason_t *reason)
{
    return bh_robotics_validate_sample(type, sample, now_ns, max_age_ns, reason);
}

int bh_robotics_sample_is_valid(bh_sensor_type_t type,
                                const bh_sensor_sample_t *sample)
{
    return bh_robotics_validate_sample(type, sample, 0u, 0u, 0) == BH_OK;
}

static const char *state_names[] = {
    "INITIALIZING", "READY", "NORMAL", "DEGRADED", "FAULTED", "SIMULATED_SAFE_STATE"
};

const char *bh_robotics_diagnostic_state_name(bh_robotics_diagnostic_state_t state)
{
    if (state >= 0 && state <= 5) {
        return state_names[state];
    }
    return "UNKNOWN";
}

const char *bh_robotics_state_name(bh_robotics_diagnostic_state_t state)
{
    return bh_robotics_diagnostic_state_name(state);
}

const char *bh_robotics_fault_reason_name(bh_robotics_fault_reason_t reason)
{
    switch (reason) {
    case BH_ROBOTICS_FAULT_NONE: return "NONE";
    case BH_ROBOTICS_FAULT_SENSOR_UNAVAILABLE: return "SENSOR_UNAVAILABLE";
    case BH_ROBOTICS_FAULT_INVALID_FLAGS: return "INVALID_FLAGS";
    case BH_ROBOTICS_FAULT_STALE_TIMESTAMP: return "STALE_TIMESTAMP";
    case BH_ROBOTICS_FAULT_VALUE_COUNT: return "VALUE_COUNT";
    case BH_ROBOTICS_FAULT_INVALID_FLOAT: return "INVALID_FLOAT";
    case BH_ROBOTICS_FAULT_RESTART: return "RESTART";
    case BH_ROBOTICS_FAULT_DISCONNECTED: return "DISCONNECTED";
    case BH_ROBOTICS_FAULT_MISSING_SENSOR: return "MISSING_SENSOR";
    case BH_ROBOTICS_FAULT_MULTIPLE: return "MULTIPLE";
    case BH_ROBOTICS_FAULT_FUTURE_TIMESTAMP: return "FUTURE_TIMESTAMP";
    case BH_ROBOTICS_FAULT_OUT_OF_RANGE: return "OUT_OF_RANGE";
    case BH_ROBOTICS_FAULT_FROZEN_FEEDBACK: return "FROZEN_FEEDBACK";
    case BH_ROBOTICS_FAULT_ACTUATOR_REJECTED: return "ACTUATOR_REJECTED";
    case BH_ROBOTICS_FAULT_MOTOR_STALL: return "MOTOR_STALL";
    case BH_ROBOTICS_FAULT_EMERGENCY_STOP: return "EMERGENCY_STOP";
    case BH_ROBOTICS_FAULT_SENSOR_DRIFT: return "SENSOR_DRIFT";
    case BH_ROBOTICS_FAULT_TIMING: return "TIMING";
    default: return "UNKNOWN";
    }
}

static void sync_counters(bh_robotics_demo_t *demo)
{
    if (demo == 0) return;
    demo->diagnostics = demo->counters;
    demo->fault_counters = demo->counters;
    demo->fault_count = demo->counters.faults_detected;
    demo->sensor_fault_count = demo->counters.faults_detected;
    demo->safe_state = demo->fault_latched ? 1u : 0u;
    demo->diagnostic_state = demo->state;
}

static void apply_safe_state(bh_robotics_demo_t *demo)
{
    if (demo == 0) return;
    bh_actuator_mgr_enter_safe_state(&demo->actuator_manager);
    demo->outputs_enabled = 0u;
    demo->safe_state = 1u;
    demo->counters.safe_state_entries++;
    sync_counters(demo);
}

static bh_status_t enable_outputs(bh_robotics_demo_t *demo)
{
    uint32_t index;
    if (demo == 0) return BH_ERR_INVALID_ARGUMENT;
    for (index = 0u; index < BH_VIRTUAL_MOTOR_COUNT; index++) {
        bh_actuator_command_t command;
        bh_status_t status;
        command = (bh_actuator_command_t){
            .abi_version = BH_ACTUATOR_ABI_VERSION,
            .flags = BH_ACTUATOR_COMMAND_ARM | BH_ACTUATOR_COMMAND_NORMALIZED,
            .request_id = ++demo->next_request_id,
            .value = 0.72f - ((float)index * 0.015f),
        };
        status = bh_actuator_mgr_write(&demo->actuator_manager, demo->motors[index], &command);
        if (status != BH_OK) {
            /* Never report outputs enabled when the actuator rejected a write. */
            apply_safe_state(demo);
            return status;
        }
    }
    demo->outputs_enabled = 1u;
    demo->safe_state = 0u;
    return BH_OK;
}

static bh_status_t demo_init_common(bh_robotics_demo_t *demo,
                                    bh_sensormgr_clock_fn clock_fn,
                                    void *clock_ctx,
                                    const uint64_t *clock_ptr,
                                    bh_sensor_trace_replay_t *trace)
{
    uint32_t index;
    bh_status_t status;

    if (demo == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    *demo = (bh_robotics_demo_t){0};
    demo->clock_fn = clock_fn;
    demo->clock_ctx = clock_ctx;
    demo->clock_ptr = clock_ptr;
    demo->clock_enabled = (clock_fn != 0 || clock_ptr != 0) ? 1u : 0u;
    demo->freshness_limit_ns = 250000000ull;
    demo->required_sensor_mask = (1u << BH_SENSOR_IMU) | (1u << BH_SENSOR_GPS);
    demo->diagnostic_state = BH_ROBOTICS_STATE_INITIALIZING;
    demo->state = BH_ROBOTICS_STATE_INITIALIZING;
    demo->fault_reason = BH_ROBOTICS_FAULT_NONE;
    demo->last_fault_reason = BH_ROBOTICS_FAULT_NONE;

    bh_qemu_robot_platform_init(&demo->platform);

    if (trace != 0) {
        demo->trace = *trace;
        demo->trace_replay = *trace;
        demo->has_trace = 1u;
        bh_virtual_sensors_bind_trace(&demo->platform.sensors, &demo->trace_replay);
    }

    if (demo->clock_enabled) {
        bh_sensormgr_init_with_clock(&demo->sensor_manager, &demo->platform.sensors,
                                     clock_fn, clock_ctx);
    } else if (clock_ptr != 0) {
        bh_sensormgr_init_with_clock_ptr(&demo->sensor_manager, &demo->platform.sensors,
                                        clock_ptr);
        demo->clock_enabled = 1u;
    } else {
        bh_sensormgr_init(&demo->sensor_manager, &demo->platform.sensors);
    }

    bh_actuator_mgr_init(&demo->actuator_manager, &demo->platform.motors);

    status = open_stream(&demo->sensor_manager, BH_SENSOR_IMU, &demo->imu_stream);
    if (status == BH_OK) {
        status = open_stream(&demo->sensor_manager, BH_SENSOR_GPS, &demo->gps_stream);
    }
    if (status == BH_OK) {
        status = open_stream(&demo->sensor_manager, BH_SENSOR_BATTERY, &demo->battery_stream);
    }
    if (status != BH_OK) {
        bh_actuator_mgr_enter_safe_state(&demo->actuator_manager);
        demo->state = BH_ROBOTICS_STATE_FAULTED;
        demo->fault_reason = BH_ROBOTICS_FAULT_MISSING_SENSOR;
        demo->last_fault_reason = demo->fault_reason;
        demo->counters.faults_detected++;
        demo->counters.sensor_unavailable++;
        demo->fault_latched = 1u;
        sync_counters(demo);
        return status;
    }

    for (index = 0u; index < BH_VIRTUAL_MOTOR_COUNT; index++) {
        status = bh_actuator_mgr_open(&demo->actuator_manager, BH_ACTUATOR_MOTOR, index,
                                      &demo->motors[index]);
        if (status != BH_OK) {
            bh_actuator_mgr_enter_safe_state(&demo->actuator_manager);
            demo->state = BH_ROBOTICS_STATE_FAULTED;
            demo->fault_reason = BH_ROBOTICS_FAULT_MISSING_SENSOR;
            demo->last_fault_reason = demo->fault_reason;
            demo->counters.faults_detected++;
            demo->fault_latched = 1u;
            sync_counters(demo);
            return status;
        }
    }

    if (demo->clock_enabled == 0u && demo->has_trace == 0u) {
        (void)demo_step_impl(demo, 0u);
    } else {
        demo->state = BH_ROBOTICS_STATE_READY;
        demo->diagnostic_state = demo->state;
        sync_counters(demo);
    }
    return BH_OK;
}

bh_status_t bh_robotics_demo_init(bh_robotics_demo_t *demo)
{
    return demo_init_common(demo, 0, 0, 0, 0);
}

bh_status_t bh_robotics_demo_init_with_clock(bh_robotics_demo_t *demo,
                                            bh_sensormgr_clock_fn clock_fn,
                                            void *clock_ctx)
{
    return demo_init_common(demo, clock_fn, clock_ctx, 0, 0);
}

bh_status_t bh_robotics_demo_init_with_clock_ptr(bh_robotics_demo_t *demo,
                                                const uint64_t *clock_ptr)
{
    return demo_init_common(demo, 0, 0, clock_ptr, 0);
}

bh_status_t bh_robotics_demo_init_with_trace(bh_robotics_demo_t *demo,
                                            bh_sensor_trace_replay_t *replay)
{
    return demo_init_common(demo, 0, 0, 0, replay);
}

bh_status_t bh_robotics_demo_init_with_trace_ptr(bh_robotics_demo_t *demo,
                                                bh_sensor_trace_replay_t *replay)
{
    return demo_init_common(demo, 0, 0, 0, replay);
}

bh_status_t bh_robotics_demo_init_with_trace_data(bh_robotics_demo_t *demo,
                                                 const void *data, size_t size)
{
    bh_sensor_trace_replay_t replay;
    bh_sensor_trace_replay_init(&replay, data, size);
    return demo_init_common(demo, 0, 0, 0, &replay);
}

bh_status_t bh_robotics_demo_init_with_trace_and_clock(bh_robotics_demo_t *demo,
                                                      const void *data, size_t size,
                                                      bh_sensormgr_clock_fn clock_fn,
                                                      void *clock_ctx)
{
    bh_sensor_trace_replay_t replay;
    bh_sensor_trace_replay_init_with_clock(&replay, data, size, clock_fn, clock_ctx);
    return demo_init_common(demo, clock_fn, clock_ctx, 0, &replay);
}

bh_status_t bh_robotics_demo_init_with_trace_and_clock_ptr(bh_robotics_demo_t *demo,
                                                          const void *data, size_t size,
                                                          const uint64_t *clock_ptr)
{
    bh_sensor_trace_replay_t replay;
    bh_sensor_trace_replay_init_with_clock_ptr(&replay, data, size, clock_ptr);
    return demo_init_common(demo, 0, 0, clock_ptr, &replay);
}

static bh_status_t read_stream_now(bh_robotics_demo_t *demo,
                                   bh_sensor_stream_t stream,
                                   uint64_t now_ns,
                                   bh_sensor_sample_t *sample)
{
    return bh_sensormgr_read_at(&demo->sensor_manager, stream, now_ns, sample);
}

static void validate_required(bh_robotics_demo_t *demo, uint64_t now_ns,
                             int *fault, int *not_ready, int *fault_count,
                             bh_robotics_fault_reason_t *first_reason)
{
    struct { bh_sensor_stream_t stream; bh_sensor_type_t type; } items[3];
    uint32_t n = 0u;
    uint32_t i;

    *fault = 0;
    *not_ready = 0;
    *fault_count = 0;
    *first_reason = BH_ROBOTICS_FAULT_NONE;

    if (demo->required_sensor_mask & (1u << BH_SENSOR_IMU)) {
        items[n].stream = demo->imu_stream; items[n].type = BH_SENSOR_IMU; n++;
    }
    if (demo->required_sensor_mask & (1u << BH_SENSOR_GPS)) {
        items[n].stream = demo->gps_stream; items[n].type = BH_SENSOR_GPS; n++;
    }
    if (demo->required_sensor_mask & (1u << BH_SENSOR_BATTERY)) {
        items[n].stream = demo->battery_stream; items[n].type = BH_SENSOR_BATTERY; n++;
    }

    for (i = 0u; i < n; i++) {
        bh_sensor_sample_t sample;
        bh_status_t st;
        bh_robotics_fault_reason_t r = BH_ROBOTICS_FAULT_NONE;

        st = read_stream_now(demo, items[i].stream, now_ns, &sample);
        if (st == BH_ERR_TRY_AGAIN) {
            *not_ready = 1;
            continue;
        }
        if (st != BH_OK) {
            *fault = 1;
            (*fault_count)++;
            r = BH_ROBOTICS_FAULT_SENSOR_UNAVAILABLE;
            if (*first_reason == BH_ROBOTICS_FAULT_NONE) *first_reason = r;
            demo->counters.sensor_unavailable++;
            /* restart/disconnect detection not possible */
            continue;
        }

        /* restart detection via timestamp regression */
        if (demo->has_last_timestamp[items[i].type] != 0u &&
            sample.timestamp_ns < demo->last_timestamp_ns[items[i].type]) {
            *fault = 1;
            (*fault_count)++;
            r = BH_ROBOTICS_FAULT_RESTART;
            if (*first_reason == BH_ROBOTICS_FAULT_NONE) *first_reason = r;
            demo->counters.restarts++;
            continue;
        }

        st = bh_robotics_validate_sample(items[i].type, &sample, now_ns, 0u, &r);
        if (st != BH_OK) {
            *fault = 1;
            (*fault_count)++;
            if (*first_reason == BH_ROBOTICS_FAULT_NONE) *first_reason = r;
            switch (r) {
            case BH_ROBOTICS_FAULT_INVALID_FLAGS: demo->counters.invalid_flags++; break;
            case BH_ROBOTICS_FAULT_STALE_TIMESTAMP: demo->counters.stale_timestamps++; break;
            case BH_ROBOTICS_FAULT_VALUE_COUNT: demo->counters.value_count_mismatches++; break;
            case BH_ROBOTICS_FAULT_INVALID_FLOAT: demo->counters.invalid_floats++; break;
            default: break;
            }
            continue;
        }

        demo->last_timestamp_ns[items[i].type] = sample.timestamp_ns;
        demo->has_last_timestamp[items[i].type] = 1u;
        demo->counters.validations++;
    }
}

static bh_status_t demo_step_impl(bh_robotics_demo_t *demo, uint64_t now_ns)
{
    int fault = 0;
    int not_ready = 0;
    int fault_count = 0;
    bh_robotics_fault_reason_t first_reason = BH_ROBOTICS_FAULT_NONE;

    if (demo == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    demo->now_ns = now_ns;
    demo->has_now = 1u;

    if (demo->fault_latched != 0u) {
        bh_actuator_mgr_enter_safe_state(&demo->actuator_manager);
        demo->outputs_enabled = 0u;
        demo->safe_state = 1u;
        demo->state = BH_ROBOTICS_STATE_FAULTED;
        demo->diagnostic_state = demo->state;
        sync_counters(demo);
        return BH_OK;
    }

    demo->counters.validations = demo->counters.validations; /* keep */

    validate_required(demo, now_ns, &fault, &not_ready, &fault_count, &first_reason);

    if (fault != 0) {
        demo->fault_reason = (fault_count > 1) ? BH_ROBOTICS_FAULT_MULTIPLE : first_reason;
        demo->last_fault_reason = demo->fault_reason;
        demo->counters.faults_detected++;
        if (fault_count > 1) {
            demo->counters.multiple_faults++;
        }
        apply_safe_state(demo);
        demo->fault_latched = 1u;
        demo->state = BH_ROBOTICS_STATE_FAULTED;
        demo->diagnostic_state = demo->state;
        sync_counters(demo);
        return BH_OK;
    }

    if (not_ready != 0) {
        demo->state = BH_ROBOTICS_STATE_READY;
        demo->outputs_enabled = demo->outputs_enabled; /* don't auto-enable */
        if (demo->outputs_enabled == 0u) {
            demo->safe_state = 0u;
        }
        demo->fault_reason = BH_ROBOTICS_FAULT_NONE;
        sync_counters(demo);
        return BH_OK;
    }

    /* all valid */
    if (demo->outputs_enabled == 0u) {
        if (enable_outputs(demo) != BH_OK) {
            demo->fault_reason = BH_ROBOTICS_FAULT_ACTUATOR_REJECTED;
            demo->last_fault_reason = demo->fault_reason;
            demo->counters.actuator_rejections++;
            demo->counters.faults_detected++;
            demo->fault_latched = 1u;
            demo->state = BH_ROBOTICS_STATE_FAULTED;
            demo->diagnostic_state = demo->state;
            sync_counters(demo);
            return BH_ERR_FAULT;
        }
    }
    demo->state = BH_ROBOTICS_STATE_NORMAL;
    demo->fault_reason = BH_ROBOTICS_FAULT_NONE;
    sync_counters(demo);
    return BH_OK;
}

bh_status_t bh_robotics_demo_step(bh_robotics_demo_t *demo, uint64_t now_ns)
{
    return demo_step_impl(demo, now_ns);
}

bh_status_t bh_robotics_demo_update(bh_robotics_demo_t *demo, uint64_t now_ns)
{
    return demo_step_impl(demo, now_ns);
}

bh_status_t bh_robotics_demo_acquire(bh_robotics_demo_t *demo, uint64_t now_ns)
{
    return demo_step_impl(demo, now_ns);
}

bh_status_t bh_robotics_demo_poll(bh_robotics_demo_t *demo, uint64_t now_ns)
{
    return demo_step_impl(demo, now_ns);
}

bh_status_t bh_robotics_demo_process(bh_robotics_demo_t *demo, uint64_t now_ns)
{
    return demo_step_impl(demo, now_ns);
}

bh_status_t bh_robotics_demo_advance(bh_robotics_demo_t *demo, uint64_t now_ns)
{
    return demo_step_impl(demo, now_ns);
}

bh_status_t bh_robotics_demo_pump(bh_robotics_demo_t *demo, uint64_t now_ns)
{
    return demo_step_impl(demo, now_ns);
}

bh_status_t bh_robotics_demo_tick(bh_robotics_demo_t *demo)
{
    uint64_t now = clock_now_demo(demo);
    return demo_step_impl(demo, now);
}

bh_status_t bh_robotics_demo_validate(bh_robotics_demo_t *demo)
{
    uint64_t now = clock_now_demo(demo);
    if (demo == 0) return BH_ERR_INVALID_ARGUMENT;
    if (demo->has_now != 0u && demo->clock_fn == 0 && demo->clock_ptr == 0) {
        now = demo->now_ns;
    }
    (void)demo_step_impl(demo, now);
    if (demo->state == BH_ROBOTICS_STATE_FAULTED) return BH_ERR_FAULT;
    if (demo->state == BH_ROBOTICS_STATE_READY) return BH_ERR_TRY_AGAIN;
    if (demo->state == BH_ROBOTICS_STATE_DEGRADED) return BH_ERR_FAULT;
    return BH_OK;
}

bh_status_t bh_robotics_demo_validate_sensors(bh_robotics_demo_t *demo)
{
    return bh_robotics_demo_validate(demo);
}

bh_status_t bh_robotics_demo_check_sensors(bh_robotics_demo_t *demo)
{
    return bh_robotics_demo_validate(demo);
}

bh_status_t bh_robotics_demo_check_sensor_readiness(bh_robotics_demo_t *demo)
{
    return bh_robotics_demo_validate(demo);
}

bh_status_t bh_robotics_demo_recover(bh_robotics_demo_t *demo)
{
    uint64_t now;
    int fault, not_ready, fc;
    bh_robotics_fault_reason_t fr;

    if (demo == 0) return BH_ERR_INVALID_ARGUMENT;
    if (demo->closed_loop_enabled != 0u) {
        return closed_loop_recover(demo);
    }
    demo->counters.recovery_attempts++;
    now = clock_now_demo(demo);
    if (demo->has_now != 0u && demo->clock_fn == 0 && demo->clock_ptr == 0) {
        now = demo->now_ns;
    }
    /* validate without latched short-circuit: temporarily clear latch */
    demo->fault_latched = 0u;
    validate_required(demo, now, &fault, &not_ready, &fc, &fr);
    if (fault || not_ready) {
        demo->fault_latched = 1u;
        demo->state = BH_ROBOTICS_STATE_FAULTED;
        demo->diagnostic_state = demo->state;
        sync_counters(demo);
        return BH_ERR_FAULT;
    }
    demo->fault_latched = 0u;
    demo->fault_reason = BH_ROBOTICS_FAULT_NONE;
    demo->last_fault_reason = BH_ROBOTICS_FAULT_NONE;
    if (demo->outputs_enabled == 0u) {
        if (enable_outputs(demo) != BH_OK) {
            demo->fault_latched = 1u;
            demo->state = BH_ROBOTICS_STATE_FAULTED;
            demo->diagnostic_state = demo->state;
            sync_counters(demo);
            return BH_ERR_FAULT;
        }
    }
    demo->state = BH_ROBOTICS_STATE_NORMAL;
    demo->diagnostic_state = demo->state;
    demo->counters.recoveries++;
    sync_counters(demo);
    return BH_OK;
}

bh_status_t bh_robotics_demo_reset(bh_robotics_demo_t *demo)
{
    /* Re-run init preserving clock/trace configuration. */
    bh_sensormgr_clock_fn cf = demo ? demo->clock_fn : 0;
    void *cc = demo ? demo->clock_ctx : 0;
    const uint64_t *cp = demo ? demo->clock_ptr : 0;
    bh_sensor_trace_replay_t tr;
    int has_trace = 0;
    if (demo == 0) return BH_ERR_INVALID_ARGUMENT;
    if (demo->closed_loop_enabled != 0u) {
        bh_robotics_control_config_t cfg = demo->control_config;
        return bh_robotics_demo_init_closed_loop(demo, &cfg);
    }
    if (demo->has_trace != 0u) {
        tr = demo->trace_replay;
        has_trace = 1;
    }
    demo->counters.resets++;
    if (has_trace) {
        if (cf != 0 || cp != 0) {
            if (cp != 0) {
                return bh_robotics_demo_init_with_trace_and_clock_ptr(demo, demo->trace_replay.data,
                                                                   demo->trace_replay.data_size, cp);
            }
            return bh_robotics_demo_init_with_trace_and_clock(demo, demo->trace_replay.data,
                                                            demo->trace_replay.data_size, cf, cc);
        }
        return bh_robotics_demo_init_with_trace(demo, &tr);
    }
    if (cp != 0) {
        return bh_robotics_demo_init_with_clock_ptr(demo, cp);
    }
    if (cf != 0) {
        return bh_robotics_demo_init_with_clock(demo, cf, cc);
    }
    return bh_robotics_demo_init(demo);
}

bh_status_t bh_robotics_demo_clear_fault(bh_robotics_demo_t *demo)
{
    return bh_robotics_demo_recover(demo);
}

bh_status_t bh_robotics_demo_clear_faults(bh_robotics_demo_t *demo)
{
    return bh_robotics_demo_recover(demo);
}

bh_status_t bh_robotics_demo_enter_safe_state(bh_robotics_demo_t *demo)
{
    if (demo == 0) return BH_ERR_INVALID_ARGUMENT;
    bh_actuator_mgr_enter_safe_state(&demo->actuator_manager);
    demo->outputs_enabled = 0u;
    demo->fault_latched = 1u;
    demo->state = BH_ROBOTICS_STATE_SIMULATED_SAFE_STATE;
    demo->diagnostic_state = demo->state;
    demo->safe_state = 1u;
    demo->counters.safe_state_entries++;
    sync_counters(demo);
    return BH_OK;
}

bh_status_t bh_robotics_demo_safe_state(bh_robotics_demo_t *demo)
{
    return bh_robotics_demo_enter_safe_state(demo);
}

bh_robotics_diagnostic_state_t bh_robotics_demo_get_state(const bh_robotics_demo_t *demo)
{
    return demo ? demo->state : BH_ROBOTICS_STATE_INITIALIZING;
}

bh_robotics_diagnostic_state_t bh_robotics_demo_get_diagnostic_state(const bh_robotics_demo_t *demo)
{
    return demo ? demo->diagnostic_state : BH_ROBOTICS_STATE_INITIALIZING;
}

bh_robotics_fault_reason_t bh_robotics_demo_get_fault_reason(const bh_robotics_demo_t *demo)
{
    return demo ? demo->fault_reason : BH_ROBOTICS_FAULT_UNKNOWN;
}

bh_status_t bh_robotics_demo_get_counters(const bh_robotics_demo_t *demo,
                                         bh_robotics_diagnostic_counters_t *out)
{
    if (demo == 0 || out == 0) return BH_ERR_INVALID_ARGUMENT;
    *out = demo->counters;
    return BH_OK;
}

bh_status_t bh_robotics_demo_get_diagnostics(const bh_robotics_demo_t *demo,
                                            bh_robotics_diagnostic_counters_t *out)
{
    return bh_robotics_demo_get_counters(demo, out);
}

bh_status_t bh_robotics_demo_render(bh_robotics_demo_t *demo, char *output, size_t output_size)
{
    bh_sensor_sample_t imu = {0};
    bh_sensor_sample_t gps = {0};
    bh_sensor_sample_t battery = {0};
    bh_status_t status;
    int written;
    uint64_t now;

    if (demo == 0 || output == 0 || output_size == 0u) {
        return BH_ERR_INVALID_ARGUMENT;
    }

    now = clock_now_demo(demo);
    if (demo->has_now != 0u && demo->clock_fn == 0 && demo->clock_ptr == 0) {
        now = demo->now_ns;
    }
    (void)demo_step_impl(demo, now);

    status = bh_sensormgr_read_at(&demo->sensor_manager, demo->imu_stream, now, &imu);
    if (status == BH_OK) {
        status = bh_sensormgr_read_at(&demo->sensor_manager, demo->gps_stream, now, &gps);
    }
    if (status == BH_OK) {
        status = bh_sensormgr_read_at(&demo->sensor_manager, demo->battery_stream, now, &battery);
    }
    if (status != BH_OK) {
        /* keep last zeros */
    }

    written = snprintf(output, output_size,
                       "+---- Bharat Robotics Demo ----+\n"
                       " Pitch      %5.1f deg\n Roll       %5.1f deg\n Yaw        %5.1f deg\n"
                       " Altitude   %5.0f m\n Battery    %5.0f %%\n"
                       " Motor 1    %5.0f %%\n Motor 2    %5.0f %%\n"
                       " Motor 3    %5.0f %%\n Motor 4    %5.0f %%\n"
                       " Safety state: %s\n+-------------------------------+\n",
                       imu.values[0], imu.values[1], imu.values[2], gps.values[2], battery.values[0],
                       demo->platform.motors.motors[0].output * 100.0f,
                       demo->platform.motors.motors[1].output * 100.0f,
                       demo->platform.motors.motors[2].output * 100.0f,
                       demo->platform.motors.motors[3].output * 100.0f,
                       bh_robotics_diagnostic_state_name(demo->state));
    if (written < 0 || (size_t)written >= output_size) {
        bh_actuator_mgr_enter_safe_state(&demo->actuator_manager);
        demo->state = BH_ROBOTICS_STATE_SIMULATED_SAFE_STATE;
        demo->diagnostic_state = demo->state;
        demo->fault_latched = 1u;
        sync_counters(demo);
        return BH_ERR_OVERFLOW;
    }
    return BH_OK;
}

/* ------------------------------------------------------------------------- */
/* Opt-in closed-loop simulation scenario                                    */
/* ------------------------------------------------------------------------- */

void bh_robotics_control_config_default(bh_robotics_control_config_t *config)
{
    if (config == 0) {
        return;
    }
    *config = (bh_robotics_control_config_t){
        .kp = 0.6f,
        .ki = 1.2f,
        .output_min = 0.0f,
        .output_max = 1.0f,
        .max_speed_mps = 2.0f,
        .motor_tau_s = 0.05f,
        .counts_per_meter = 100000.0f,
        .counts_per_rev = BH_VIRTUAL_ENCODER_DEFAULT_CPR,
        .measured_speed_max_mps = 3.0f,
        .max_dt_ns = 100000000ull,
        .feedback_timeout_ns = 100000000ull,
        .stall_steps = 20u,
        .stall_speed_threshold_mps = 0.05f,
        .stall_output_threshold = 0.2f,
        .frozen_steps = 5u
    };
}

static float control_abs(float value)
{
    return (value < 0.0f) ? -value : value;
}

bh_status_t bh_robotics_validate_encoder_sample(const bh_sensor_sample_t *sample,
                                               uint64_t now_ns,
                                               uint64_t max_age_ns,
                                               float max_abs_velocity_counts_per_sec,
                                               int32_t counts_per_rev,
                                               bh_robotics_fault_reason_t *reason)
{
    uint32_t i;

    if (reason != 0) {
        *reason = BH_ROBOTICS_FAULT_NONE;
    }
    if (sample == 0 || counts_per_rev <= 0) {
        if (reason != 0) *reason = BH_ROBOTICS_FAULT_UNKNOWN;
        return BH_ERR_INVALID_ARGUMENT;
    }
    if ((sample->flags & BH_SENSOR_SAMPLE_FAULT) != 0u) {
        if (reason != 0) *reason = BH_ROBOTICS_FAULT_DISCONNECTED;
        return BH_ERR_FAULT;
    }
    if ((sample->flags & BH_SENSOR_SAMPLE_VALID) == 0u ||
        (sample->flags & BH_SENSOR_SAMPLE_STALE) != 0u ||
        sample->type != (uint32_t)BH_SENSOR_SPEED) {
        if (reason != 0) *reason = BH_ROBOTICS_FAULT_INVALID_FLAGS;
        return BH_ERR_FAULT;
    }
    if (sample->value_count != BH_VIRTUAL_ENCODER_VALUE_COUNT) {
        if (reason != 0) *reason = BH_ROBOTICS_FAULT_VALUE_COUNT;
        return BH_ERR_FAULT;
    }
    for (i = 0u; i < BH_VIRTUAL_ENCODER_VALUE_COUNT; i++) {
        if (!float_is_finite(sample->values[i])) {
            if (reason != 0) *reason = BH_ROBOTICS_FAULT_INVALID_FLOAT;
            return BH_ERR_FAULT;
        }
    }
    if (sample->timestamp_ns > now_ns) {
        if (reason != 0) *reason = BH_ROBOTICS_FAULT_FUTURE_TIMESTAMP;
        return BH_ERR_FAULT;
    }
    if (max_age_ns == 0u) {
        max_age_ns = bh_robotics_default_freshness_ns(BH_SENSOR_SPEED);
    }
    if ((now_ns - sample->timestamp_ns) > max_age_ns) {
        if (reason != 0) *reason = BH_ROBOTICS_FAULT_STALE_TIMESTAMP;
        return BH_ERR_FAULT;
    }
    if (control_abs(sample->values[0]) > max_abs_velocity_counts_per_sec) {
        if (reason != 0) *reason = BH_ROBOTICS_FAULT_OUT_OF_RANGE;
        return BH_ERR_FAULT;
    }
    if (sample->values[1] < 0.0f || sample->values[1] >= (float)counts_per_rev) {
        if (reason != 0) *reason = BH_ROBOTICS_FAULT_OUT_OF_RANGE;
        return BH_ERR_FAULT;
    }
    if (!(sample->values[2] == -1.0f || sample->values[2] == 0.0f || sample->values[2] == 1.0f)) {
        if (reason != 0) *reason = BH_ROBOTICS_FAULT_OUT_OF_RANGE;
        return BH_ERR_FAULT;
    }
    return BH_OK;
}

static void closed_loop_latch(bh_robotics_demo_t *demo, bh_robotics_fault_reason_t reason)
{
    if (demo == 0 || demo->fault_latched != 0u) {
        return;
    }
    demo->fault_reason = reason;
    demo->last_fault_reason = reason;
    demo->counters.faults_detected++;
    switch (reason) {
    case BH_ROBOTICS_FAULT_DISCONNECTED: demo->counters.disconnections++; break;
    case BH_ROBOTICS_FAULT_INVALID_FLAGS: demo->counters.invalid_flags++; break;
    case BH_ROBOTICS_FAULT_STALE_TIMESTAMP: demo->counters.stale_timestamps++; break;
    case BH_ROBOTICS_FAULT_VALUE_COUNT: demo->counters.value_count_mismatches++; break;
    case BH_ROBOTICS_FAULT_INVALID_FLOAT: demo->counters.invalid_floats++; break;
    case BH_ROBOTICS_FAULT_FUTURE_TIMESTAMP: demo->counters.future_timestamps++; break;
    case BH_ROBOTICS_FAULT_OUT_OF_RANGE: demo->counters.out_of_range++; break;
    case BH_ROBOTICS_FAULT_SENSOR_DRIFT: demo->counters.out_of_range++; break;
    case BH_ROBOTICS_FAULT_FROZEN_FEEDBACK: demo->counters.frozen_feedback++; break;
    case BH_ROBOTICS_FAULT_ACTUATOR_REJECTED: demo->counters.actuator_rejections++; break;
    case BH_ROBOTICS_FAULT_MOTOR_STALL: demo->counters.motor_stalls++; break;
    case BH_ROBOTICS_FAULT_EMERGENCY_STOP: demo->counters.emergency_stops++; break;
    case BH_ROBOTICS_FAULT_TIMING: break;
    default: break;
    }
    apply_safe_state(demo);
    demo->fault_latched = 1u;
    demo->plant_drive = 0.0f;
    demo->output_saturated = 0u;
    demo->state = BH_ROBOTICS_STATE_FAULTED;
    demo->diagnostic_state = demo->state;
    sync_counters(demo);
}

bh_status_t bh_robotics_demo_init_closed_loop(bh_robotics_demo_t *demo,
                                             const bh_robotics_control_config_t *config)
{
    bh_robotics_control_config_t cfg;
    uint32_t index;
    bh_status_t status;

    if (demo == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (config != 0) {
        cfg = *config;
    } else {
        bh_robotics_control_config_default(&cfg);
    }
    if (!float_is_finite(cfg.kp) || !float_is_finite(cfg.ki) ||
        !float_is_finite(cfg.output_min) || !float_is_finite(cfg.output_max) ||
        cfg.output_min >= cfg.output_max || cfg.kp < 0.0f || cfg.ki < 0.0f ||
        !float_is_finite(cfg.max_speed_mps) || cfg.max_speed_mps <= 0.0f ||
        !float_is_finite(cfg.motor_tau_s) || cfg.motor_tau_s <= 0.0f ||
        !float_is_finite(cfg.counts_per_meter) || cfg.counts_per_meter <= 0.0f ||
        !float_is_finite(cfg.measured_speed_max_mps) || cfg.measured_speed_max_mps <= 0.0f ||
        cfg.counts_per_rev == 0u || cfg.max_dt_ns == 0u || cfg.feedback_timeout_ns == 0u) {
        return BH_ERR_INVALID_ARGUMENT;
    }

    *demo = (bh_robotics_demo_t){0};
    demo->closed_loop_enabled = 1u;
    demo->control_config = cfg;
    demo->freshness_limit_ns = cfg.feedback_timeout_ns;
    demo->required_sensor_mask = 0u;
    demo->diagnostic_state = BH_ROBOTICS_STATE_INITIALIZING;
    demo->state = BH_ROBOTICS_STATE_INITIALIZING;
    demo->fault_reason = BH_ROBOTICS_FAULT_NONE;
    demo->last_fault_reason = BH_ROBOTICS_FAULT_NONE;

    bh_qemu_robot_platform_init(&demo->platform);
    bh_virtual_encoders_init(&demo->platform.encoders, cfg.counts_per_rev);
    bh_virtual_sensors_bind_encoder(&demo->platform.sensors, &demo->platform.encoders, 0u);

    /* The sensor manager uses the caller timestamp stored in demo->now_ns. */
    demo->clock_ptr = &demo->now_ns;
    demo->clock_enabled = 1u;
    bh_sensormgr_init_with_clock_ptr(&demo->sensor_manager, &demo->platform.sensors,
                                     &demo->now_ns);
    bh_actuator_mgr_init(&demo->actuator_manager, &demo->platform.motors);

    status = open_stream(&demo->sensor_manager, BH_SENSOR_IMU, &demo->imu_stream);
    if (status == BH_OK) {
        status = open_stream(&demo->sensor_manager, BH_SENSOR_GPS, &demo->gps_stream);
    }
    if (status == BH_OK) {
        status = open_stream(&demo->sensor_manager, BH_SENSOR_BATTERY, &demo->battery_stream);
    }
    if (status == BH_OK) {
        status = open_stream(&demo->sensor_manager, BH_SENSOR_SPEED, &demo->speed_stream);
    }
    if (status != BH_OK) {
        apply_safe_state(demo);
        demo->fault_reason = BH_ROBOTICS_FAULT_MISSING_SENSOR;
        demo->last_fault_reason = demo->fault_reason;
        demo->counters.faults_detected++;
        demo->counters.sensor_unavailable++;
        demo->fault_latched = 1u;
        demo->state = BH_ROBOTICS_STATE_FAULTED;
        sync_counters(demo);
        return status;
    }

    for (index = 0u; index < BH_VIRTUAL_MOTOR_COUNT; index++) {
        status = bh_actuator_mgr_open(&demo->actuator_manager, BH_ACTUATOR_MOTOR, index,
                                      &demo->motors[index]);
        if (status != BH_OK) {
            apply_safe_state(demo);
            demo->fault_reason = BH_ROBOTICS_FAULT_MISSING_SENSOR;
            demo->last_fault_reason = demo->fault_reason;
            demo->counters.faults_detected++;
            demo->fault_latched = 1u;
            demo->state = BH_ROBOTICS_STATE_FAULTED;
            sync_counters(demo);
            return status;
        }
    }

    /* No fixed motor command is written here. Closed-loop steps calculate it. */
    demo->outputs_enabled = 0u;
    demo->state = BH_ROBOTICS_STATE_READY;
    demo->diagnostic_state = demo->state;
    sync_counters(demo);
    return BH_OK;
}

bh_status_t bh_robotics_demo_set_speed(bh_robotics_demo_t *demo, float requested_speed_mps)
{
    if (demo == 0 || demo->closed_loop_enabled == 0u ||
        !float_is_finite(requested_speed_mps) || requested_speed_mps < 0.0f) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    demo->requested_speed_mps = requested_speed_mps;
    return BH_OK;
}

bh_status_t bh_robotics_demo_emergency_stop(bh_robotics_demo_t *demo)
{
    if (demo == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (demo->closed_loop_enabled != 0u) {
        if (demo->fault_latched == 0u) {
            closed_loop_latch(demo, BH_ROBOTICS_FAULT_EMERGENCY_STOP);
        } else {
            demo->counters.emergency_stops++;
            apply_safe_state(demo);
            demo->fault_reason = BH_ROBOTICS_FAULT_EMERGENCY_STOP;
            demo->last_fault_reason = demo->fault_reason;
            demo->fault_latched = 1u;
            demo->plant_drive = 0.0f;
        }
        demo->outputs_enabled = 0u;
        demo->state = BH_ROBOTICS_STATE_SIMULATED_SAFE_STATE;
        demo->diagnostic_state = demo->state;
        sync_counters(demo);
        return BH_OK;
    }
    {
        bh_status_t status = bh_robotics_demo_enter_safe_state(demo);
        if (status == BH_OK) {
            demo->fault_reason = BH_ROBOTICS_FAULT_EMERGENCY_STOP;
            demo->last_fault_reason = demo->fault_reason;
            demo->counters.emergency_stops++;
            sync_counters(demo);
        }
        return status;
    }
}

bh_status_t bh_robotics_demo_inject_fault(bh_robotics_demo_t *demo,
                                         bh_robotics_injection_t injection)
{
    bh_virtual_encoder_t *encoder;

    if (demo == 0 || demo->closed_loop_enabled == 0u ||
        injection <= BH_ROBOTICS_INJECT_NONE ||
        injection > BH_ROBOTICS_INJECT_MALFORMED) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (demo->active_injection != BH_ROBOTICS_INJECT_NONE) {
        return BH_ERR_BAD_STATE;
    }
    encoder = &demo->platform.encoders.encoders[0];
    switch (injection) {
    case BH_ROBOTICS_INJECT_ENCODER_DISCONNECT:
        bh_virtual_encoder_set_connected(encoder, 0u);
        break;
    case BH_ROBOTICS_INJECT_SENSOR_DRIFT:
        demo->drift_bias_counts_per_sec = 0.0f;
        bh_virtual_encoder_set_drift(encoder, 0.0f);
        break;
    case BH_ROBOTICS_INJECT_ACTUATOR_REJECT:
        demo->grant_before_injection = demo->actuator_manager.grants[0];
        demo->actuator_manager.grants[0] = 0u;
        break;
    case BH_ROBOTICS_INJECT_MALFORMED:
        bh_virtual_encoder_set_malformed(encoder, 1u);
        break;
    case BH_ROBOTICS_INJECT_FROZEN_FEEDBACK:
    case BH_ROBOTICS_INJECT_MOTOR_STALL:
    case BH_ROBOTICS_INJECT_TIMING_FUTURE:
    case BH_ROBOTICS_INJECT_TIMING_STALE:
    case BH_ROBOTICS_INJECT_TIMING_MAX_DT:
        break;
    default:
        return BH_ERR_INVALID_ARGUMENT;
    }
    demo->active_injection = injection;
    return BH_OK;
}

bh_status_t bh_robotics_demo_clear_injection(bh_robotics_demo_t *demo)
{
    bh_virtual_encoder_t *encoder;

    if (demo == 0 || demo->closed_loop_enabled == 0u) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    encoder = &demo->platform.encoders.encoders[0];
    switch (demo->active_injection) {
    case BH_ROBOTICS_INJECT_ENCODER_DISCONNECT:
        bh_virtual_encoder_set_connected(encoder, 1u);
        break;
    case BH_ROBOTICS_INJECT_SENSOR_DRIFT:
        demo->drift_bias_counts_per_sec = 0.0f;
        bh_virtual_encoder_set_drift(encoder, 0.0f);
        break;
    case BH_ROBOTICS_INJECT_ACTUATOR_REJECT:
        demo->actuator_manager.grants[0] = demo->grant_before_injection;
        break;
    case BH_ROBOTICS_INJECT_MALFORMED:
        bh_virtual_encoder_set_malformed(encoder, 0u);
        break;
    default:
        break;
    }
    demo->active_injection = BH_ROBOTICS_INJECT_NONE;
    return BH_OK;
}

static bh_status_t closed_loop_recover(bh_robotics_demo_t *demo)
{
    bh_sensor_sample_t sample;
    bh_robotics_fault_reason_t reason = BH_ROBOTICS_FAULT_NONE;
    bh_status_t status;
    uint64_t now = demo->now_ns;
    const bh_robotics_control_config_t *cfg = &demo->control_config;

    demo->counters.recovery_attempts++;
    if (demo->active_injection != BH_ROBOTICS_INJECT_NONE) {
        sync_counters(demo);
        return BH_ERR_FAULT;
    }
    status = bh_sensormgr_read_at(&demo->sensor_manager, demo->speed_stream, now, &sample);
    if (status != BH_OK) {
        sync_counters(demo);
        return BH_ERR_FAULT;
    }
    if (bh_robotics_validate_encoder_sample(&sample, now, cfg->feedback_timeout_ns,
                                            cfg->measured_speed_max_mps * cfg->counts_per_meter,
                                            (int32_t)cfg->counts_per_rev, &reason) != BH_OK ||
        sample.timestamp_ns != now) {
        if (reason != BH_ROBOTICS_FAULT_NONE) {
            demo->last_fault_reason = reason;
        }
        sync_counters(demo);
        return BH_ERR_FAULT;
    }

    demo->fault_latched = 0u;
    demo->fault_reason = BH_ROBOTICS_FAULT_NONE;
    demo->last_fault_reason = BH_ROBOTICS_FAULT_NONE;
    demo->outputs_enabled = 0u;
    demo->safe_state = 0u;
    demo->motor_integral = 0.0f;
    demo->stall_counter = 0u;
    demo->frozen_counter = 0u;
    demo->plant_drive = 0.0f;
    demo->output_saturated = 0u;
    demo->state = BH_ROBOTICS_STATE_NORMAL;
    demo->diagnostic_state = demo->state;
    demo->counters.recoveries++;
    sync_counters(demo);
    return BH_OK;
}

bh_status_t bh_robotics_demo_closed_loop_step(bh_robotics_demo_t *demo, uint64_t now_ns)
{
    const bh_robotics_control_config_t *cfg;
    bh_virtual_encoder_t *encoder;
    bh_sensor_sample_t sample;
    bh_robotics_fault_reason_t reason = BH_ROBOTICS_FAULT_NONE;
    bh_status_t status;
    uint64_t dt_ns = 0u;
    float dt_s;
    float measured;
    int32_t position_counts;
    int8_t direction;

    if (demo == 0 || demo->closed_loop_enabled == 0u) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    cfg = &demo->control_config;
    encoder = &demo->platform.encoders.encoders[0];
    demo->now_ns = now_ns;

    /* Timing contract: caller time must be monotonic and within the step bound. */
    if (demo->has_control_now != 0u) {
        if (now_ns < demo->last_control_now_ns) {
            if (demo->fault_latched == 0u) {
                closed_loop_latch(demo, BH_ROBOTICS_FAULT_TIMING);
            }
            sync_counters(demo);
            return BH_OK;
        }
        dt_ns = now_ns - demo->last_control_now_ns;
        if (dt_ns > cfg->max_dt_ns ||
            demo->active_injection == BH_ROBOTICS_INJECT_TIMING_MAX_DT) {
            if (demo->fault_latched == 0u) {
                closed_loop_latch(demo, BH_ROBOTICS_FAULT_TIMING);
            }
            demo->last_control_now_ns = now_ns;
            sync_counters(demo);
            return BH_OK;
        }
    } else {
        demo->has_control_now = 1u;
        dt_ns = 0u;
    }
    demo->last_control_now_ns = now_ns;
    dt_s = (float)dt_ns / 1000000000.0f;

    /* Deterministic first-order motor plant and encoder update. */
    {
        int64_t delta_counts = 0;
        if (dt_s > 0.0f) {
            float target = (demo->fault_latched != 0u) ? 0.0f :
                           (demo->plant_drive * cfg->max_speed_mps);
            float alpha;
            float delta_f;

            if (demo->active_injection == BH_ROBOTICS_INJECT_MOTOR_STALL) {
                target = 0.0f;
            }
            alpha = dt_s / (cfg->motor_tau_s + dt_s);
            demo->plant_speed_mps += (target - demo->plant_speed_mps) * alpha;
            if (demo->plant_speed_mps < 0.0f) {
                demo->plant_speed_mps = 0.0f;
            }
            if (demo->plant_speed_mps > cfg->max_speed_mps) {
                demo->plant_speed_mps = cfg->max_speed_mps;
            }
            if (demo->active_injection == BH_ROBOTICS_INJECT_SENSOR_DRIFT) {
                demo->drift_bias_counts_per_sec +=
                    cfg->max_speed_mps * cfg->counts_per_meter * 10.0f * dt_s;
                bh_virtual_encoder_set_drift(encoder, demo->drift_bias_counts_per_sec);
            }
            delta_f = demo->plant_speed_mps * cfg->counts_per_meter * dt_s;
            delta_counts = (delta_f >= 0.0f) ? (int64_t)(delta_f + 0.5f)
                                             : (int64_t)(delta_f - 0.5f);
        }
        if (demo->active_injection == BH_ROBOTICS_INJECT_FROZEN_FEEDBACK) {
            bh_virtual_encoder_hold(encoder, now_ns);
        } else {
            bh_virtual_encoder_update(encoder, delta_counts, now_ns);
        }
    }

    status = bh_sensormgr_acquire(&demo->sensor_manager, now_ns);
    if (status == BH_OK) {
        status = bh_sensormgr_read(&demo->sensor_manager, demo->speed_stream, &sample);
    }
    if (status != BH_OK) {
        if (demo->fault_latched == 0u) {
            closed_loop_latch(demo, BH_ROBOTICS_FAULT_SENSOR_UNAVAILABLE);
        }
        sync_counters(demo);
        return BH_OK;
    }

    if (demo->active_injection == BH_ROBOTICS_INJECT_TIMING_FUTURE) {
        sample.timestamp_ns = now_ns + 1000000000ull;
    } else if (demo->active_injection == BH_ROBOTICS_INJECT_TIMING_STALE) {
        sample.timestamp_ns = (now_ns > 1000000000ull) ? (now_ns - 1000000000ull) : 0u;
    }

    status = bh_robotics_validate_encoder_sample(&sample, now_ns, cfg->feedback_timeout_ns,
                                                 cfg->measured_speed_max_mps * cfg->counts_per_meter,
                                                 (int32_t)cfg->counts_per_rev, &reason);
    if (reason == BH_ROBOTICS_FAULT_OUT_OF_RANGE &&
        demo->active_injection == BH_ROBOTICS_INJECT_SENSOR_DRIFT) {
        reason = BH_ROBOTICS_FAULT_SENSOR_DRIFT;
    }
    if (status != BH_OK) {
        demo->rejected_samples++;
        demo->counters.rejected_samples++;
        if (demo->fault_latched == 0u) {
            closed_loop_latch(demo, reason);
        }
        sync_counters(demo);
        return BH_OK;
    }

    measured = sample.values[0] / cfg->counts_per_meter;
    position_counts = (int32_t)sample.values[1];
    direction = (int8_t)sample.values[2];
    demo->measured_speed_mps = measured;
    demo->encoder_position_counts = position_counts;
    demo->encoder_direction = direction;
    demo->valid_feedback++;
    demo->counters.valid_feedback++;

    if (demo->fault_latched != 0u) {
        demo->outputs_enabled = 0u;
        sync_counters(demo);
        return BH_OK;
    }

    /* Frozen feedback detection applies only to a new sample value. */
    if (demo->has_last_encoder_timestamp == 0u ||
        sample.timestamp_ns != demo->last_encoder_timestamp) {
        if (cfg->frozen_steps > 0u && demo->plant_drive > 0.05f &&
            demo->has_last_encoder_position != 0u &&
            position_counts == demo->last_encoder_position) {
            demo->frozen_counter++;
        } else {
            demo->frozen_counter = 0u;
        }
        demo->last_encoder_position = position_counts;
        demo->has_last_encoder_position = 1u;
        demo->last_encoder_timestamp = sample.timestamp_ns;
        demo->has_last_encoder_timestamp = 1u;
    }

    if (demo->plant_drive > cfg->stall_output_threshold &&
        control_abs(measured) < cfg->stall_speed_threshold_mps) {
        demo->stall_counter++;
    } else {
        demo->stall_counter = 0u;
    }

    if (demo->frozen_counter >= cfg->frozen_steps) {
        closed_loop_latch(demo, BH_ROBOTICS_FAULT_FROZEN_FEEDBACK);
        return BH_OK;
    }
    if (demo->stall_counter >= cfg->stall_steps) {
        closed_loop_latch(demo, BH_ROBOTICS_FAULT_MOTOR_STALL);
        return BH_OK;
    }

    /* Bounded PI controller with output limits and conditional anti-windup. */
    {
        float error = demo->requested_speed_mps - measured;
        float candidate_integral = demo->motor_integral + error * dt_s;
        float out = cfg->kp * error + cfg->ki * candidate_integral;
        uint8_t saturated = 0u;
        bh_actuator_command_t command;

        if (out > cfg->output_max) {
            out = cfg->output_max;
            saturated = 1u;
            if (error > 0.0f) {
                demo->anti_windup_count++;
                demo->counters.anti_windup_events++;
            } else {
                demo->motor_integral = candidate_integral;
            }
        } else if (out < cfg->output_min) {
            out = cfg->output_min;
            saturated = 1u;
            if (error < 0.0f) {
                demo->anti_windup_count++;
                demo->counters.anti_windup_events++;
            } else {
                demo->motor_integral = candidate_integral;
            }
        } else {
            demo->motor_integral = candidate_integral;
        }
        if (cfg->ki > 0.0f) {
            float integral_limit = (cfg->output_max - cfg->output_min) / cfg->ki;
            if (demo->motor_integral > integral_limit) {
                demo->motor_integral = integral_limit;
            }
            if (demo->motor_integral < -integral_limit) {
                demo->motor_integral = -integral_limit;
            }
        }
        demo->controller_output = out;
        demo->tracking_error_mps = error;
        demo->output_saturated = saturated;
        if (saturated != 0u) {
            demo->saturation_count++;
            demo->counters.saturation_events++;
        }

        command = (bh_actuator_command_t){
            .abi_version = BH_ACTUATOR_ABI_VERSION,
            .flags = BH_ACTUATOR_COMMAND_ARM | BH_ACTUATOR_COMMAND_NORMALIZED,
            .request_id = ++demo->next_request_id,
            .value = out
        };
        status = bh_actuator_mgr_write(&demo->actuator_manager, demo->motors[0], &command);
        if (status != BH_OK) {
            closed_loop_latch(demo, BH_ROBOTICS_FAULT_ACTUATOR_REJECTED);
            return BH_OK;
        }
        demo->plant_drive = demo->platform.motors.motors[0].output;
        demo->outputs_enabled = 1u;
        demo->safe_state = 0u;
        demo->state = BH_ROBOTICS_STATE_NORMAL;
        demo->fault_reason = BH_ROBOTICS_FAULT_NONE;
    }

    demo->control_steps++;
    demo->counters.control_steps++;
    sync_counters(demo);
    return BH_OK;
}

bh_status_t bh_robotics_demo_get_control_report(const bh_robotics_demo_t *demo,
                                               bh_robotics_control_report_t *out)
{
    if (demo == 0 || out == 0) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    *out = (bh_robotics_control_report_t){
        .time_ns = demo->now_ns,
        .steps = demo->control_steps,
        .requested_speed_mps = demo->requested_speed_mps,
        .measured_speed_mps = demo->measured_speed_mps,
        .controller_output = demo->controller_output,
        .tracking_error_mps = demo->tracking_error_mps,
        .motor_output = demo->platform.motors.motors[0].output,
        .simulated_speed_mps = demo->plant_speed_mps,
        .state = demo->state,
        .fault_reason = demo->fault_reason,
        .fault_latched = demo->fault_latched,
        .outputs_enabled = demo->outputs_enabled,
        .output_saturated = demo->output_saturated,
        .encoder_direction = demo->encoder_direction,
        .encoder_position_counts = demo->encoder_position_counts,
        .saturation_count = demo->saturation_count,
        .anti_windup_count = demo->anti_windup_count,
        .rejected_samples = demo->rejected_samples,
        .valid_feedback = demo->valid_feedback,
        .safe_state_entries = demo->counters.safe_state_entries
    };
    return BH_OK;
}

bh_status_t bh_robotics_demo_render_control_report(const bh_robotics_demo_t *demo,
                                                  char *output, size_t output_size)
{
    bh_robotics_control_report_t report;
    int written;

    if (demo == 0 || output == 0 || output_size == 0u) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (bh_robotics_demo_get_control_report(demo, &report) != BH_OK) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    written = snprintf(output, output_size,
                       "Bharat Robotics Closed-Loop Simulation Report\n"
                       " requested_speed_mps=%.3f\n"
                       " measured_speed_mps=%.3f\n"
                       " controller_output=%.3f\n"
                       " tracking_error_mps=%.3f\n"
                       " motor_output=%.3f\n"
                       " simulated_speed_mps=%.3f\n"
                       " fault_state=%s\n"
                       " fault_latched=%u\n"
                       " outputs_enabled=%u\n"
                       " output_saturated=%u\n"
                       " encoder_position_counts=%d\n"
                       " encoder_direction=%d\n"
                       " saturation_count=%u\n"
                       " anti_windup_count=%u\n"
                       " rejected_samples=%u\n"
                       " valid_feedback=%u\n"
                       " safe_state_entries=%u\n"
                       " time_ns=%llu\n"
                       " steps=%llu\n",
                       report.requested_speed_mps,
                       report.measured_speed_mps,
                       report.controller_output,
                       report.tracking_error_mps,
                       report.motor_output,
                       report.simulated_speed_mps,
                       bh_robotics_fault_reason_name(report.fault_reason),
                       (unsigned)report.fault_latched,
                       (unsigned)report.outputs_enabled,
                       (unsigned)report.output_saturated,
                       (int)report.encoder_position_counts,
                       (int)report.encoder_direction,
                       (unsigned)report.saturation_count,
                       (unsigned)report.anti_windup_count,
                       (unsigned)report.rejected_samples,
                       (unsigned)report.valid_feedback,
                       (unsigned)report.safe_state_entries,
                       (unsigned long long)report.time_ns,
                       (unsigned long long)report.steps);
    if (written < 0 || (size_t)written >= output_size) {
        return BH_ERR_OVERFLOW;
    }
    return BH_OK;
}
