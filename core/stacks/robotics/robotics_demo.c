#include "robotics_demo.h"

#include "../../drivers/sensor/replay/sensor_trace_replay.h"

#include <stdio.h>
#include <string.h>

static bh_status_t demo_step_impl(bh_robotics_demo_t *demo, uint64_t now_ns);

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

static void enable_outputs(bh_robotics_demo_t *demo)
{
    uint32_t index;
    if (demo == 0) return;
    for (index = 0u; index < BH_VIRTUAL_MOTOR_COUNT; index++) {
        bh_actuator_command_t command;
        command = (bh_actuator_command_t){
            .abi_version = BH_ACTUATOR_ABI_VERSION,
            .flags = BH_ACTUATOR_COMMAND_ARM | BH_ACTUATOR_COMMAND_NORMALIZED,
            .request_id = ++demo->next_request_id,
            .value = 0.72f - ((float)index * 0.015f),
        };
        (void)bh_actuator_mgr_write(&demo->actuator_manager, demo->motors[index], &command);
    }
    demo->outputs_enabled = 1u;
    demo->safe_state = 0u;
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
        enable_outputs(demo);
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
        enable_outputs(demo);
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
