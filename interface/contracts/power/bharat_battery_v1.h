#ifndef BHARAT_BATTERY_V1_H
#define BHARAT_BATTERY_V1_H

/*
 * Bharat-OS Native Battery IPC Contract v1 (BH-MOB-035)
 *
 * Architecture-neutral, fixed-width wire structures for capability-mediated
 * battery telemetry. Contains no pointers and no architecture-dependent types.
 * Units: microvolts (uV), microamps (uA), microamp-hours (uAh),
 * millidegrees Celsius (mC), seconds (s), nanoseconds (ns).
 */

#include <stdint.h>

#define BH_POWER_ABI_VERSION  1U
#define BH_POWER_SERVICE_NAME "system.device_power"
#define BHARAT_SERVICE_DEVICE_POWER_V1 0x50575201U

/* Capability rights bitmask required by system.device_power IPC endpoints */
#define BH_PWR_CAP_READ_TELEMETRY  (1U << 0)
#define BH_PWR_CAP_SET_PROFILE     (1U << 1)
#define BH_PWR_CAP_CHARGING_POLICY (1U << 2)
#define BH_PWR_CAP_SUSPEND_CONTROL (1U << 3)
#define BH_PWR_CAP_THERMAL_POLICY  (1U << 4)
#define BH_PWR_CAP_INJECT_SIM      (1U << 5) /* Privileged test-only simulation injection */

typedef enum bh_pwr_status {
    BH_PWR_OK = 0,
    BH_PWR_ERR_INVALID_ARG = -1,
    BH_PWR_ERR_UNAUTHORIZED = -2,
    BH_PWR_ERR_UNSUPPORTED = -3,
    BH_PWR_ERR_TIMEOUT = -4,
    BH_PWR_ERR_UNAVAILABLE = -5,
    BH_PWR_ERR_STALE = -6,
    BH_PWR_ERR_BAD_STATE = -7,
    BH_PWR_ERR_REJECTED = -8,
    BH_PWR_ERR_FAULT = -9,
    BH_PWR_ERR_MALFORMED = -10,
    BH_PWR_ERR_QUEUE_FULL = -11,
    BH_PWR_ERR_NOT_FOUND = -12
} bh_pwr_status_t;

typedef enum bh_pwr_data_validity {
    BH_PWR_VAL_UNKNOWN = 0,
    BH_PWR_VAL_AVAILABLE = 1,
    BH_PWR_VAL_STALE = 2,
    BH_PWR_VAL_UNSUPPORTED = 3
} bh_pwr_data_validity_t;

typedef enum bh_pwr_data_source {
    BH_PWR_SRC_NONE = 0,
    BH_PWR_SRC_SIMULATED = 1,
    BH_PWR_SRC_PHYSICAL = 2
} bh_pwr_data_source_t;

typedef enum bh_bat_charge_state {
    BH_BAT_STATE_UNKNOWN = 0,
    BH_BAT_STATE_CHARGING = 1,
    BH_BAT_STATE_DISCHARGING = 2,
    BH_BAT_STATE_NOT_CHARGING = 3,
    BH_BAT_STATE_FULL = 4
} bh_bat_charge_state_t;

typedef enum bh_bat_health {
    BH_BAT_HEALTH_UNKNOWN = 0,
    BH_BAT_HEALTH_GOOD = 1,
    BH_BAT_HEALTH_OVERHEAT = 2,
    BH_BAT_HEALTH_DEAD = 3,
    BH_BAT_HEALTH_OVERVOLTAGE = 4,
    BH_BAT_HEALTH_COLD = 5,
    BH_BAT_HEALTH_FAULT = 6
} bh_bat_health_t;

typedef enum bh_pwr_opcode {
    BH_PWR_OP_GET_CAPABILITIES = 1,
    BH_PWR_OP_GET_BATTERY_INFO = 2,
    BH_PWR_OP_GET_CHARGER_INFO = 3,
    BH_PWR_OP_SET_CHARGING_POLICY = 4,
    BH_PWR_OP_GET_THERMAL_INFO = 5,
    BH_PWR_OP_GET_POWER_STATUS = 6,
    BH_PWR_OP_SET_POWER_PROFILE = 7,
    BH_PWR_OP_REQUEST_SUSPEND = 8,
    BH_PWR_OP_SIGNAL_WAKE = 9,
    BH_PWR_OP_ACQUIRE_WAKE_LOCK = 10,
    BH_PWR_OP_RELEASE_WAKE_LOCK = 11,
    BH_PWR_OP_POLL_EVENT = 12,
    BH_PWR_OP_SIM_INJECT = 13,
    BH_PWR_OP_GET_THERMAL_SUMMARY = 14,
    BH_PWR_OP_GET_THERMAL_ZONE = 15,
    BH_PWR_OP_GRANT_CLIENT = 16,
    BH_PWR_OP_REVOKE_CLIENT = 17
} bh_pwr_opcode_t;

typedef struct bh_pwr_msg_header {
    uint16_t abi_version;
    uint16_t opcode;
    uint32_t seq;
    uint32_t payload_len;
    int32_t  status;
} bh_pwr_msg_header_t;

typedef struct bh_battery_info_v1 {
    uint8_t  present;
    uint8_t  charge_state;        /* bh_bat_charge_state_t */
    uint8_t  health;              /* bh_bat_health_t */
    uint8_t  external_power;      /* 0 = absent, 1 = present */

    uint8_t  soc_validity;        /* bh_pwr_data_validity_t */
    uint8_t  voltage_validity;    /* bh_pwr_data_validity_t */
    uint8_t  current_validity;    /* bh_pwr_data_validity_t */
    uint8_t  temp_validity;       /* bh_pwr_data_validity_t */

    uint8_t  capacity_validity;   /* bh_pwr_data_validity_t */
    uint8_t  cycle_validity;      /* bh_pwr_data_validity_t */
    uint8_t  time_est_validity;   /* bh_pwr_data_validity_t */
    uint8_t  data_source;         /* bh_pwr_data_source_t */

    uint32_t soc_percent;         /* 0..100 when soc_validity == AVAILABLE */
    uint32_t soh_percent;         /* 0..100 state of health */
    int32_t  voltage_uv;          /* microvolts */
    int32_t  current_ua;          /* microamps (+ charging, - discharging) */
    int32_t  temp_mc;             /* millidegrees Celsius */
    uint32_t charge_now_uah;      /* microamp-hours */
    uint32_t charge_full_uah;     /* microamp-hours */
    uint32_t cycle_count;         /* charge cycles */
    uint32_t time_to_empty_sec;   /* estimated remaining operating time */
    uint32_t time_to_full_sec;    /* estimated charging time */
    uint64_t timestamp_ns;        /* monotonic measurement timestamp */
} bh_battery_info_v1_t;

typedef struct bh_pwr_acl_grant_req_v1 {
    uint64_t target_pid;
    uint64_t target_process_object_id;
    uint32_t granted_caps;
    uint32_t reserved;
} bh_pwr_acl_grant_req_v1_t;

_Static_assert(sizeof(bh_pwr_msg_header_t) == 16U, "bh_pwr_msg_header_t wire size");
_Static_assert(sizeof(bh_battery_info_v1_t) == 64U, "bh_battery_info_v1_t wire size");
_Static_assert(sizeof(bh_pwr_acl_grant_req_v1_t) == 24U, "bh_pwr_acl_grant_req_v1_t wire size");

#endif /* BHARAT_BATTERY_V1_H */
