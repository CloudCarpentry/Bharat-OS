#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "telephony_service_ipc.h"
#include "bharat_mobile_sdk.h"
#include "mobile_shell.h"
#include "phone_app.h"
#include "messages_app.h"
#include "contacts_app.h"
#include "connectivity_app.h"

typedef struct {
    bh_tel_server_t *srv;
    uint64_t kernel_sender_pid;
} test_ipc_chan_t;

static uint64_t g_clock_ms = 5000ULL;

static uint64_t mock_clock_ms(void *ctx) {
    (void)ctx;
    return g_clock_ms;
}

static bh_tel_status_t authenticated_ipc_call(void *ctx,
                                              const bh_tel_msg_header_t *req_hdr,
                                              const void *req_payload,
                                              uint32_t req_len,
                                              bh_tel_msg_header_t *resp_hdr,
                                              void *resp_payload,
                                              uint32_t resp_cap,
                                              uint32_t *resp_len,
                                              uint32_t timeout_ms) {
    (void)timeout_ms;
    test_ipc_chan_t *ch = (test_ipc_chan_t *)ctx;
    return bh_tel_server_handle_request(
        ch->srv, ch->kernel_sender_pid,
        req_hdr, req_payload, req_len,
        resp_hdr, resp_payload, resp_cap, resp_len
    );
}

static void test_authenticated_ipc_bounds_and_restart(void) {
    bh_tel_server_t srv;
    assert(bh_tel_server_init(&srv, mock_clock_ms, NULL) == BH_TEL_OK);
    bh_sim_cell_set_sim(&srv.sim, BH_SIM_STATE_READY, "1234");
    bh_sim_cell_set_network(&srv.sim, BH_REG_STATE_HOME, BH_RAT_NR_5G, 404U, 10U, "Bharat5G");

    /* Client PID 200 has READ_STATE only; client PID 201 has full mobile caps */
    assert(bh_tel_server_grant_client(&srv, 200ULL, BH_TEL_CAP_READ_STATE) == BH_TEL_OK);
    assert(bh_tel_server_grant_client(&srv, 201ULL,
        BH_TEL_CAP_READ_STATE | BH_TEL_CAP_CALL_CONTROL | BH_TEL_CAP_SMS_SEND |
        BH_TEL_CAP_SMS_READ | BH_TEL_CAP_DATA_CONTROL | BH_TEL_CAP_RADIO_POWER) == BH_TEL_OK);

    test_ipc_chan_t ch_ro = {&srv, 200ULL};
    test_ipc_chan_t ch_rw = {&srv, 201ULL};
    bh_mobile_client_t sdk_ro, sdk_rw;
    bh_mobile_client_init(&sdk_ro, authenticated_ipc_call, &ch_ro, 1000U);
    bh_mobile_client_init(&sdk_rw, authenticated_ipc_call, &ch_rw, 1000U);

    /* Read-only client cannot dial even if it tries */
    bh_call_info_t call;
    assert(bh_mobile_dial(&sdk_ro, "+911234", &call) == BH_TEL_ERR_UNAUTHORIZED);

    /* Untrusted flags in header cannot escalate privileges */
    bh_tel_msg_header_t req = {BH_TELEPHONY_ABI_VERSION, BH_TEL_OP_DIAL_CALL, 4U, 1U, 0, 0xFFFFFFFFU};
    bh_tel_msg_header_t resp;
    uint32_t rlen = 0U;
    uint8_t buf[64];
    assert(bh_tel_server_handle_request(&srv, 200ULL, &req, "1234", 4U, &resp, buf, sizeof(buf), &rlen) == BH_TEL_ERR_UNAUTHORIZED);

    /* Response buffer too small rejected cleanly */
    bh_tel_msg_header_t r2 = {BH_TELEPHONY_ABI_VERSION, BH_TEL_OP_GET_MODEM_INFO, 0U, 2U, 0, 0U};
    assert(bh_tel_server_handle_request(&srv, 201ULL, &r2, NULL, 0U, &resp, buf, 4U, &rlen) == BH_TEL_ERR_INVALID_ARG);

    /* Service restart */
    assert(bh_mobile_dial(&sdk_rw, "+919876543210", &call) == BH_TEL_OK);
    assert(bh_mobile_restart_modem(&sdk_rw) == BH_TEL_OK);
    assert(bh_mobile_get_call_state(&sdk_rw, &call) == BH_TEL_OK);
    assert(call.state == BH_CALL_STATE_IDLE);
}

