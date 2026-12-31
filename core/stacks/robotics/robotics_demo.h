#ifndef BHARAT_STACKS_ROBOTICS_DEMO_H
#define BHARAT_STACKS_ROBOTICS_DEMO_H

#include <stddef.h>
#include <stdint.h>

#include "../../platform/qemu/robot/robot_platform.h"
#include "../../services/device/actuator_mgr/actuator_mgr.h"
#include "../../services/device/sensormgr/sensormgr.h"
#include "../../drivers/sensor/replay/sensor_trace_replay.h"

typedef enum bh_robotics_diagnostic_state {
    BH_ROBOTICS_STATE_INITIALIZING = 0,
    BH_ROBOTICS_STATE_READY = 1,
    BH_ROBOTICS_STATE_NORMAL = 2,
    BH_ROBOTICS_STATE_DEGRADED = 3,
    BH_ROBOTICS_STATE_FAULTED = 4,
    BH_ROBOTICS_STATE_SIMULATED_SAFE_STATE = 5
} bh_robotics_diagnostic_state_t;

typedef bh_robotics_diagnostic_state_t bh_robotics_state_t;
typedef bh_robotics_diagnostic_state_t bh_robotics_diag_state_t;
typedef bh_robotics_diagnostic_state_t bh_robotics_health_state_t;

typedef enum bh_robotics_fault_reason {
    BH_ROBOTICS_FAULT_NONE = 0,
    BH_ROBOTICS_FAULT_SENSOR_UNAVAILABLE = 1,
    BH_ROBOTICS_FAULT_INVALID_FLAGS = 2,
    BH_ROBOTICS_FAULT_STALE_TIMESTAMP = 3,
    BH_ROBOTICS_FAULT_VALUE_COUNT = 4,
    BH_ROBOTICS_FAULT_INVALID_FLOAT = 5,
    BH_ROBOTICS_FAULT_RESTART = 6,
    BH_ROBOTICS_FAULT_DISCONNECTED = 7,
    BH_ROBOTICS_FAULT_MISSING_SENSOR = 8,
    BH_ROBOTICS_FAULT_MULTIPLE = 9,
    BH_ROBOTICS_FAULT_UNKNOWN = 10
} bh_robotics_fault_reason_t;

typedef struct bh_robotics_diagnostic_counters {
    uint32_t validations;
    uint32_t faults_detected;
    uint32_t sensor_unavailable;
    uint32_t invalid_flags;
    uint32_t stale_timestamps;
    uint32_t value_count_mismatches;
    uint32_t invalid_floats;
    uint32_t restarts;
    uint32_t disconnections;
    uint32_t multiple_faults;
    uint32_t recovery_attempts;
    uint32_t recoveries;
    uint32_t resets;
    uint32_t safe_state_entries;
    uint32_t early_reads;
} bh_robotics_diagnostic_counters_t;

typedef bh_robotics_diagnostic_counters_t bh_robotics_counters_t;
typedef bh_robotics_diagnostic_counters_t bh_robotics_diagnostics_t;
typedef bh_robotics_diagnostic_counters_t bh_robotics_fault_counters_t;

typedef struct bh_robotics_demo {
    bh_qemu_robot_platform_t platform;
    bh_sensormgr_t sensor_manager;
    bh_actuator_mgr_t actuator_manager;
    bh_sensor_stream_t imu_stream;
    bh_sensor_stream_t gps_stream;
    bh_sensor_stream_t battery_stream;
    bh_actuator_handle_t motors[BH_VIRTUAL_MOTOR_COUNT];
    uint64_t next_request_id;

    bh_robotics_diagnostic_state_t diagnostic_state;
    bh_robotics_diagnostic_state_t state;
    bh_robotics_fault_reason_t fault_reason;
    bh_robotics_fault_reason_t last_fault_reason;
    bh_robotics_diagnostic_counters_t counters;
    bh_robotics_diagnostic_counters_t diagnostics;
    bh_robotics_diagnostic_counters_t fault_counters;
    uint32_t fault_count;
    uint32_t sensor_fault_count;
    uint8_t safe_state;
    uint8_t outputs_enabled;
    uint8_t fault_latched;
    uint8_t has_trace;

    uint64_t freshness_limit_ns;
    uint32_t required_sensor_mask;

    bh_sensormgr_clock_fn clock_fn;
    void *clock_ctx;
    const uint64_t *clock_ptr;
    uint8_t clock_enabled;

    uint64_t now_ns;
    uint8_t has_now;

    bh_sensor_trace_replay_t trace;
    bh_sensor_trace_replay_t trace_replay;

    uint64_t last_timestamp_ns[7];
    uint8_t has_last_timestamp[7];
} bh_robotics_demo_t;

bh_status_t bh_robotics_demo_init(bh_robotics_demo_t *demo);
bh_status_t bh_robotics_demo_init_with_clock(bh_robotics_demo_t *demo,
                                            bh_sensormgr_clock_fn clock_fn,
                                            void *clock_ctx);
