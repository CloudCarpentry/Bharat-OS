#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "bharat_battery_v1.h"
#include "bharat_charger_v1.h"
#include "bharat_power_policy_v1.h"
#include "bharat_thermal_v1.h"
#include "power_backend.h"
#include "bharat_power_sdk.h"
#include "power_framework.h"
#include "simulation/sim_power_backend.h"
#include "power_backend_adapter.h"

static uint64_t g_test_clock_ns = 1000000000ULL;

static uint64_t test_clock_now(void *ctx) {
    (void)ctx;
    return g_test_clock_ns;
}

typedef struct test_ipc_ctx {
    bh_dev_pwr_service_t *svc;
    uint32_t pid;
} test_ipc_ctx_t;

static bh_pwr_status_t test_ipc_call(void *ctx,
                                     const bh_pwr_msg_header_t *req_hdr,
                                     const void *req_payload,
                                     uint32_t req_len,
                                     bh_pwr_msg_header_t *resp_hdr,
                                     void *resp_payload,
                                     uint32_t resp_cap,
                                     uint32_t *resp_len,
                                     uint32_t timeout_ms) {
    (void)timeout_ms;
    test_ipc_ctx_t *tx = (test_ipc_ctx_t *)ctx;
    return bh_dev_pwr_ipc_dispatch(tx->svc, tx->pid,
                                   req_hdr, req_payload, req_len,
                                   resp_hdr, resp_payload, resp_cap, resp_len);
}

static void setup_sim_service(bh_sim_power_state_t *sim,
                              bh_power_backend_t *backend,
                              bh_power_framework_t *fw,
                              bh_dev_pwr_service_t *svc) {
    g_test_clock_ns = 1000000000ULL;
    bh_sim_power_init(sim, test_clock_now, NULL);
    bh_sim_power_bind_backend(sim, backend);
    bh_pwr_fw_init(fw);
    assert(bh_pwr_fw_register(fw, backend) == BH_PWR_OK);
    assert(bh_pwr_fw_select(fw, "simulated-power") == BH_PWR_OK);
    assert(bh_pwr_fw_probe(fw) == BH_PWR_OK);
    bh_dev_pwr_service_init(svc, fw->active, NULL, NULL);
    assert(bh_dev_pwr_acl_grant(svc, 100U,
                                 BH_PWR_CAP_READ_TELEMETRY | BH_PWR_CAP_SET_PROFILE |
                                 BH_PWR_CAP_CHARGING_POLICY | BH_PWR_CAP_SUSPEND_CONTROL) == BH_PWR_OK);
    assert(bh_dev_pwr_acl_grant(svc, 200U, BH_PWR_CAP_READ_TELEMETRY) == BH_PWR_OK);
    assert(bh_dev_pwr_service_tick(svc, g_test_clock_ns) == BH_PWR_OK);
}

static void test_contracts_and_unsupported_pmics(void) {
    assert(sizeof(bh_pwr_msg_header_t) == 16U);
    assert(sizeof(bh_battery_info_v1_t) == 64U);
    assert(sizeof(bh_charger_info_v1_t) == 32U);
    assert(sizeof(bh_thermal_info_v1_t) == 88U);
    assert(sizeof(bh_power_status_v1_t) == 32U);
    assert(sizeof(bh_power_capabilities_v1_t) == 24U);
    assert(sizeof(bh_power_event_v1_t) == 24U);

    /* Physical PMIC stubs must fail closed */
    bh_power_framework_t fw;
    bh_pwr_fw_init(&fw);
    const bh_power_backend_t *axp = bh_pmic_get_unsupported_backend(BH_PMIC_FAMILY_AXP803);
    assert(axp != NULL);
    assert(bh_pwr_fw_register(&fw, axp) == BH_PWR_OK);
    assert(bh_pwr_fw_select(&fw, "axp803") == BH_PWR_OK);
    assert(bh_pwr_fw_probe(&fw) == BH_PWR_ERR_UNSUPPORTED);
    bh_battery_info_v1_t bat;
    assert(bh_pwr_fw_get_battery_info(&fw, &bat) == BH_PWR_ERR_UNAVAILABLE);

    printf("POWER_CONTRACT_PASS\n");
}

