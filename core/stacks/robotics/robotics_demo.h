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
    BH_ROBOTICS_FAULT_UNKNOWN = 10,
    BH_ROBOTICS_FAULT_FUTURE_TIMESTAMP = 11,
    BH_ROBOTICS_FAULT_OUT_OF_RANGE = 12,
    BH_ROBOTICS_FAULT_FROZEN_FEEDBACK = 13,
    BH_ROBOTICS_FAULT_ACTUATOR_REJECTED = 14,
    BH_ROBOTICS_FAULT_MOTOR_STALL = 15,
    BH_ROBOTICS_FAULT_EMERGENCY_STOP = 16,
    BH_ROBOTICS_FAULT_SENSOR_DRIFT = 17,
    BH_ROBOTICS_FAULT_TIMING = 18
} bh_robotics_fault_reason_t;

typedef enum bh_robotics_injection {
    BH_ROBOTICS_INJECT_NONE = 0,
    BH_ROBOTICS_INJECT_ENCODER_DISCONNECT = 1,
    BH_ROBOTICS_INJECT_FROZEN_FEEDBACK = 2,
    BH_ROBOTICS_INJECT_SENSOR_DRIFT = 3,
    BH_ROBOTICS_INJECT_ACTUATOR_REJECT = 4,
    BH_ROBOTICS_INJECT_MOTOR_STALL = 5,
    BH_ROBOTICS_INJECT_TIMING_FUTURE = 6,
    BH_ROBOTICS_INJECT_TIMING_STALE = 7,
    BH_ROBOTICS_INJECT_TIMING_MAX_DT = 8,
    BH_ROBOTICS_INJECT_MALFORMED = 9
} bh_robotics_injection_t;

/*
 * Simulation-only closed-loop control contract.
 *
 * Speeds are in metres per second, the actuator command is normalized to
 * [output_min, output_max], and all timing is driven by caller-supplied
 * monotonic timestamps. No physical motion or safety certification is claimed.
 */
typedef struct bh_robotics_control_config {
    float kp;
    float ki;
    float output_min;
    float output_max;
    float max_speed_mps;
    float motor_tau_s;
    float counts_per_meter;
    uint32_t counts_per_rev;
    float measured_speed_max_mps;
    uint64_t max_dt_ns;
    uint64_t feedback_timeout_ns;
    uint32_t stall_steps;
    float stall_speed_threshold_mps;
    float stall_output_threshold;
    uint32_t frozen_steps;
} bh_robotics_control_config_t;

typedef struct bh_robotics_control_report {
    uint64_t time_ns;
    uint64_t steps;
    float requested_speed_mps;
    float measured_speed_mps;
    float controller_output;
    float tracking_error_mps;
    float motor_output;
    float simulated_speed_mps;
    bh_robotics_diagnostic_state_t state;
    bh_robotics_fault_reason_t fault_reason;
    uint8_t fault_latched;
    uint8_t outputs_enabled;
    uint8_t output_saturated;
    int8_t encoder_direction;
    int32_t encoder_position_counts;
    uint32_t saturation_count;
    uint32_t anti_windup_count;
    uint32_t rejected_samples;
    uint32_t valid_feedback;
    uint32_t safe_state_entries;
} bh_robotics_control_report_t;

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
    uint32_t future_timestamps;
    uint32_t out_of_range;
    uint32_t frozen_feedback;
    uint32_t actuator_rejections;
    uint32_t motor_stalls;
    uint32_t emergency_stops;
    uint32_t control_steps;
    uint32_t saturation_events;
    uint32_t anti_windup_events;
    uint32_t rejected_samples;
    uint32_t valid_feedback;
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

    /* Opt-in closed-loop simulation state. */
    uint8_t closed_loop_enabled;
    bh_sensor_stream_t speed_stream;
    bh_robotics_control_config_t control_config;
    float requested_speed_mps;
    float measured_speed_mps;
    float controller_output;
    float tracking_error_mps;
    float motor_integral;
    float plant_speed_mps;
    float plant_drive;
    float drift_bias_counts_per_sec;
    int8_t encoder_direction;
    int32_t encoder_position_counts;
    uint64_t last_control_now_ns;
    uint8_t has_control_now;
    uint8_t output_saturated;
    uint32_t saturation_count;
    uint32_t anti_windup_count;
    uint32_t stall_counter;
    uint32_t frozen_counter;
    int32_t last_encoder_position;
    uint8_t has_last_encoder_position;
    uint64_t last_encoder_timestamp;
    uint8_t has_last_encoder_timestamp;
    uint32_t rejected_samples;
    uint32_t valid_feedback;
    bh_robotics_injection_t active_injection;
    uint8_t grant_before_injection;
    uint64_t control_steps;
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

