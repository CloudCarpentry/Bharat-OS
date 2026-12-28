#ifndef BHARAT_POWER_BACKEND_ADAPTER_H
#define BHARAT_POWER_BACKEND_ADAPTER_H

#include "battery_monitor.h"
#include "charging_policy.h"
#include "power_events.h"
#include "power_state.h"
#include "thermal_policy_svc.h"

#define BH_DEV_PWR_MAX_ACLS 16U

typedef struct bh_dev_pwr_acl_entry {
    uint32_t pid;
    uint32_t cap_mask;
    uint64_t process_object_id;
    uint64_t boot_session_id;
    uint8_t active;
} bh_dev_pwr_acl_entry_t;

typedef struct bh_dev_pwr_service {
    const bh_power_backend_t *backend;
    bh_battery_monitor_t battery_mon;
    bh_charging_policy_t charging_pol;
    bh_power_state_machine_t state_sm;
    bh_thermal_policy_svc_t thermal_svc;
    bh_power_event_queue_t events;

    bh_dev_pwr_acl_entry_t acls[BH_DEV_PWR_MAX_ACLS];
    uint32_t acl_count;
    uint64_t last_now_ns;
} bh_dev_pwr_service_t;

void bh_dev_pwr_service_init(bh_dev_pwr_service_t *svc,
                             const bh_power_backend_t *backend,
                             const bh_battery_monitor_cfg_t *bat_cfg,
                             const bh_thermal_zone_cfg_t therm_cfgs[BH_THERMAL_MAX_ZONES]);

bh_pwr_status_t bh_dev_pwr_acl_grant(bh_dev_pwr_service_t *svc, uint32_t pid, uint32_t cap_mask);
bh_pwr_status_t bh_dev_pwr_acl_grant_identity(bh_dev_pwr_service_t *svc,
                                              uint32_t pid,
                                              uint64_t process_object_id,
                                              uint64_t boot_session_id,
                                              uint32_t cap_mask);
void bh_dev_pwr_acl_revoke(bh_dev_pwr_service_t *svc, uint32_t pid);
uint32_t bh_dev_pwr_acl_lookup(const bh_dev_pwr_service_t *svc, uint32_t pid);
uint32_t bh_dev_pwr_acl_lookup_identity(bh_dev_pwr_service_t *svc,
                                        uint32_t pid,
                                        uint64_t process_object_id,
                                        uint64_t boot_session_id);

bh_pwr_status_t bh_dev_pwr_service_tick(bh_dev_pwr_service_t *svc, uint64_t now_ns);

/* Authenticated IPC dispatch deriving caller rights from kernel_sender_pid */
bh_pwr_status_t bh_dev_pwr_ipc_dispatch(bh_dev_pwr_service_t *svc,
                                        uint32_t kernel_sender_pid,
                                        const bh_pwr_msg_header_t *req_hdr,
                                        const void *req_payload,
                                        uint32_t req_len,
                                        bh_pwr_msg_header_t *resp_hdr,
                                        void *resp_payload,
                                        uint32_t resp_cap,
                                        uint32_t *resp_len);

bh_pwr_status_t bh_dev_pwr_ipc_dispatch_ex(bh_dev_pwr_service_t *svc,
                                           uint32_t kernel_sender_pid,
                                           uint64_t process_object_id,
                                           uint64_t boot_session_id,
                                           const bh_pwr_msg_header_t *req_hdr,
                                           const void *req_payload,
                                           uint32_t req_len,
                                           bh_pwr_msg_header_t *resp_hdr,
                                           void *resp_payload,
                                           uint32_t resp_cap,
                                           uint32_t *resp_len);

#endif /* BHARAT_POWER_BACKEND_ADAPTER_H */