static void test_shell_layouts_themes_anku_and_unavailable_provider(void) {
    bh_mobile_shell_t sh;

    /* Small and large portrait display sizes -> BH_LAYOUT_PHONE */
    bh_mobile_shell_init(&sh, 360U, 640U, BH_MOBILE_THEME_DARK);
    assert(sh.layout.kind == BH_LAYOUT_PHONE);
    assert(sh.bottom_nav_visible == 1U);
    assert(strcmp(bh_mobile_anku_asset_id(bh_mobile_anku_pose(&sh)), "anku_booting") == 0);

    bh_mobile_shell_resize(&sh, 480U, 800U);
    assert(sh.layout.kind == BH_LAYOUT_PHONE);
    bh_mobile_shell_resize(&sh, 720U, 1280U);
    assert(sh.layout.kind == BH_LAYOUT_PHONE);

    /* Unavailable provider -> Not available + anku_recovery */
    bh_mobile_shell_refresh_status(&sh, NULL);
    assert(strcmp(sh.status.connectivity_text, "Not available") == 0);
    assert(strcmp(sh.status.battery_text, "Not available") == 0);
    assert(strcmp(bh_mobile_anku_asset_id(bh_mobile_anku_pose(&sh)), "anku_recovery") == 0);

    /* Theme selection + monochrome Anku */
    bh_mobile_shell_set_theme(&sh, BH_MOBILE_THEME_LIGHT);
    assert(bh_mobile_theme_palette(sh.theme).bg_hex == 0xF4F6FAU);
    bh_mobile_shell_set_theme(&sh, BH_MOBILE_THEME_HIGH_CONTRAST);
    assert(bh_mobile_theme_palette(sh.theme).bg_hex == 0x000000U);
    bh_mobile_shell_set_theme(&sh, BH_MOBILE_THEME_MONOCHROME);
    assert(strcmp(bh_mobile_anku_asset_id(bh_mobile_anku_pose(&sh)), "anku_monochrome") == 0);

    /* Navigation Home / Back */
    bh_mobile_shell_open_surface(&sh, BH_MOBILE_SURFACE_PHONE);
    assert(sh.active_surface == BH_MOBILE_SURFACE_PHONE);
    bh_mobile_shell_nav_back(&sh);
    assert(sh.active_surface == BH_MOBILE_SURFACE_LAUNCHER);
    bh_mobile_shell_open_surface(&sh, BH_MOBILE_SURFACE_MESSAGES);
    bh_mobile_shell_nav_home(&sh);
    assert(sh.active_surface == BH_MOBILE_SURFACE_LAUNCHER);

    bh_mobile_shell_destroy(&sh);
    assert(sh.initialized == 0U);
}