/* Opt-in closed-loop simulation scenario. */
void bh_robotics_control_config_default(bh_robotics_control_config_t *config);
bh_status_t bh_robotics_demo_init_closed_loop(bh_robotics_demo_t *demo,
                                             const bh_robotics_control_config_t *config);
bh_status_t bh_robotics_demo_set_speed(bh_robotics_demo_t *demo, float requested_speed_mps);
bh_status_t bh_robotics_demo_closed_loop_step(bh_robotics_demo_t *demo, uint64_t now_ns);
bh_status_t bh_robotics_demo_emergency_stop(bh_robotics_demo_t *demo);
bh_status_t bh_robotics_demo_inject_fault(bh_robotics_demo_t *demo,
                                         bh_robotics_injection_t injection);
bh_status_t bh_robotics_demo_clear_injection(bh_robotics_demo_t *demo);
bh_status_t bh_robotics_demo_get_control_report(const bh_robotics_demo_t *demo,
                                               bh_robotics_control_report_t *out);
bh_status_t bh_robotics_demo_render_control_report(const bh_robotics_demo_t *demo,
                                                  char *output, size_t output_size);

bh_status_t bh_robotics_validate_encoder_sample(const bh_sensor_sample_t *sample,
                                               uint64_t now_ns,
                                               uint64_t max_age_ns,
                                               float max_abs_velocity_counts_per_sec,
                                               int32_t counts_per_rev,
                                               bh_robotics_fault_reason_t *reason);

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

/* ------------------------------------------------------------------------- */
/* BH-ROB-004A: configurable differential-drive robot, kinematics, odometry   */
/* ------------------------------------------------------------------------- */

#include <math.h>

#define BH_ROBOTICS_DEFAULT_WHEEL_RADIUS_M 0.05f
#define BH_ROBOTICS_DEFAULT_WHEEL_SEPARATION_M 0.20f
#define BH_ROBOTICS_DEFAULT_MAX_WHEEL_VELOCITY_MPS 2.0f
#define BH_ROBOTICS_DEFAULT_CONTROL_INTERVAL_S 0.01f
#define BH_ROBOTICS_DEFAULT_SENSOR_UPDATE_RATE_HZ 100.0f

typedef struct bh_robot_config {
    float wheel_radius_m;
    float wheel_separation_m;
    uint32_t encoder_counts_per_revolution;
    float max_wheel_velocity_mps;
    float control_update_interval_s;
    float sensor_update_rate_hz;
    float max_linear_velocity_mps;
    float max_angular_velocity_radps;
    uint8_t valid;
} bh_robot_config_t;

typedef bh_robot_config_t bh_diff_drive_config_t;
typedef bh_robot_config_t bh_mobile_robot_config_t;
typedef bh_robot_config_t bh_virtual_robot_config_t;
typedef bh_robot_config_t bh_robotics_robot_config_t;

typedef struct bh_robot_twist {
    float linear_mps;
    float angular_radps;
    float left_wheel_velocity_mps;
    float right_wheel_velocity_mps;
} bh_robot_twist_t;

typedef bh_robot_twist_t bh_diff_drive_twist_t;
typedef bh_robot_twist_t bh_robot_velocity_t;

typedef struct bh_robot_pose {
    float x_m;
    float y_m;
    float theta_rad;
    float heading_rad;
    float linear_velocity_mps;
    float vx_mps;
    float angular_velocity_radps;
    float omega_radps;
    uint64_t timestamp_ns;
    uint64_t timestamp;
    uint64_t time_ns;
    uint8_t valid;
    uint8_t estimation_valid;
} bh_robot_pose_t;

typedef bh_robot_pose_t bh_robot_state_t;
typedef bh_robot_pose_t bh_odometry_pose_t;
typedef bh_robot_pose_t bh_pose2d_t;

typedef struct bh_odometry_state {
    bh_robot_config_t config;
    bh_robot_pose_t pose;
    int32_t previous_left_counts;
    int32_t previous_right_counts;
    uint8_t has_previous_counts;
    uint64_t previous_timestamp_ns;
    uint8_t has_previous_timestamp;
    float left_distance_m;
    float right_distance_m;
    float total_left_distance_m;
    float total_right_distance_m;
    uint8_t valid;
    uint8_t timestamp_valid;
    uint32_t wrap_events;
    uint32_t rejected_updates;
    uint32_t integration_steps;
} bh_odometry_t;

