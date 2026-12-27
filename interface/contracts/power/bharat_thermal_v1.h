#ifndef BHARAT_THERMAL_V1_H
#define BHARAT_THERMAL_V1_H

/*
 * Bharat-OS Native Thermal Policy IPC Contract v1 (BH-MOB-035/039)
 */

#include <stdint.h>

#define BH_THERMAL_MAX_ZONES 8U

typedef enum bh_thermal_zone_id {
    BH_THERMAL_ZONE_CPU = 0,
    BH_THERMAL_ZONE_GPU = 1,
    BH_THERMAL_ZONE_BATTERY = 2,
    BH_THERMAL_ZONE_PMIC = 3,
    BH_THERMAL_ZONE_CHARGER = 4,
    BH_THERMAL_ZONE_ENCLOSURE = 5,
    BH_THERMAL_ZONE_MODEM = 6,
    BH_THERMAL_ZONE_CAMERA_ISP = 7
} bh_thermal_zone_id_t;

typedef enum bh_thermal_severity {
    BH_THERMAL_SEV_NORMAL = 0,
    BH_THERMAL_SEV_WARM = 1,
    BH_THERMAL_SEV_HOT = 2,
    BH_THERMAL_SEV_CRITICAL = 3
} bh_thermal_severity_t;

/* Bitmask of policy-requested thermal mitigations */
#define BH_THERM_ACT_DIM_DISPLAY        (1U << 0)
#define BH_THERM_ACT_LIMIT_PERF         (1U << 1)
#define BH_THERM_ACT_REDUCE_BACKGROUND  (1U << 2)
#define BH_THERM_ACT_LIMIT_CHARGING     (1U << 3)
#define BH_THERM_ACT_SUSPEND_ACCEL      (1U << 4)
#define BH_THERM_ACT_NOTIFY_USER        (1U << 5)
#define BH_THERM_ACT_GRACEFUL_SHUTDOWN  (1U << 6)

typedef struct bh_thermal_zone_reading_v1 {
    uint8_t  zone_id;             /* bh_thermal_zone_id_t */
    uint8_t  validity;            /* bh_pwr_data_validity_t */
    uint8_t  data_source;         /* bh_pwr_data_source_t */
    uint8_t  severity;            /* bh_thermal_severity_t */
    int32_t  temp_mc;             /* millidegrees Celsius */
} bh_thermal_zone_reading_v1_t;

typedef struct bh_thermal_info_v1 {
    uint8_t  overall_severity;    /* bh_thermal_severity_t */
    uint8_t  zone_count;
    uint8_t  data_source;         /* bh_pwr_data_source_t */
    uint8_t  reserved;
    uint32_t active_mitigations;  /* Bitmask of BH_THERM_ACT_* */
    uint32_t max_freq_pct;        /* 0..100 */
    uint32_t charger_cap_pct;     /* 0..100 */
    uint64_t timestamp_ns;
    bh_thermal_zone_reading_v1_t zones[BH_THERMAL_MAX_ZONES];
} bh_thermal_info_v1_t;

typedef struct bh_thermal_summary_v1 {
    uint8_t  overall_severity;    /* bh_thermal_severity_t */
    uint8_t  zone_count;
    uint8_t  data_source;         /* bh_pwr_data_source_t */
    uint8_t  reserved;
    uint32_t active_mitigations;  /* Bitmask of BH_THERM_ACT_* */
    uint32_t max_freq_pct;        /* 0..100 */
    uint32_t charger_cap_pct;     /* 0..100 */
    uint64_t timestamp_ns;
} bh_thermal_summary_v1_t;

typedef struct bh_thermal_zone_req_v1 {
    uint8_t zone_id;
    uint8_t reserved[3];
} bh_thermal_zone_req_v1_t;

_Static_assert(sizeof(bh_thermal_zone_reading_v1_t) == 8U, "bh_thermal_zone_reading_v1_t wire size");
_Static_assert(sizeof(bh_thermal_summary_v1_t) == 24U, "bh_thermal_summary_v1_t wire size");
_Static_assert(sizeof(bh_thermal_zone_req_v1_t) == 4U, "bh_thermal_zone_req_v1_t wire size");
_Static_assert(sizeof(bh_thermal_info_v1_t) == 88U, "bh_thermal_info_v1_t wire size");

#endif /* BHARAT_THERMAL_V1_H */
