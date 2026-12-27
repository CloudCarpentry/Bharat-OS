/*
 * powerctl — Bharat-OS Power, Battery, Charger & Thermal Diagnostic CLI (BH-MOB-041)
 *
 * Subcommands:
 *   powerctl battery
 *   powerctl charger
 *   powerctl thermal
 *   powerctl status
 *   powerctl capabilities
 *   powerctl profile [<name>]
 *   powerctl suspend-status
 *   powerctl events
 */

#include <stdio.h>
#include <string.h>
#include "bharat_power_sdk.h"
#include "power_framework.h"
#include "simulation/sim_power_backend.h"
#include "power_backend_adapter.h"

typedef struct powerctl_local_transport {
    bh_dev_pwr_service_t *svc;
    uint32_t pid;
} powerctl_local_transport_t;

static bh_pwr_status_t local_ipc_call(void *ctx,
                                      const bh_pwr_msg_header_t *req_hdr,
                                      const void *req_payload,
                                      uint32_t req_len,
                                      bh_pwr_msg_header_t *resp_hdr,
                                      void *resp_payload,
                                      uint32_t resp_cap,
                                      uint32_t *resp_len,
                                      uint32_t timeout_ms) {
    (void)timeout_ms;
    powerctl_local_transport_t *tx = (powerctl_local_transport_t *)ctx;
    return bh_dev_pwr_ipc_dispatch(tx->svc, tx->pid,
                                   req_hdr, req_payload, req_len,
                                   resp_hdr, resp_payload, resp_cap, resp_len);
}