static void test_battery_simulator_scenarios(void) {
    bh_sim_power_state_t sim;
    bh_power_backend_t backend;
    bh_power_framework_t fw;
    bh_dev_pwr_service_t svc;
    setup_sim_service(&sim, &backend, &fw, &svc);

    bh_battery_info_v1_t bat;
    bh_charger_info_v1_t chg;
    bh_thermal_zone_reading_v1_t tr;

    /* 1. Battery absent -> unavailable */
    assert(bh_sim_power_set_battery_present(&sim, 0U) == BH_PWR_OK);
    assert(bh_pwr_fw_get_battery_info(&fw, &bat) == BH_PWR_OK);
    assert(bat.present == 0U);
    assert(bat.soc_validity == BH_PWR_VAL_UNSUPPORTED);
    assert(bat.data_source == BH_PWR_SRC_SIMULATED);

    /* Restore battery and test 2. Normal discharge */
    assert(bh_sim_power_set_battery_present(&sim, 1U) == BH_PWR_OK);
    assert(bh_sim_power_set_soc(&sim, 50U) == BH_PWR_OK);
    assert(bh_sim_power_step_discharge(&sim, 10U) == BH_PWR_OK);
    assert(bh_pwr_fw_get_battery_info(&fw, &bat) == BH_PWR_OK);
    assert(bat.soc_percent == 40U);
    assert(bat.charge_state == BH_BAT_STATE_DISCHARGING);

    /* 3. External power connected + 4. Charging + 5. Fully charged */
    assert(bh_sim_power_set_external_power(&sim, 1U, BH_CHARGER_TYPE_USB_PD) == BH_PWR_OK);
    assert(bh_sim_power_step_charge(&sim, 20U) == BH_PWR_OK);
    assert(bh_pwr_fw_get_battery_info(&fw, &bat) == BH_PWR_OK);
    assert(bat.external_power == 1U);
    assert(bat.soc_percent == 60U);
    assert(bat.charge_state == BH_BAT_STATE_CHARGING);

    assert(bh_sim_power_step_charge(&sim, 50U) == BH_PWR_OK);
    assert(bh_pwr_fw_get_battery_info(&fw, &bat) == BH_PWR_OK);
    assert(bat.soc_percent == 100U);
    assert(bat.charge_state == BH_BAT_STATE_FULL);

    /* 6. Low battery & 7. Critical battery */
    assert(bh_sim_power_set_external_power(&sim, 0U, BH_CHARGER_TYPE_NONE) == BH_PWR_OK);
    assert(bh_sim_power_set_soc(&sim, 12U) == BH_PWR_OK);
    assert(bh_dev_pwr_service_tick(&svc, g_test_clock_ns) == BH_PWR_OK);
    assert(svc.battery_mon.low_active == 1U);

    assert(bh_sim_power_set_soc(&sim, 4U) == BH_PWR_OK);
    assert(bh_dev_pwr_service_tick(&svc, g_test_clock_ns) == BH_PWR_OK);
    assert(svc.battery_mon.critical_active == 1U);
    assert(svc.state_sm.lifecycle_state == BH_DEV_STATE_PROTECTED);

    /* 8. Sensor disconnected & 9. Invalid sensor reading */
    assert(bh_sim_power_set_zone_disconnected(&sim, BH_THERMAL_ZONE_BATTERY, 1U) == BH_PWR_OK);
    assert(bh_pwr_fw_get_temperature(&fw, BH_THERMAL_ZONE_BATTERY, &tr) == BH_PWR_OK);
    assert(tr.validity == BH_PWR_VAL_UNKNOWN);
    assert(bh_sim_power_set_zone_temp(&sim, BH_THERMAL_ZONE_BATTERY, 999999) == BH_PWR_ERR_INVALID_ARG);
    assert(bh_sim_power_set_zone_disconnected(&sim, BH_THERMAL_ZONE_BATTERY, 0U) == BH_PWR_OK);

    /* 10. Stale telemetry detection via monotonic clock */
    assert(bh_battery_monitor_poll(&svc.battery_mon, &backend, &svc.events, g_test_clock_ns + 60000000000ULL, &bat) == BH_PWR_OK);
    assert(bat.soc_validity == BH_PWR_VAL_STALE);
    assert(bat.time_est_validity == BH_PWR_VAL_STALE);

    /* 11. Backend failure -> safe unavailable state */
    assert(bh_sim_power_set_backend_failed(&sim, 1U) == BH_PWR_OK);
    assert(bh_pwr_fw_get_battery_info(&fw, &bat) == BH_PWR_ERR_UNAVAILABLE);
    assert(bh_pwr_fw_get_charger_info(&fw, &chg) == BH_PWR_ERR_UNAVAILABLE);

    printf("BATTERY_SIM_PASS\n");
}