static void test_end_to_end_multi_client_apps(void) {
    bh_tel_server_t srv;
    assert(bh_tel_server_init(&srv, mock_clock_ms, NULL) == BH_TEL_OK);
    bh_sim_cell_set_sim(&srv.sim, BH_SIM_STATE_READY, "1234");
    bh_sim_cell_set_network(&srv.sim, BH_REG_STATE_HOME, BH_RAT_LTE, 404U, 45U, "BharatLTE");
    bh_sim_cell_set_signal(&srv.sim, -72, -92, 16, 4U);

    const uint32_t app_caps = BH_TEL_CAP_READ_STATE | BH_TEL_CAP_CALL_CONTROL |
                              BH_TEL_CAP_SMS_SEND | BH_TEL_CAP_SMS_READ |
                              BH_TEL_CAP_DATA_CONTROL | BH_TEL_CAP_RADIO_POWER;
    assert(bh_tel_server_grant_client(&srv, 301ULL, app_caps) == BH_TEL_OK);
    assert(bh_tel_server_grant_client(&srv, 302ULL, app_caps) == BH_TEL_OK);
    assert(bh_tel_server_grant_client(&srv, 303ULL, app_caps) == BH_TEL_OK);

    test_ipc_chan_t ch1 = {&srv, 301ULL}, ch2 = {&srv, 302ULL}, ch3 = {&srv, 303ULL};
    bh_mobile_client_t sdk_phone, sdk_msg, sdk_conn;
    bh_mobile_client_init(&sdk_phone, authenticated_ipc_call, &ch1, 1000U);
    bh_mobile_client_init(&sdk_msg, authenticated_ipc_call, &ch2, 1000U);
    bh_mobile_client_init(&sdk_conn, authenticated_ipc_call, &ch3, 1000U);

    bh_mobile_shell_t sh;
    bh_mobile_shell_init(&sh, 480U, 800U, BH_MOBILE_THEME_DARK);
    bh_mobile_shell_refresh_status(&sh, &sdk_conn);
    assert(sh.lifecycle == BH_MOBILE_LIFECYCLE_READY);
    assert(strcmp(bh_mobile_anku_asset_id(bh_mobile_anku_pose(&sh)), "anku_ready") == 0);
    assert(sh.status.signal_known == 1U);
    assert(sh.status.signal_bars == 4U);

    bh_phone_app_t phone;
    bh_messages_app_t messages;
    bh_contacts_app_t contacts;
    bh_connectivity_app_t conn;
    bh_phone_app_init(&phone, &sdk_phone);
    bh_messages_app_init(&messages, &sdk_msg);
    bh_contacts_app_init(&contacts);
    bh_connectivity_app_init(&conn, &sdk_conn);

    /* Contacts -> Dialer simulated call */
    contacts.selected_index = 2U;
    assert(bh_contacts_app_call_selected(&contacts, &phone) == BH_TEL_OK);
    assert(phone.active_call.state == BH_CALL_STATE_DIALING);
    assert(bh_phone_app_hangup(&phone) == BH_TEL_OK);

    /* Incoming simulated call -> GUI Phone app */
    assert(bh_sim_cell_inject_incoming_call(&srv.sim, "+9111223344") == BH_TEL_OK);
    assert(bh_phone_app_refresh(&phone) == BH_TEL_OK);
    assert(phone.active_call.state == BH_CALL_STATE_RINGING);
    assert(bh_phone_app_answer(&phone) == BH_TEL_OK);
    assert(phone.active_call.state == BH_CALL_STATE_ACTIVE);
    assert(bh_phone_app_hangup(&phone) == BH_TEL_OK);

    /* Incoming simulated SMS -> GUI Messages app */
    assert(bh_sim_cell_inject_incoming_sms(&srv.sim, "+9111223344", "OTP 4242 [SIM]") == BH_TEL_OK);
    assert(bh_messages_app_poll_incoming(&messages) == BH_TEL_OK);
    assert(messages.count == 1U);
    assert(messages.has_unread_notification == 1U);
    assert(messages.persistent_storage_supported == 0U);

    /* Connectivity settings: Wi-Fi/BT/GPS unsupported; Airplane mode affects Phone & Shell */
    assert(bh_connectivity_app_refresh(&conn) == BH_TEL_OK);
    assert(conn.wifi_supported == 0U && conn.bluetooth_supported == 0U && conn.gps_supported == 0U);
    assert(bh_connectivity_app_set_airplane(&conn, 1U) == BH_TEL_OK);
    bh_mobile_shell_refresh_status(&sh, &sdk_conn);
    assert(sh.status.airplane_mode == 1U);
    assert(bh_phone_app_dial(&phone) == BH_TEL_ERR_AIRPLANE_MODE);

    /* Clean teardown */
    bh_phone_app_destroy(&phone);
    bh_messages_app_destroy(&messages);
    bh_contacts_app_destroy(&contacts);
    bh_connectivity_app_destroy(&conn);
    bh_mobile_shell_destroy(&sh);
}

int main(void) {
    test_authenticated_ipc_bounds_and_restart();
    test_shell_layouts_themes_anku_and_unavailable_provider();
    test_end_to_end_multi_client_apps();
    printf("MOBILE_EXPERIENCE_TESTS: ALL_PASSED\n");
    return 0;
}