bh_status_t bh_robotics_demo_init_with_clock_ptr(bh_robotics_demo_t *demo,
                                                const uint64_t *clock_ptr);
bh_status_t bh_robotics_demo_init_with_trace(bh_robotics_demo_t *demo,
                                            bh_sensor_trace_replay_t *replay);
bh_status_t bh_robotics_demo_init_with_trace_ptr(bh_robotics_demo_t *demo,
                                                bh_sensor_trace_replay_t *replay);
bh_status_t bh_robotics_demo_init_with_trace_data(bh_robotics_demo_t *demo,
                                                 const void *data, size_t size);
bh_status_t bh_robotics_demo_init_with_trace_and_clock(bh_robotics_demo_t *demo,
                                                      const void *data, size_t size,
                                                      bh_sensormgr_clock_fn clock_fn,
                                                      void *clock_ctx);
bh_status_t bh_robotics_demo_init_with_trace_and_clock_ptr(bh_robotics_demo_t *demo,
                                                          const void *data, size_t size,
                                                          const uint64_t *clock_ptr);

bh_status_t bh_robotics_demo_step(bh_robotics_demo_t *demo, uint64_t now_ns);
bh_status_t bh_robotics_demo_update(bh_robotics_demo_t *demo, uint64_t now_ns);
bh_status_t bh_robotics_demo_tick(bh_robotics_demo_t *demo);
bh_status_t bh_robotics_demo_acquire(bh_robotics_demo_t *demo, uint64_t now_ns);
bh_status_t bh_robotics_demo_poll(bh_robotics_demo_t *demo, uint64_t now_ns);
bh_status_t bh_robotics_demo_process(bh_robotics_demo_t *demo, uint64_t now_ns);
bh_status_t bh_robotics_demo_advance(bh_robotics_demo_t *demo, uint64_t now_ns);
bh_status_t bh_robotics_demo_pump(bh_robotics_demo_t *demo, uint64_t now_ns);

bh_status_t bh_robotics_demo_validate(bh_robotics_demo_t *demo);
bh_status_t bh_robotics_demo_validate_sensors(bh_robotics_demo_t *demo);
bh_status_t bh_robotics_demo_check_sensors(bh_robotics_demo_t *demo);
bh_status_t bh_robotics_demo_check_sensor_readiness(bh_robotics_demo_t *demo);

bh_status_t bh_robotics_demo_recover(bh_robotics_demo_t *demo);
bh_status_t bh_robotics_demo_reset(bh_robotics_demo_t *demo);
bh_status_t bh_robotics_demo_clear_fault(bh_robotics_demo_t *demo);
bh_status_t bh_robotics_demo_clear_faults(bh_robotics_demo_t *demo);
bh_status_t bh_robotics_demo_enter_safe_state(bh_robotics_demo_t *demo);
bh_status_t bh_robotics_demo_safe_state(bh_robotics_demo_t *demo);

bh_robotics_diagnostic_state_t bh_robotics_demo_get_state(const bh_robotics_demo_t *demo);
bh_robotics_diagnostic_state_t bh_robotics_demo_get_diagnostic_state(const bh_robotics_demo_t *demo);
bh_robotics_fault_reason_t bh_robotics_demo_get_fault_reason(const bh_robotics_demo_t *demo);
bh_status_t bh_robotics_demo_get_counters(const bh_robotics_demo_t *demo,
                                         bh_robotics_diagnostic_counters_t *out);
bh_status_t bh_robotics_demo_get_diagnostics(const bh_robotics_demo_t *demo,
                                            bh_robotics_diagnostic_counters_t *out);

bh_status_t bh_robotics_demo_render(bh_robotics_demo_t *demo, char *output, size_t output_size);

bh_status_t bh_robotics_validate_sample(bh_sensor_type_t type,
                                       const bh_sensor_sample_t *sample,
                                       uint64_t now_ns,
                                       uint64_t max_age_ns,
                                       bh_robotics_fault_reason_t *reason);
bh_status_t bh_robotics_check_sample(bh_sensor_type_t type,
                                    const bh_sensor_sample_t *sample,
                                    uint64_t now_ns,
                                    uint64_t max_age_ns,
                                    bh_robotics_fault_reason_t *reason);
int bh_robotics_sample_is_valid(bh_sensor_type_t type,
                                const bh_sensor_sample_t *sample);
uint32_t bh_robotics_expected_value_count(bh_sensor_type_t type);
uint64_t bh_robotics_default_freshness_ns(bh_sensor_type_t type);

const char *bh_robotics_diagnostic_state_name(bh_robotics_diagnostic_state_t state);
const char *bh_robotics_state_name(bh_robotics_diagnostic_state_t state);
const char *bh_robotics_fault_reason_name(bh_robotics_fault_reason_t reason);

#endif