static void test_charger_policy(void) {
    bh_sim_power_state_t sim;
    bh_power_backend_t backend;
    bh_power_framework_t fw;
    bh_dev_pwr_service_t svc;
    setup_sim_service(&sim, &backend, &fw, &svc);

    assert(bh_sim_power_set_external_power(&sim, 1U, BH_CHARGER_TYPE_USB_PD) == BH_PWR_OK);
    bh_charging_policy_req_v1_t req = { .enable_charging = 1U, .charge_limit_pct = 80U, .max_current_ua = 1500000U };
    assert(bh_charging_policy_apply(&svc.charging_pol, &backend, &req) == BH_PWR_OK);

    bh_charger_info_v1_t chg;
    assert(bh_charging_policy_poll(&svc.charging_pol, &backend, &svc.events, g_test_clock_ns, &chg) == BH_PWR_OK);
    assert(chg.charge_limit_pct == 80U);
    assert(chg.requested_current_ua == 1500000U);

    /* Invalid limit rejected */
    req.charge_limit_pct = 10U;
    assert(bh_charging_policy_apply(&svc.charging_pol, &backend, &req) == BH_PWR_ERR_INVALID_ARG);

    /* Charger fault inhibits charging */
    assert(bh_sim_power_set_charger_fault(&sim, BH_CHARGER_FAULT_OVERVOLTAGE) == BH_PWR_OK);
    assert(bh_charging_policy_poll(&svc.charging_pol, &backend, &svc.events, g_test_clock_ns, &chg) == BH_PWR_OK);
    assert(chg.fault == BH_CHARGER_FAULT_OVERVOLTAGE);
    assert(chg.charging_enabled == 0U);

    printf("CHARGER_POLICY_PASS\n");
}

static void test_thermal_policy_and_hysteresis(void) {
    bh_sim_power_state_t sim;
    bh_power_backend_t backend;
    bh_power_framework_t fw;
    bh_dev_pwr_service_t svc;
    setup_sim_service(&sim, &backend, &fw, &svc);

    bh_thermal_info_v1_t therm;
    /* Over-temperature on CPU -> HOT */
    assert(bh_sim_power_set_zone_temp(&sim, BH_THERMAL_ZONE_CPU, 62000) == BH_PWR_OK);
    assert(bh_dev_pwr_service_tick(&svc, g_test_clock_ns) == BH_PWR_OK);
    therm = svc.thermal_svc.last_info;
    assert(therm.overall_severity == BH_THERMAL_SEV_HOT);
    assert((therm.active_mitigations & BH_THERM_ACT_LIMIT_PERF) != 0U);
    assert((therm.active_mitigations & BH_THERM_ACT_LIMIT_CHARGING) != 0U);
    assert(svc.state_sm.active_profile == BH_PWR_PROFILE_THERMAL_LIMITED);

    /* Hysteresis: 58.5C is within 3C hysteresis of 60C hot trip -> stays HOT */
    assert(bh_sim_power_set_zone_temp(&sim, BH_THERMAL_ZONE_CPU, 58500) == BH_PWR_OK);
    assert(bh_dev_pwr_service_tick(&svc, g_test_clock_ns) == BH_PWR_OK);
    assert(svc.thermal_svc.last_info.overall_severity == BH_THERMAL_SEV_HOT);

    /* Controlled recovery below hysteresis (35C) -> NORMAL */
    assert(bh_sim_power_set_zone_temp(&sim, BH_THERMAL_ZONE_CPU, 35000) == BH_PWR_OK);
    assert(bh_dev_pwr_service_tick(&svc, g_test_clock_ns) == BH_PWR_OK);
    assert(svc.thermal_svc.last_info.overall_severity == BH_THERMAL_SEV_NORMAL);
    assert(svc.state_sm.active_profile == BH_PWR_PROFILE_BALANCED);

    printf("THERMAL_POLICY_PASS\n");
}

