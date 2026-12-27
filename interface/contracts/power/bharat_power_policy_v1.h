#ifndef BHARAT_POWER_POLICY_V1_H
#define BHARAT_POWER_POLICY_V1_H

/*
 * Bharat-OS Native Power Policy, Lifecycle, and Event Contract v1 (BH-MOB-035/038)
 */

#include <stdint.h>

typedef enum bh_power_profile {
    BH_PWR_PROFILE_PERFORMANCE = 0,
    BH_PWR_PROFILE_BALANCED = 1,
    BH_PWR_PROFILE_BATTERY_SAVER = 2,
    BH_PWR_PROFILE_ULTRA_SAVER = 3,
    BH_PWR_PROFILE_CHARGING = 4,
    BH_PWR_PROFILE_THERMAL_LIMITED = 5,
    BH_PWR_PROFILE_SUSPENDED = 6
} bh_power_profile_t;

typedef enum bh_device_lifecycle_state {
    BH_DEV_STATE_ACTIVE = 0,
    BH_DEV_STATE_SCREEN_DIMMED = 1,
    BH_DEV_STATE_SCREEN_OFF = 2,
    BH_DEV_STATE_SUSPEND_PENDING = 3,
    BH_DEV_STATE_SUSPENDED = 4,
    BH_DEV_STATE_WAKING = 5,
    BH_DEV_STATE_PROTECTED = 6
} bh_device_lifecycle_state_t;

typedef enum bh_wake_source {
    BH_WAKE_SRC_NONE = 0,
    BH_WAKE_SRC_POWER_BUTTON = 1,
    BH_WAKE_SRC_RTC_TIMER = 2,
    BH_WAKE_SRC_CHARGER = 3,
    BH_WAKE_SRC_MODEM = 4,
    BH_WAKE_SRC_USER_INPUT = 5
} bh_wake_source_t;

typedef enum bh_power_event_type {
    BH_PWR_EVT_NONE = 0,
    BH_PWR_EVT_BATTERY_LOW = 1,
    BH_PWR_EVT_BATTERY_CRITICAL = 2,
    BH_PWR_EVT_EXTERNAL_POWER_CHANGED = 3,
    BH_PWR_EVT_CHARGING_STATE_CHANGED = 4,
    BH_PWR_EVT_CHARGER_FAULT = 5,
    BH_PWR_EVT_THERMAL_STATE_CHANGED = 6,
    BH_PWR_EVT_PROFILE_CHANGED = 7,
    BH_PWR_EVT_LIFECYCLE_CHANGED = 8,
    BH_PWR_EVT_SUSPEND_REJECTED = 9,
    BH_PWR_EVT_SENSOR_UNAVAILABLE = 10,
    BH_PWR_EVT_SHUTDOWN_RECOMMENDED = 11
} bh_power_event_type_t;

typedef struct bh_power_capabilities_v1 {
    uint32_t abi_version;
    uint32_t backend_caps;        /* Bitmask of BH_BACKEND_CAP_* */
    uint8_t  data_source;         /* bh_pwr_data_source_t */
    uint8_t  physical_pmic_present;
    uint8_t  hardware_suspend_supported;
    uint8_t  hardware_charging_ctrl;
    uint32_t supported_profiles_mask;
    uint32_t supported_wake_sources_mask;
    uint32_t thermal_zone_count;
} bh_power_capabilities_v1_t;

typedef struct bh_power_status_v1 {
    uint8_t  active_profile;      /* bh_power_profile_t */
    uint8_t  requested_profile;   /* bh_power_profile_t */
    uint8_t  lifecycle_state;     /* bh_device_lifecycle_state_t */
    uint8_t  data_source;         /* bh_pwr_data_source_t */

    uint8_t  thermal_severity;    /* bh_thermal_severity_t */
    uint8_t  low_battery_active;
    uint8_t  critical_battery_active;
    uint8_t  shutdown_recommended;

    uint32_t active_wake_locks;
    uint32_t last_wake_source;    /* bh_wake_source_t */
    uint32_t suspend_reject_count;
    uint32_t backend_failure_count;
    uint64_t timestamp_ns;
} bh_power_status_v1_t;

typedef struct bh_power_profile_req_v1 {
    uint8_t  profile;             /* bh_power_profile_t */
    uint8_t  reserved[3];
} bh_power_profile_req_v1_t;

typedef struct bh_suspend_req_v1 {
    uint8_t  target_state;        /* bh_device_lifecycle_state_t (SCREEN_DIMMED/SCREEN_OFF/SUSPENDED) */
    uint8_t  wake_source;         /* bh_wake_source_t for wake signals */
    uint16_t reserved;
    uint32_t wake_lock_id;
} bh_suspend_req_v1_t;

typedef struct bh_power_event_v1 {
    uint32_t seq;
    uint8_t  type;                /* bh_power_event_type_t */
    uint8_t  data_source;         /* bh_pwr_data_source_t */
    uint8_t  severity;
    uint8_t  reserved;
    int32_t  arg0;
    int32_t  arg1;
    uint64_t timestamp_ns;
} bh_power_event_v1_t;

_Static_assert(sizeof(bh_power_capabilities_v1_t) == 24U, "bh_power_capabilities_v1_t wire size");
_Static_assert(sizeof(bh_power_status_v1_t) == 32U, "bh_power_status_v1_t wire size");
_Static_assert(sizeof(bh_power_profile_req_v1_t) == 4U, "bh_power_profile_req_v1_t wire size");
_Static_assert(sizeof(bh_suspend_req_v1_t) == 8U, "bh_suspend_req_v1_t wire size");
_Static_assert(sizeof(bh_power_event_v1_t) == 24U, "bh_power_event_v1_t wire size");

#endif /* BHARAT_POWER_POLICY_V1_H */