typedef bh_odometry_t bh_diff_drive_odometry_t;
typedef bh_odometry_t bh_robot_odometry_t;

typedef struct bh_sensor_fusion_state {
    bh_robot_config_t config;
    float heading_rad;
    float gyro_bias_radps;
    float complementary_alpha;
    float slip_estimate;
    float noise_level;
    uint8_t valid;
    uint32_t updates;
    uint32_t rejected_observations;
} bh_sensor_fusion_t;

typedef bh_sensor_fusion_t bh_robot_sensor_fusion_t;
typedef bh_sensor_fusion_t bh_complementary_filter_t;

typedef struct bh_robot_simulation_state {
    bh_robot_config_t config;
    bh_odometry_t odometry;
    bh_sensor_fusion_t fusion;
    bh_robot_pose_t ground_truth;
    bh_robot_pose_t estimated_pose;
    float requested_linear_mps;
    float requested_angular_radps;
    float left_wheel_command_mps;
    float right_wheel_command_mps;
    float slip_ratio;
    float encoder_bias_counts_per_sec;
    float imu_bias_radps;
    float noise_amplitude;
    uint32_t random_seed;
    uint64_t step_interval_ns;
    uint64_t time_ns;
    uint32_t steps;
    uint8_t sensor_connected;
    uint8_t actuator_faulted;
    uint8_t valid;
    char last_trajectory_csv[512];
} bh_robot_simulation_t;

typedef bh_robot_simulation_t bh_virtual_robot_t;
typedef bh_robot_simulation_t bh_robot_sim_t;

/* Configuration */
bh_status_t bh_robot_config_default(bh_robot_config_t *config);
bh_status_t bh_robot_config_validate(const bh_robot_config_t *config);
bh_status_t bh_diff_drive_config_default(bh_robot_config_t *config);
bh_status_t bh_diff_drive_config_validate(const bh_robot_config_t *config);
bh_status_t bh_robotics_robot_config_default(bh_robot_config_t *config);
bh_status_t bh_robotics_robot_config_validate(const bh_robot_config_t *config);

/* Kinematics */
bh_status_t bh_diff_drive_forward_kinematics(const bh_robot_config_t *config,
                                            float left_wheel_velocity_mps,
                                            float right_wheel_velocity_mps,
                                            float *linear_velocity_mps,
                                            float *angular_velocity_radps);
bh_status_t bh_diff_drive_inverse_kinematics(const bh_robot_config_t *config,
                                            float linear_velocity_mps,
                                            float angular_velocity_radps,
                                            float *left_wheel_velocity_mps,
                                            float *right_wheel_velocity_mps);
bh_status_t bh_diff_drive_forward(const bh_robot_config_t *config,
                                 float left_wheel_velocity_mps,
                                 float right_wheel_velocity_mps,
                                 bh_robot_twist_t *twist);
bh_status_t bh_diff_drive_inverse(const bh_robot_config_t *config,
                                 const bh_robot_twist_t *twist,
                                 float *left_wheel_velocity_mps,
                                 float *right_wheel_velocity_mps);
bh_status_t bh_robot_forward_kinematics(const bh_robot_config_t *config,
                                       float left_wheel_velocity_mps,
                                       float right_wheel_velocity_mps,
                                       float *linear_velocity_mps,
                                       float *angular_velocity_radps);
bh_status_t bh_robot_inverse_kinematics(const bh_robot_config_t *config,
                                       float linear_velocity_mps,
                                       float angular_velocity_radps,
                                       float *left_wheel_velocity_mps,
                                       float *right_wheel_velocity_mps);
bh_status_t bh_kinematics_forward(const bh_robot_config_t *config,
                                 float left_wheel_velocity_mps,
                                 float right_wheel_velocity_mps,
                                 float *linear_velocity_mps,
                                 float *angular_velocity_radps);
bh_status_t bh_kinematics_inverse(const bh_robot_config_t *config,
                                 float linear_velocity_mps,
                                 float angular_velocity_radps,
                                 float *left_wheel_velocity_mps,
                                 float *right_wheel_velocity_mps);

/* Odometry */
bh_status_t bh_odometry_init(bh_odometry_t *odometry, const bh_robot_config_t *config,
                             const bh_robot_pose_t *initial_pose);
bh_status_t bh_odometry_reset(bh_odometry_t *odometry, const bh_robot_config_t *config,
                             const bh_robot_pose_t *initial_pose);