static void test_power_state_and_suspend_policy(void) {
    bh_sim_power_state_t sim;
    bh_power_backend_t backend;
    bh_power_framework_t fw;
    bh_dev_pwr_service_t svc;
    setup_sim_service(&sim, &backend, &fw, &svc);

    /* Profile switching */
    assert(bh_power_state_set_profile(&svc.state_sm, BH_PWR_PROFILE_BATTERY_SAVER,
                                      &svc.events, BH_PWR_SRC_SIMULATED, g_test_clock_ns) == BH_PWR_OK);
    assert(svc.state_sm.active_profile == BH_PWR_PROFILE_BATTERY_SAVER);

    /* ScreenDimmed -> ScreenOff (distinct from Suspended!) */
    assert(bh_power_state_request_lifecycle(&svc.state_sm, &backend, BH_DEV_STATE_SCREEN_DIMMED,
                                            &svc.events, BH_PWR_SRC_SIMULATED, g_test_clock_ns) == BH_PWR_OK);
    assert(bh_power_state_request_lifecycle(&svc.state_sm, &backend, BH_DEV_STATE_SCREEN_OFF,
                                            &svc.events, BH_PWR_SRC_SIMULATED, g_test_clock_ns) == BH_PWR_OK);
    assert(svc.state_sm.lifecycle_state == BH_DEV_STATE_SCREEN_OFF);

    /* Wake lock inhibits suspend */
    assert(bh_power_state_acquire_wake_lock(&svc.state_sm, 1U) == BH_PWR_OK);
    assert(bh_power_state_request_lifecycle(&svc.state_sm, &backend, BH_DEV_STATE_SUSPENDED,
                                            &svc.events, BH_PWR_SRC_SIMULATED, g_test_clock_ns) == BH_PWR_ERR_REJECTED);
    assert(svc.state_sm.lifecycle_state == BH_DEV_STATE_SCREEN_OFF);
    assert(bh_power_state_release_wake_lock(&svc.state_sm, 1U) == BH_PWR_OK);

    /* Unsupported suspend -> fails and rolls back to ScreenOff */
    assert(bh_sim_power_set_suspend_supported(&sim, 0U) == BH_PWR_OK);
    assert(bh_power_state_request_lifecycle(&svc.state_sm, &backend, BH_DEV_STATE_SUSPENDED,
                                            &svc.events, BH_PWR_SRC_SIMULATED, g_test_clock_ns) == BH_PWR_ERR_UNSUPPORTED);
    assert(svc.state_sm.lifecycle_state == BH_DEV_STATE_SCREEN_OFF);

    /* Supported suspend -> Suspended -> Wake via RTC timer -> Active */
    assert(bh_sim_power_set_suspend_supported(&sim, 1U) == BH_PWR_OK);
    assert(bh_power_state_request_lifecycle(&svc.state_sm, &backend, BH_DEV_STATE_SUSPENDED,
                                            &svc.events, BH_PWR_SRC_SIMULATED, g_test_clock_ns) == BH_PWR_OK);
    assert(svc.state_sm.lifecycle_state == BH_DEV_STATE_SUSPENDED);
    assert(bh_power_state_signal_wake(&svc.state_sm, &backend, BH_WAKE_SRC_RTC_TIMER,
                                      &svc.events, BH_PWR_SRC_SIMULATED, g_test_clock_ns) == BH_PWR_OK);
    assert(svc.state_sm.lifecycle_state == BH_DEV_STATE_ACTIVE);
    assert(svc.state_sm.last_wake_source == BH_WAKE_SRC_RTC_TIMER);

    printf("POWER_STATE_PASS\n");
    printf("SUSPEND_POLICY_PASS\n");
}

