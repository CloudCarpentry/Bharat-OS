#ifndef BHARAT_THERMAL_POLICY_SVC_H
#define BHARAT_THERMAL_POLICY_SVC_H

#include "power_backend.h"
#include "power_events.h"

typedef struct bh_thermal_zone_cfg {
    int32_t warm_mc;
    int32_t hot_mc;
    int32_t critical_mc;
    int32_t hysteresis_mc;
} bh_thermal_zone_cfg_t;

typedef struct bh_thermal_policy_svc {
    bh_thermal_zone_cfg_t zone_cfg[BH_THERMAL_MAX_ZONES];
    bh_thermal_severity_t zone_sev[BH_THERMAL_MAX_ZONES];
    bh_thermal_info_v1_t last_info;
    bh_thermal_severity_t last_overall_sev;
} bh_thermal_policy_svc_t;

void bh_thermal_policy_svc_init(bh_thermal_policy_svc_t *svc,
                                const bh_thermal_zone_cfg_t cfgs[BH_THERMAL_MAX_ZONES]);

bh_pwr_status_t bh_thermal_policy_svc_evaluate(bh_thermal_policy_svc_t *svc,
                                               const bh_power_backend_t *backend,
                                               bh_power_event_queue_t *events,
                                               uint64_t now_ns,
                                               bh_thermal_info_v1_t *out_info);

#endif /* BHARAT_THERMAL_POLICY_SVC_H */
