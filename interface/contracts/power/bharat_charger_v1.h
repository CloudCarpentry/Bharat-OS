#ifndef BHARAT_CHARGER_V1_H
#define BHARAT_CHARGER_V1_H

/*
 * Bharat-OS Native Charger IPC Contract v1 (BH-MOB-035)
 */

#include <stdint.h>

typedef enum bh_charger_type {
    BH_CHARGER_TYPE_NONE = 0,
    BH_CHARGER_TYPE_USB_SDP = 1,
    BH_CHARGER_TYPE_USB_CDP = 2,
    BH_CHARGER_TYPE_USB_DCP = 3,
    BH_CHARGER_TYPE_USB_PD = 4,
    BH_CHARGER_TYPE_WIRELESS = 5,
    BH_CHARGER_TYPE_AC = 6
} bh_charger_type_t;

typedef enum bh_charger_fault {
    BH_CHARGER_FAULT_NONE = 0,
    BH_CHARGER_FAULT_OVERVOLTAGE = 1,
    BH_CHARGER_FAULT_OVERCURRENT = 2,
    BH_CHARGER_FAULT_OVERTEMP = 3,
    BH_CHARGER_FAULT_SAFETY_TIMER = 4,
    BH_CHARGER_FAULT_HARDWARE = 5
} bh_charger_fault_t;

typedef struct bh_charger_info_v1 {
    uint8_t  online;              /* 0 = disconnected, 1 = connected */
    uint8_t  charger_type;        /* bh_charger_type_t */
    uint8_t  charging_enabled;    /* 0 = disabled by policy/fault, 1 = enabled */
    uint8_t  fault;               /* bh_charger_fault_t */

    uint8_t  validity;            /* bh_pwr_data_validity_t */
    uint8_t  data_source;         /* bh_pwr_data_source_t */
    uint8_t  thermal_throttled;   /* 1 if charging current capped by thermal policy */
    uint8_t  reserved;

    uint32_t max_input_uv;        /* negotiated max input microvolts */
    uint32_t max_input_ua;        /* negotiated max input microamps */
    uint32_t charge_limit_pct;    /* configured SoC charge ceiling (e.g. 80 or 100) */
    uint32_t requested_current_ua;/* policy-requested charge current limit */
    uint64_t timestamp_ns;        /* monotonic measurement timestamp */
} bh_charger_info_v1_t;

typedef struct bh_charging_policy_req_v1 {
    uint8_t  enable_charging;     /* 0 = inhibit charging, 1 = allow charging */
    uint8_t  charge_limit_pct;    /* 50..100 */
    uint16_t reserved;
    uint32_t max_current_ua;      /* 0 = backend default, >0 = upper bound */
} bh_charging_policy_req_v1_t;

_Static_assert(sizeof(bh_charger_info_v1_t) == 32U, "bh_charger_info_v1_t wire size");
_Static_assert(sizeof(bh_charging_policy_req_v1_t) == 8U, "bh_charging_policy_req_v1_t wire size");

#endif /* BHARAT_CHARGER_V1_H */