static void test_security_and_sdk(void) {
    bh_sim_power_state_t sim;
    bh_power_backend_t backend;
    bh_power_framework_t fw;
    bh_dev_pwr_service_t svc;
    setup_sim_service(&sim, &backend, &fw, &svc);

    /* Read-only client (pid 200) can read battery, cannot set profile or charging policy */
    test_ipc_ctx_t ro_tx = { .svc = &svc, .pid = 200U };
    bh_power_client_t ro_client;
    bh_power_client_init(&ro_client, test_ipc_call, &ro_tx, 1000U);

    bh_battery_info_v1_t bat;
    assert(bh_power_get_battery_info(&ro_client, &bat) == BH_PWR_OK);
    assert(bh_power_set_profile(&ro_client, BH_PWR_PROFILE_PERFORMANCE) == BH_PWR_ERR_UNAUTHORIZED);
    bh_charging_policy_req_v1_t chg_req = { .enable_charging = 0U, .charge_limit_pct = 80U, .max_current_ua = 1000000U };
    assert(bh_power_set_charging_policy(&ro_client, &chg_req) == BH_PWR_ERR_UNAUTHORIZED);

    /* Unknown pid (999) rejected on all ops */
    test_ipc_ctx_t bad_tx = { .svc = &svc, .pid = 999U };
    bh_power_client_t bad_client;
    bh_power_client_init(&bad_client, test_ipc_call, &bad_tx, 1000U);
    assert(bh_power_get_battery_info(&bad_client, &bat) == BH_PWR_ERR_UNAUTHORIZED);

    /* Malformed header rejected */
    bh_pwr_msg_header_t bad_hdr = { .abi_version = 99U, .opcode = BH_PWR_OP_GET_BATTERY_INFO, .seq = 1U, .payload_len = 0U, .status = 0 };
    bh_pwr_msg_header_t resp_hdr;
    uint32_t resp_len = 0U;
    assert(bh_dev_pwr_ipc_dispatch(&svc, 100U, &bad_hdr, NULL, 0U, &resp_hdr, &bat, sizeof(bat), &resp_len) == BH_PWR_ERR_MALFORMED);

    printf("POWER_SECURITY_PASS\n");

    /* Full privileged SDK flow (pid 100) */
    test_ipc_ctx_t priv_tx = { .svc = &svc, .pid = 100U };
    bh_power_client_t sdk;
    bh_power_client_init(&sdk, test_ipc_call, &priv_tx, 1000U);

    bh_power_capabilities_v1_t caps;
    bh_power_status_v1_t st;
    bh_thermal_info_v1_t therm;
    assert(bh_power_get_capabilities(&sdk, &caps) == BH_PWR_OK);
    assert(caps.physical_pmic_present == 0U);
    assert(caps.data_source == BH_PWR_SRC_SIMULATED);
    assert(bh_power_set_profile(&sdk, BH_PWR_PROFILE_ULTRA_SAVER) == BH_PWR_OK);
    assert(bh_power_get_status(&sdk, &st) == BH_PWR_OK);
    assert(st.active_profile == BH_PWR_PROFILE_ULTRA_SAVER);
    assert(bh_power_get_thermal_info(&sdk, &therm) == BH_PWR_OK);
    assert(therm.zone_count == BH_THERMAL_MAX_ZONES);

    printf("POWER_SDK_PASS\n");
}

int main(void) {
    test_contracts_and_unsupported_pmics();
    test_battery_simulator_scenarios();
    test_charger_policy();
    test_thermal_policy_and_hysteresis();
    test_power_state_and_suspend_policy();
    test_security_and_sdk();
    printf("WP004_POWER_ALL_TESTS: PASS\n");
    return 0;
}