bh_status_t bh_odometry_update_counts(bh_odometry_t *odometry,
                                     int32_t left_encoder_counts,
                                     int32_t right_encoder_counts,
                                     uint64_t timestamp_ns);
bh_status_t bh_odometry_update_distances(bh_odometry_t *odometry,
                                        float left_distance_m,
                                        float right_distance_m,
                                        uint64_t timestamp_ns);
bh_status_t bh_odometry_update(bh_odometry_t *odometry,
                              int32_t left_encoder_counts,
                              int32_t right_encoder_counts,
                              uint64_t timestamp_ns);
bh_status_t bh_diff_drive_odometry_init(bh_odometry_t *odometry, const bh_robot_config_t *config,
                                       const bh_robot_pose_t *initial_pose);
bh_status_t bh_diff_drive_odometry_update(bh_odometry_t *odometry,
                                         int32_t left_encoder_counts,
                                         int32_t right_encoder_counts,
                                         uint64_t timestamp_ns);
bh_status_t bh_robot_odometry_init(bh_odometry_t *odometry, const bh_robot_config_t *config,
                                  const bh_robot_pose_t *initial_pose);
bh_status_t bh_robot_odometry_update(bh_odometry_t *odometry,
                                    int32_t left_encoder_counts,
                                    int32_t right_encoder_counts,
                                    uint64_t timestamp_ns);

/* Sensor fusion */
bh_status_t bh_sensor_fusion_init(bh_sensor_fusion_t *fusion, const bh_robot_config_t *config,
                                 float complementary_alpha);
bh_status_t bh_sensor_fusion_update(bh_sensor_fusion_t *fusion,
                                   float encoder_heading_rad,
                                   float imu_yaw_rad,
                                   float gyro_angular_velocity_radps,
                                   float dt_s);
bh_status_t bh_robot_sensor_fusion_init(bh_sensor_fusion_t *fusion, const bh_robot_config_t *config,
                                       float complementary_alpha);
bh_status_t bh_robot_sensor_fusion_update(bh_sensor_fusion_t *fusion,
                                         float encoder_heading_rad,
                                         float imu_yaw_rad,
                                         float gyro_angular_velocity_radps,
                                         float dt_s);
bh_status_t bh_complementary_filter_init(bh_sensor_fusion_t *fusion, const bh_robot_config_t *config,
                                       float complementary_alpha);
bh_status_t bh_complementary_filter_update(bh_sensor_fusion_t *fusion,
                                         float encoder_heading_rad,
                                         float imu_yaw_rad,
                                         float gyro_angular_velocity_radps,
                                         float dt_s);

/* Simulation */
bh_status_t bh_robot_simulation_init(bh_robot_simulation_t *simulation,
                                    const bh_robot_config_t *config,
                                    uint64_t step_interval_ns,
                                    uint32_t seed);
bh_status_t bh_robot_simulation_step(bh_robot_simulation_t *simulation,
                                    float linear_velocity_mps,
                                    float angular_velocity_radps);
bh_status_t bh_robot_simulation_inject_slip(bh_robot_simulation_t *simulation, float slip_ratio);
bh_status_t bh_robot_simulation_inject_sensor_disconnect(bh_robot_simulation_t *simulation);
bh_status_t bh_robot_simulation_inject_encoder_drift(bh_robot_simulation_t *simulation,
                                                   float bias_counts_per_sec);
bh_status_t bh_robot_simulation_inject_actuator_fault(bh_robot_simulation_t *simulation);
bh_status_t bh_robot_simulation_clear_faults(bh_robot_simulation_t *simulation);
bh_status_t bh_robot_simulation_render_csv(bh_robot_simulation_t *simulation,
                                          char *output, size_t output_size);
bh_status_t bh_virtual_robot_init(bh_robot_simulation_t *simulation, const bh_robot_config_t *config,
                                 uint64_t step_interval_ns, uint32_t seed);
bh_status_t bh_virtual_robot_step(bh_robot_simulation_t *simulation, float linear_velocity_mps,
                                 float angular_velocity_radps);

/* Deterministic helpers */
float bh_robotics_wrap_angle(float angle_rad);
float bh_robotics_shortest_angle(float from_rad, float to_rad);
uint32_t bh_robotics_xorshift32(uint32_t *state);
float bh_robotics_uniform_noise(uint32_t *state, float amplitude);
int32_t bh_robotics_wrap_encoder_counts(int32_t counts, uint32_t counts_per_revolution);