static void print_usage(void) {
    printf("Usage: powerctl <subcommand>\n"
           "  battery         Show battery telemetry and provenance\n"
           "  charger         Show charger and external power status\n"
           "  thermal         Show thermal zones and active mitigations\n"
           "  status          Show active power profile and device state\n"
           "  capabilities    Show backend capabilities and hardware flags\n"
           "  profile [name]  Show or set power profile (performance|balanced|battery_saver|ultra_saver)\n"
           "  suspend-status  Show lifecycle state, wake locks, and wake source\n"
           "  events          Drain and display queued power events\n");
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage();
        return 1;
    }

    bh_sim_power_state_t sim;
    bh_power_backend_t sim_backend;
    bh_power_framework_t fw;
    bh_dev_pwr_service_t svc;

    bh_sim_power_init(&sim, NULL, NULL);
    bh_sim_power_bind_backend(&sim, &sim_backend);
    bh_pwr_fw_init(&fw);
    bh_pwr_fw_register(&fw, &sim_backend);
    bh_pwr_fw_select(&fw, "simulated-power");
    bh_pwr_fw_probe(&fw);

    bh_dev_pwr_service_init(&svc, fw.active, NULL, NULL);
    bh_dev_pwr_acl_grant(&svc, 100U,
                         BH_PWR_CAP_READ_TELEMETRY | BH_PWR_CAP_SET_PROFILE |
                         BH_PWR_CAP_CHARGING_POLICY | BH_PWR_CAP_SUSPEND_CONTROL);
    bh_dev_pwr_service_tick(&svc, bh_sim_power_now_ns(&sim));

    powerctl_local_transport_t tx = { .svc = &svc, .pid = 100U };
    bh_power_client_t client;
    bh_power_client_init(&client, local_ipc_call, &tx, 1000U);

    const char *cmd = argv[1];
    if (strcmp(cmd, "battery") == 0) {
        bh_battery_info_v1_t bat;
        if (bh_power_get_battery_info(&client, &bat) != BH_PWR_OK) {
            printf("battery: unavailable\n");
            return 2;
        }
        printf("Battery: present=%u source=%s soc=%u%% (%s) voltage=%dmV current=%dmA temp=%dmC\n",
               bat.present,
               bh_power_source_name((bh_pwr_data_source_t)bat.data_source),
               bat.soc_percent,
               bh_power_validity_name((bh_pwr_data_validity_t)bat.soc_validity),
               bat.voltage_uv / 1000,
               bat.current_ua / 1000,
               bat.temp_mc);
    } else if (strcmp(cmd, "charger") == 0) {
        bh_charger_info_v1_t chg;
        if (bh_power_get_charger_info(&client, &chg) != BH_PWR_OK) {
            printf("charger: unavailable\n");
            return 2;
        }
        printf("Charger: online=%u enabled=%u fault=%u limit=%u%% source=%s\n",
               chg.online, chg.charging_enabled, chg.fault, chg.charge_limit_pct,
               bh_power_source_name((bh_pwr_data_source_t)chg.data_source));
    } else if (strcmp(cmd, "thermal") == 0) {
        bh_thermal_info_v1_t therm;
        if (bh_power_get_thermal_info(&client, &therm) != BH_PWR_OK) {
            printf("thermal: unavailable\n");
            return 2;
        }
        printf("Thermal: severity=%s mitigations=0x%x max_freq=%u%% charger_cap=%u%% source=%s\n",
               bh_thermal_severity_name((bh_thermal_severity_t)therm.overall_severity),
               therm.active_mitigations, therm.max_freq_pct, therm.charger_cap_pct,
               bh_power_source_name((bh_pwr_data_source_t)therm.data_source));
    } else if (strcmp(cmd, "status") == 0) {
        bh_power_status_v1_t st;
        if (bh_power_get_status(&client, &st) != BH_PWR_OK) {
            return 2;
        }
        printf("Status: profile=%s requested=%s lifecycle=%s thermal=%s source=%s\n",
               bh_power_profile_name((bh_power_profile_t)st.active_profile),
               bh_power_profile_name((bh_power_profile_t)st.requested_profile),
               bh_power_lifecycle_name((bh_device_lifecycle_state_t)st.lifecycle_state),
               bh_thermal_severity_name((bh_thermal_severity_t)st.thermal_severity),
               bh_power_source_name((bh_pwr_data_source_t)st.data_source));
    } else if (strcmp(cmd, "capabilities") == 0) {
        bh_power_capabilities_v1_t caps;
        if (bh_power_get_capabilities(&client, &caps) != BH_PWR_OK) {
            return 2;
        }
        printf("Capabilities: abi=%u source=%s physical_pmic=%u hw_suspend=%u hw_chg=%u zones=%u\n",
               caps.abi_version,
               bh_power_source_name((bh_pwr_data_source_t)caps.data_source),
               caps.physical_pmic_present,
               caps.hardware_suspend_supported,
               caps.hardware_charging_ctrl,
               caps.thermal_zone_count);
    } else if (strcmp(cmd, "profile") == 0) {
        if (argc >= 3) {
            bh_power_profile_t p = BH_PWR_PROFILE_BALANCED;
            if (strcmp(argv[2], "performance") == 0) p = BH_PWR_PROFILE_PERFORMANCE;
            else if (strcmp(argv[2], "balanced") == 0) p = BH_PWR_PROFILE_BALANCED;
            else if (strcmp(argv[2], "battery_saver") == 0) p = BH_PWR_PROFILE_BATTERY_SAVER;
            else if (strcmp(argv[2], "ultra_saver") == 0) p = BH_PWR_PROFILE_ULTRA_SAVER;
            else {
                printf("Unknown profile: %s\n", argv[2]);
                return 1;
            }
            if (bh_power_set_profile(&client, p) != BH_PWR_OK) {
                return 2;
            }
        }
        bh_power_status_v1_t st;
        if (bh_power_get_status(&client, &st) != BH_PWR_OK) {
            return 2;
        }
        printf("Profile: active=%s requested=%s\n",
               bh_power_profile_name((bh_power_profile_t)st.active_profile),
               bh_power_profile_name((bh_power_profile_t)st.requested_profile));
    } else if (strcmp(cmd, "suspend-status") == 0) {
        bh_power_status_v1_t st;
        if (bh_power_get_status(&client, &st) != BH_PWR_OK) {
            return 2;
        }
        printf("Suspend: lifecycle=%s wake_locks=%u rejects=%u last_wake=%u\n",
               bh_power_lifecycle_name((bh_device_lifecycle_state_t)st.lifecycle_state),
               st.active_wake_locks, st.suspend_reject_count, st.last_wake_source);
    } else if (strcmp(cmd, "events") == 0) {
        bh_power_event_v1_t ev;
        uint32_t count = 0U;
        while (bh_power_poll_event(&client, &ev) == BH_PWR_OK) {
            printf("Event #%u: type=%u severity=%u arg0=%d arg1=%d source=%s\n",
                   ev.seq, ev.type, ev.severity, ev.arg0, ev.arg1,
                   bh_power_source_name((bh_pwr_data_source_t)ev.data_source));
            count++;
        }
        if (count == 0U) {
            printf("No pending power events.\n");
        }
    } else {
        print_usage();
        return 1;
    }

    return 0;
}
