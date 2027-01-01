/* SPDX-License-Identifier: MIT */
#include "mobile_ui.h"
#include "bharat/ui/components.h"
#include "bharat/ui/images.h"
#include "bharat_mobile_native_ipc.h"
#include "bharat_power_native_ipc.h"

#include <string.h>

#define MAX_HISTORY 8U
#define MAX_SMS_LOG 6U
#define MAX_CONTACTS 6U

typedef struct mobile_sms_entry {
    char peer[BH_TEL_MAX_NUMBER_LEN];
    char text[64];
    uint8_t outgoing;
} mobile_sms_entry_t;

typedef struct mobile_contact_entry {
    char name[24];
    char number[BH_TEL_MAX_NUMBER_LEN];
} mobile_contact_entry_t;

static struct {
    bh_mobile_native_transport_t tel_tx;
    bh_power_native_transport_t pwr_tx;
    bh_mobile_client_t default_tel;
    bh_power_client_t default_pwr;
    bh_mobile_client_t *tel;
    bh_power_client_t *pwr;

    bh_mobile_ui_view_t view;
    bh_mobile_ui_view_t history[MAX_HISTORY];
    uint32_t history_count;

    lv_obj_t *root;
    lv_group_t *nav_group;

    /* Phone state */
    char dial_buf[BH_TEL_MAX_NUMBER_LEN];
    char tel_status_msg[64];

    /* Messages state (session-only) */
    char msg_peer[BH_TEL_MAX_NUMBER_LEN];
    char msg_draft[64];
    mobile_sms_entry_t sms_log[MAX_SMS_LOG];
    uint32_t sms_count;

    /* Contacts state (sample + session) */
    mobile_contact_entry_t contacts[MAX_CONTACTS];
    uint32_t contact_count;

    /* Cached service telemetry */
    bh_sim_status_t sim_st;
    bh_reg_status_t reg_st;
    bh_signal_quality_t sig_st;
    bh_call_info_t call_st;
    bh_data_session_t data_st;
    bh_modem_info_t modem_st;
    uint8_t tel_ok;

    bh_battery_info_v1_t bat_st;
    bh_power_status_v1_t pwr_st;
    bh_thermal_info_v1_t therm_st;
    bh_power_event_v1_t last_pwr_event;
    uint8_t has_pwr_event;
    char pwr_status_msg[64];
    uint8_t pwr_ok;
} g_mob;

static const char *view_name(bh_mobile_ui_view_t v) {
    switch (v) {
        case BH_MOB_VIEW_LOCK: return "lock";
        case BH_MOB_VIEW_HOME: return "home";
        case BH_MOB_VIEW_PHONE: return "phone";
        case BH_MOB_VIEW_MESSAGES: return "messages";
        case BH_MOB_VIEW_CONTACTS: return "contacts";
        case BH_MOB_VIEW_CONNECTIVITY: return "connectivity";
        case BH_MOB_VIEW_POWER: return "power";
        case BH_MOB_VIEW_SYSINFO: return "sysinfo";
        case BH_MOB_VIEW_QUICK_SETTINGS: return "quick_settings";
        case BH_MOB_VIEW_NOTIFICATIONS: return "notifications";
        default: return "unknown";
    }
}

static void init_defaults(void) {
    if (g_mob.contact_count == 0U) {
        g_mob.contact_count = 3U;
        lv_strlcpy(g_mob.contacts[0].name, "Anku Support", sizeof(g_mob.contacts[0].name));
        lv_strlcpy(g_mob.contacts[0].number, "5550101", sizeof(g_mob.contacts[0].number));
        lv_strlcpy(g_mob.contacts[1].name, "Echo Test", sizeof(g_mob.contacts[1].name));
        lv_strlcpy(g_mob.contacts[1].number, "5550100", sizeof(g_mob.contacts[1].number));
        lv_strlcpy(g_mob.contacts[2].name, "Sim Lab", sizeof(g_mob.contacts[2].name));
        lv_strlcpy(g_mob.contacts[2].number, "112", sizeof(g_mob.contacts[2].number));
        lv_strlcpy(g_mob.msg_peer, "5550101", sizeof(g_mob.msg_peer));
        lv_strlcpy(g_mob.msg_draft, "Hello Bharat-OS", sizeof(g_mob.msg_draft));
    }
}

void bh_mobile_ui_init_clients(bh_mobile_client_t *tel_client, bh_power_client_t *pwr_client) {
    init_defaults();
    if (tel_client) {
        g_mob.tel = tel_client;
    } else {
        bh_mobile_native_transport_init(&g_mob.tel_tx);
        bh_mobile_client_init(&g_mob.default_tel, bh_mobile_native_ipc_call, &g_mob.tel_tx, 500U);
        g_mob.tel = &g_mob.default_tel;
    }
    if (pwr_client) {
        g_mob.pwr = pwr_client;
    } else {
        bh_power_native_transport_init(&g_mob.pwr_tx);
        bh_power_client_init(&g_mob.default_pwr, bh_power_native_ipc_call, &g_mob.pwr_tx, 500U);
        g_mob.pwr = &g_mob.default_pwr;
    }
    g_mob.view = BH_MOB_VIEW_HOME;
    bharat_lvgl_log("[mobile-ui] ready\n");
}

static void poll_services(void) {
    if (!g_mob.tel || !g_mob.pwr) {
        bh_mobile_ui_init_clients(NULL, NULL);
    }
    g_mob.tel_ok = (bh_mobile_get_modem_info(g_mob.tel, &g_mob.modem_st) == BH_TEL_OK) ? 1U : 0U;
    if (g_mob.tel_ok) {
        (void)bh_mobile_get_sim_status(g_mob.tel, &g_mob.sim_st);
        (void)bh_mobile_get_reg_status(g_mob.tel, &g_mob.reg_st);
        (void)bh_mobile_get_signal(g_mob.tel, &g_mob.sig_st);
        (void)bh_mobile_get_call_state(g_mob.tel, &g_mob.call_st);
        (void)bh_mobile_get_data_session(g_mob.tel, &g_mob.data_st);
    } else {
        memset(&g_mob.sim_st, 0, sizeof(g_mob.sim_st));
        memset(&g_mob.reg_st, 0, sizeof(g_mob.reg_st));
        memset(&g_mob.sig_st, 0, sizeof(g_mob.sig_st));
        memset(&g_mob.call_st, 0, sizeof(g_mob.call_st));
        memset(&g_mob.data_st, 0, sizeof(g_mob.data_st));
    }
    g_mob.pwr_ok = (bh_power_get_battery_info(g_mob.pwr, &g_mob.bat_st) == BH_PWR_OK) ? 1U : 0U;
    if (g_mob.pwr_ok) {
        (void)bh_power_get_status(g_mob.pwr, &g_mob.pwr_st);
        (void)bh_power_get_thermal_info(g_mob.pwr, &g_mob.therm_st);
        bh_power_event_v1_t ev;
        if (bh_power_poll_event(g_mob.pwr, &ev) == BH_PWR_OK) {
            g_mob.last_pwr_event = ev;
            g_mob.has_pwr_event = 1U;
        }
    } else {
        memset(&g_mob.bat_st, 0, sizeof(g_mob.bat_st));
        memset(&g_mob.pwr_st, 0, sizeof(g_mob.pwr_st));
        memset(&g_mob.therm_st, 0, sizeof(g_mob.therm_st));
    }
    bharat_lvgl_log("[mobile-ui] telephony=%s power=%s\n",
                    g_mob.tel_ok ? "ok" : "unavailable",
                    g_mob.pwr_ok ? "ok" : "unavailable");
}

static void render_current(void) {
    if (g_mob.root) {
        bh_mobile_ui_render(g_mob.root, g_mob.nav_group);
    }
}

void bh_mobile_ui_navigate(bh_mobile_ui_view_t view) {
    if ((uint32_t)view >= BH_MOB_VIEW_COUNT) {
        return;
    }
    if (view == g_mob.view) {
        return;
    }
    if (view == BH_MOB_VIEW_HOME) {
        g_mob.history_count = 0U;
    } else {
        if (g_mob.history_count >= MAX_HISTORY) {
            for (uint32_t i = 1U; i < MAX_HISTORY; ++i) {
                g_mob.history[i - 1U] = g_mob.history[i];
            }
            g_mob.history_count--;
        }
        g_mob.history[g_mob.history_count++] = g_mob.view;
    }
    g_mob.view = view;
    bharat_lvgl_log("[mobile-ui] view=%s\n", view_name(view));
    bharat_lvgl_log("[gui] screen=%u\n", (unsigned)view);
    render_current();
}

void bh_mobile_ui_back(void) {
    if (g_mob.history_count > 0U) {
        g_mob.view = g_mob.history[--g_mob.history_count];
    } else {
        g_mob.view = BH_MOB_VIEW_HOME;
    }
    bharat_lvgl_log("[mobile-ui] view=%s\n", view_name(g_mob.view));
    render_current();
}

bh_mobile_ui_view_t bh_mobile_ui_current_view(void) {
    return g_mob.view;
}

/* ---- LVGL Event Handlers ---- */

static void on_nav_click(lv_event_t *e) {
    bh_mobile_ui_navigate((bh_mobile_ui_view_t)(uintptr_t)lv_event_get_user_data(e));
}

static void on_back_click(lv_event_t *e) {
    (void)e;
    bh_mobile_ui_back();
}

static void on_home_click(lv_event_t *e) {
    (void)e;
    bh_mobile_ui_navigate(BH_MOB_VIEW_HOME);
}

static void on_dial_digit(lv_event_t *e) {
    const char ch = (char)(uintptr_t)lv_event_get_user_data(e);
    size_t len = strlen(g_mob.dial_buf);
    if (ch == '<') {
        if (len > 0U) {
            g_mob.dial_buf[len - 1U] = '\0';
        }
    } else if (len + 1U < sizeof(g_mob.dial_buf)) {
        g_mob.dial_buf[len] = ch;
        g_mob.dial_buf[len + 1U] = '\0';
    }
    render_current();
}

static void on_call_action(lv_event_t *e) {
    const int action = (int)(uintptr_t)lv_event_get_user_data(e);
    bh_call_info_t out;
    bh_tel_status_t st = BH_TEL_ERR_MODEM_DOWN;
    if (action == 0) {
        if (g_mob.dial_buf[0] == '\0') {
            lv_strlcpy(g_mob.tel_status_msg, "Enter a number first", sizeof(g_mob.tel_status_msg));
            render_current();
            return;
        }
        st = bh_mobile_dial(g_mob.tel, g_mob.dial_buf, &out);
    } else if (action == 1) {
        st = bh_mobile_answer(g_mob.tel, &out);
    } else {
        st = bh_mobile_hangup(g_mob.tel, &out);
    }
    (void)lv_snprintf(g_mob.tel_status_msg, sizeof(g_mob.tel_status_msg),
                      st == BH_TEL_OK ? "Call action OK (simulated)" : "Call err=%d", (int)st);
    render_current();
}

static void on_sms_send(lv_event_t *e) {
    (void)e;
    bh_sms_message_t out;
    bh_tel_status_t st = bh_mobile_send_sms(g_mob.tel, g_mob.msg_peer, g_mob.msg_draft, &out);
    if (st == BH_TEL_OK && g_mob.sms_count < MAX_SMS_LOG) {
        mobile_sms_entry_t *ent = &g_mob.sms_log[g_mob.sms_count++];
        lv_strlcpy(ent->peer, g_mob.msg_peer, sizeof(ent->peer));
        lv_strlcpy(ent->text, g_mob.msg_draft, sizeof(ent->text));
        ent->outgoing = 1U;
    }
    (void)lv_snprintf(g_mob.tel_status_msg, sizeof(g_mob.tel_status_msg),
                      st == BH_TEL_OK ? "SMS sent (session)" : "SMS send err=%d", (int)st);
    render_current();
}

static void on_sms_recv(lv_event_t *e) {
    (void)e;
    bh_sms_message_t in;
    bh_tel_status_t st = bh_mobile_recv_sms(g_mob.tel, &in);
    if (st == BH_TEL_OK && g_mob.sms_count < MAX_SMS_LOG) {
        mobile_sms_entry_t *ent = &g_mob.sms_log[g_mob.sms_count++];
        lv_strlcpy(ent->peer, in.peer_number, sizeof(ent->peer));
        lv_strlcpy(ent->text, in.text, sizeof(ent->text));
        ent->outgoing = 0U;
        lv_strlcpy(g_mob.tel_status_msg, "SMS received (simulated)", sizeof(g_mob.tel_status_msg));
    } else {
        (void)lv_snprintf(g_mob.tel_status_msg, sizeof(g_mob.tel_status_msg),
                          st == BH_TEL_OK ? "Inbox full" : "Inbox empty/err=%d", (int)st);
    }
    render_current();
}

static void on_contact_call(lv_event_t *e) {
    const uint32_t idx = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx < g_mob.contact_count) {
        lv_strlcpy(g_mob.dial_buf, g_mob.contacts[idx].number, sizeof(g_mob.dial_buf));
        bh_mobile_ui_navigate(BH_MOB_VIEW_PHONE);
    }
}

static void on_contact_msg(lv_event_t *e) {
    const uint32_t idx = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx < g_mob.contact_count) {
        lv_strlcpy(g_mob.msg_peer, g_mob.contacts[idx].number, sizeof(g_mob.msg_peer));
        bh_mobile_ui_navigate(BH_MOB_VIEW_MESSAGES);
    }
}

static void on_toggle_airplane(lv_event_t *e) {
    (void)e;
    uint8_t next = g_mob.modem_st.airplane_mode ? 0U : 1U;
    bh_tel_status_t st = bh_mobile_set_airplane_mode(g_mob.tel, next);
    (void)lv_snprintf(g_mob.tel_status_msg, sizeof(g_mob.tel_status_msg),
                      st == BH_TEL_OK ? "Airplane updated" : "Airplane err=%d", (int)st);
    render_current();
}

static void on_toggle_data(lv_event_t *e) {
    (void)e;
    bh_data_session_t sess;
    bh_tel_status_t st;
    if (g_mob.data_st.state == BH_DATA_STATE_CONNECTED) {
        st = bh_mobile_disconnect_data(g_mob.tel, &sess);
    } else {
        st = bh_mobile_connect_data(g_mob.tel, "bharat.sim", &sess);
    }
    (void)lv_snprintf(g_mob.tel_status_msg, sizeof(g_mob.tel_status_msg),
                      st == BH_TEL_OK ? "Data updated" : "Data err=%d", (int)st);
    render_current();
}

static void on_set_profile(lv_event_t *e) {
    const bh_power_profile_t prof = (bh_power_profile_t)(uintptr_t)lv_event_get_user_data(e);
    bh_pwr_status_t st = bh_power_set_profile(g_mob.pwr, prof);
    (void)lv_snprintf(g_mob.pwr_status_msg, sizeof(g_mob.pwr_status_msg),
                      st == BH_PWR_OK ? "Profile updated" : "Power err=%d", (int)st);
    render_current();
}

static void on_set_theme(lv_event_t *e) {
    const bh_theme_id_t th = (bh_theme_id_t)(uintptr_t)lv_event_get_user_data(e);
    (void)bh_theme_select(th);
    bh_shell_reload();
}

static void add_anku_img(lv_obj_t *parent, const lv_image_dsc_t *img) {
    const lv_image_dsc_t *chosen = (bh_theme_selected() == BH_THEME_MONOCHROME)
                                       ? &bh_image_anku_monochrome_96x96_lvgl_a8
                                       : img;
    lv_obj_t *pic = lv_image_create(parent);
    lv_image_set_src(pic, chosen);
    if (bh_theme_selected() == BH_THEME_MONOCHROME) {
        const bh_ui_theme_t *th = bh_theme_get_active();
        lv_obj_set_style_image_recolor(pic, lv_color_hex(th->text_color_rgb), 0);
        lv_obj_set_style_image_recolor_opa(pic, LV_OPA_COVER, 0);
    }
}

/* ---- Status Bar & Bottom Navigation ---- */

static void build_status_bar(lv_obj_t *parent) {
    lv_obj_t *bar = bh_ui_row(parent);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    char sig_txt[40];
    if (!g_mob.tel_ok) {
        lv_snprintf(sig_txt, sizeof(sig_txt), "Tel: N/A");
    } else if (g_mob.modem_st.airplane_mode) {
        lv_snprintf(sig_txt, sizeof(sig_txt), "Airplane [SIM]");
    } else {
        lv_snprintf(sig_txt, sizeof(sig_txt), "%s %ubars [SIM]",
                    g_mob.reg_st.operator_name[0] ? g_mob.reg_st.operator_name : "NoNet",
                    (unsigned)g_mob.sig_st.bars);
    }
    (void)bh_ui_badge(bar, g_mob.tel_ok ? BH_UI_STATE_READY : BH_UI_STATE_UNAVAILABLE, sig_txt);

    char bat_txt[32];
    if (!g_mob.pwr_ok || g_mob.bat_st.soc_validity != BH_PWR_VAL_AVAILABLE) {
        lv_snprintf(bat_txt, sizeof(bat_txt), "Bat: N/A");
    } else {
        lv_snprintf(bat_txt, sizeof(bat_txt), "Bat %u%% %s[SIM]",
                    (unsigned)g_mob.bat_st.soc_percent,
                    g_mob.bat_st.charge_state == BH_BAT_STATE_CHARGING ? "+ " : "");
    }
    (void)bh_ui_badge(bar, g_mob.pwr_ok ? BH_UI_STATE_READY : BH_UI_STATE_UNAVAILABLE, bat_txt);
}

static void build_bottom_nav(lv_obj_t *parent) {
    lv_obj_t *nav = bh_ui_row(parent);
    lv_obj_set_width(nav, LV_PCT(100));
    lv_obj_set_flex_align(nav, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    (void)bh_ui_button(nav, "Back", false, on_back_click, NULL);
    (void)bh_ui_button(nav, "Home", true, on_home_click, NULL);
    (void)bh_ui_button(nav, "Quick", false, on_nav_click, (void *)(uintptr_t)BH_MOB_VIEW_QUICK_SETTINGS);
}

/* ---- Individual Views ---- */

static void build_home(lv_obj_t *body) {
    lv_obj_t *hero = bh_ui_card(body);
    lv_obj_t *hrow = bh_ui_row(hero);
    add_anku_img(hrow, (g_mob.tel_ok && g_mob.pwr_ok)
                           ? &bh_image_anku_ready_96x96_lvgl_i8
                           : &bh_image_anku_recovery_96x96_lvgl_i8);
    lv_obj_t *words = bh_ui_column(hrow);
    (void)bh_ui_label(words, BH_UI_TEXT_HEADING, "Bharat Mobile OS");
    (void)bh_ui_paragraph(words, BH_UI_TEXT_CAPTION,
                          (g_mob.tel_ok && g_mob.pwr_ok)
                              ? "Native services ready (Simulated)"
                              : "Some services unavailable");

    lv_obj_t *grid = bh_ui_row(body);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    static const struct {
        bh_mobile_ui_view_t v;
        const char *label;
        const lv_image_dsc_t *icon;
    } apps[] = {
        {BH_MOB_VIEW_PHONE, "Phone", &bh_image_icon_terminal_32x32_lvgl_a8},
        {BH_MOB_VIEW_MESSAGES, "Messages", &bh_image_icon_notes_32x32_lvgl_a8},
        {BH_MOB_VIEW_CONTACTS, "Contacts", &bh_image_icon_home_32x32_lvgl_a8},
        {BH_MOB_VIEW_CONNECTIVITY, "Network", &bh_image_icon_diagnostics_32x32_lvgl_a8},
        {BH_MOB_VIEW_POWER, "Power", &bh_image_icon_settings_32x32_lvgl_a8},
        {BH_MOB_VIEW_SYSINFO, "System", &bh_image_icon_processor_32x32_lvgl_a8},
    };
    for (size_t i = 0; i < sizeof(apps) / sizeof(apps[0]); ++i) {
        (void)bh_ui_tile(grid, apps[i].icon, apps[i].label, false, on_nav_click, (void *)(uintptr_t)apps[i].v);
    }
}

static void build_lock(lv_obj_t *body) {
    lv_obj_t *card = bh_ui_card(body);
    add_anku_img(card, &bh_image_anku_ready_96x96_lvgl_i8);
    (void)bh_ui_label(card, BH_UI_TEXT_HEADING, "Locked (Presentation Only)");
    (void)bh_ui_paragraph(card, BH_UI_TEXT_CAPTION, "Tap Unlock to open launcher.");
    (void)bh_ui_button(card, "Unlock", true, on_home_click, NULL);
}

static void build_phone(lv_obj_t *body) {
    lv_obj_t *card = bh_ui_card(body);
    (void)bh_ui_label(card, BH_UI_TEXT_HEADING, "Phone [SIMULATED]");
    (void)bh_ui_info_row(card, "Number", g_mob.dial_buf[0] ? g_mob.dial_buf : "(empty)");
    (void)bh_ui_info_row(card, "Call state", g_mob.tel_ok ? (g_mob.call_st.state == BH_CALL_STATE_ACTIVE ? "Active" : (g_mob.call_st.state == BH_CALL_STATE_RINGING ? "Ringing" : "Idle")) : "Service N/A");
    if (g_mob.tel_status_msg[0]) {
        (void)bh_ui_paragraph(card, BH_UI_TEXT_CAPTION, g_mob.tel_status_msg);
    }

    static const char keys[12] = {'1','2','3','4','5','6','7','8','9','*','0','<'};
    lv_obj_t *pad = bh_ui_row(body);
    lv_obj_set_flex_flow(pad, LV_FLEX_FLOW_ROW_WRAP);
    for (int i = 0; i < 12; ++i) {
        char lbl[4] = {keys[i], '\0', '\0', '\0'};
        if (keys[i] == '<') lv_strlcpy(lbl, "Del", sizeof(lbl));
        (void)bh_ui_button(pad, lbl, false, on_dial_digit, (void *)(uintptr_t)keys[i]);
    }

    lv_obj_t *act = bh_ui_row(body);
    (void)bh_ui_button(act, "Call", true, on_call_action, (void *)(uintptr_t)0);
    (void)bh_ui_button(act, "Answer", false, on_call_action, (void *)(uintptr_t)1);
    (void)bh_ui_button(act, "Hangup", false, on_call_action, (void *)(uintptr_t)2);
}

static void build_messages(lv_obj_t *body) {
    lv_obj_t *card = bh_ui_card(body);
    (void)bh_ui_label(card, BH_UI_TEXT_HEADING, "Messages [SESSION ONLY]");
    (void)bh_ui_info_row(card, "To", g_mob.msg_peer);
    (void)bh_ui_info_row(card, "Draft", g_mob.msg_draft);
    if (g_mob.tel_status_msg[0]) {
        (void)bh_ui_paragraph(card, BH_UI_TEXT_CAPTION, g_mob.tel_status_msg);
    }
    lv_obj_t *row = bh_ui_row(card);
    (void)bh_ui_button(row, "Send SMS", true, on_sms_send, NULL);
    (void)bh_ui_button(row, "Check Inbox", false, on_sms_recv, NULL);

    lv_obj_t *list = bh_ui_card(body);
    for (uint32_t i = 0U; i < g_mob.sms_count; ++i) {
        (void)bh_ui_info_row(list, g_mob.sms_log[i].outgoing ? "Sent" : "Recv", g_mob.sms_log[i].text);
    }
    if (g_mob.sms_count == 0U) {
        (void)bh_ui_paragraph(list, BH_UI_TEXT_CAPTION, "No session messages yet.");
    }
}

static void build_contacts(lv_obj_t *body) {
    lv_obj_t *card = bh_ui_card(body);
    (void)bh_ui_label(card, BH_UI_TEXT_HEADING, "Contacts [SAMPLE]");
    for (uint32_t i = 0U; i < g_mob.contact_count; ++i) {
        lv_obj_t *row = bh_ui_row(card);
        (void)bh_ui_label(row, BH_UI_TEXT_BODY, g_mob.contacts[i].name);
        (void)bh_ui_button(row, "Call", true, on_contact_call, (void *)(uintptr_t)i);
        (void)bh_ui_button(row, "Msg", false, on_contact_msg, (void *)(uintptr_t)i);
    }
}

static void build_connectivity(lv_obj_t *body) {
    lv_obj_t *card = bh_ui_card(body);
    (void)bh_ui_label(card, BH_UI_TEXT_HEADING, "Connectivity [SIMULATED]");
    (void)bh_ui_info_row(card, "SIM", g_mob.tel_ok ? (g_mob.sim_st.state == BH_SIM_STATE_READY ? "Ready" : "Not ready") : "N/A");
    (void)bh_ui_info_row(card, "Network", g_mob.tel_ok ? g_mob.reg_st.operator_name : "N/A");
    (void)bh_ui_info_row(card, "Airplane", g_mob.tel_ok ? (g_mob.modem_st.airplane_mode ? "On" : "Off") : "N/A");
    (void)bh_ui_info_row(card, "Data", g_mob.tel_ok ? (g_mob.data_st.state == BH_DATA_STATE_CONNECTED ? "Connected" : "Disconnected") : "N/A");
    (void)bh_ui_info_row(card, "Wi-Fi / BT / GPS", "Unavailable");
    if (g_mob.tel_status_msg[0]) {
        (void)bh_ui_paragraph(card, BH_UI_TEXT_CAPTION, g_mob.tel_status_msg);
    }
    lv_obj_t *row = bh_ui_row(card);
    (void)bh_ui_button(row, "Toggle Airplane", false, on_toggle_airplane, NULL);
    (void)bh_ui_button(row, "Toggle Data", true, on_toggle_data, NULL);
}

static void build_power(lv_obj_t *body) {
    lv_obj_t *card = bh_ui_card(body);
    (void)bh_ui_label(card, BH_UI_TEXT_HEADING, "Battery & Power [SIMULATED]");
    char buf[32];
    if (g_mob.pwr_ok && g_mob.bat_st.soc_validity == BH_PWR_VAL_AVAILABLE) {
        lv_snprintf(buf, sizeof(buf), "%u%% (%s)", (unsigned)g_mob.bat_st.soc_percent,
                    bh_power_source_name((bh_pwr_data_source_t)g_mob.bat_st.data_source));
    } else {
        lv_strlcpy(buf, "Not available", sizeof(buf));
    }
    (void)bh_ui_info_row(card, "Battery", buf);
    (void)bh_ui_info_row(card, "Profile", g_mob.pwr_ok ? bh_power_profile_name((bh_power_profile_t)g_mob.pwr_st.active_profile) : "N/A");
    (void)bh_ui_info_row(card, "Thermal", g_mob.pwr_ok ? bh_thermal_severity_name((bh_thermal_severity_t)g_mob.therm_st.overall_severity) : "N/A");
    (void)bh_ui_info_row(card, "Physical PMIC", "Not connected");
    if (g_mob.pwr_status_msg[0]) {
        (void)bh_ui_paragraph(card, BH_UI_TEXT_CAPTION, g_mob.pwr_status_msg);
    }

    lv_obj_t *row = bh_ui_row(card);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);
    (void)bh_ui_button(row, "Performance", false, on_set_profile, (void *)(uintptr_t)BH_PWR_PROFILE_PERFORMANCE);
    (void)bh_ui_button(row, "Balanced", false, on_set_profile, (void *)(uintptr_t)BH_PWR_PROFILE_BALANCED);
    (void)bh_ui_button(row, "Battery Saver", true, on_set_profile, (void *)(uintptr_t)BH_PWR_PROFILE_BATTERY_SAVER);
    (void)bh_ui_button(row, "Ultra Saver", false, on_set_profile, (void *)(uintptr_t)BH_PWR_PROFILE_ULTRA_SAVER);
}

static void build_sysinfo(lv_obj_t *body) {
    bh_shell_system_info_t info;
    bh_shell_snapshot(&info);
    lv_obj_t *card = bh_ui_card(body);
    (void)bh_ui_label(card, BH_UI_TEXT_HEADING, "System Information");
    (void)bh_ui_info_row(card, "Architecture", info.architecture ? info.architecture : "Unknown");
    (void)bh_ui_info_row(card, "OS / Build", info.kernel_build ? info.kernel_build : "Bharat-OS");
    char buf[32];
    lv_snprintf(buf, sizeof(buf), "%u CPUs / %u MB", (unsigned)info.cpu_cores, (unsigned)info.memory_total_mb);
    (void)bh_ui_info_row(card, "Hardware", buf);
    (void)bh_ui_info_row(card, "Personality", "Native (No compat)");
    (void)bh_ui_info_row(card, "mobile.telephony", g_mob.tel_ok ? "Ready (IPC)" : "Unavailable");
    (void)bh_ui_info_row(card, "system.device_power", g_mob.pwr_ok ? "Ready (IPC)" : "Unavailable");
}

static void build_quick_settings(lv_obj_t *body) {
    lv_obj_t *card = bh_ui_card(body);
    (void)bh_ui_label(card, BH_UI_TEXT_HEADING, "Quick Settings & Themes");
    lv_obj_t *row = bh_ui_row(card);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);
    (void)bh_ui_button(row, "Dark", false, on_set_theme, (void *)(uintptr_t)BH_THEME_DARK);
    (void)bh_ui_button(row, "Light", false, on_set_theme, (void *)(uintptr_t)BH_THEME_LIGHT);
    (void)bh_ui_button(row, "High Contrast", false, on_set_theme, (void *)(uintptr_t)BH_THEME_HIGH_CONTRAST);
    (void)bh_ui_button(row, "Monochrome", false, on_set_theme, (void *)(uintptr_t)BH_THEME_MONOCHROME);
    (void)bh_ui_button(card, "Notifications", false, on_nav_click, (void *)(uintptr_t)BH_MOB_VIEW_NOTIFICATIONS);
    (void)bh_ui_button(card, "Lock Screen", false, on_nav_click, (void *)(uintptr_t)BH_MOB_VIEW_LOCK);
}

static void build_notifications(lv_obj_t *body) {
    lv_obj_t *card = bh_ui_card(body);
    (void)bh_ui_label(card, BH_UI_TEXT_HEADING, "Notifications & Events");
    (void)bh_ui_info_row(card, "Telephony", g_mob.tel_status_msg[0] ? g_mob.tel_status_msg : (g_mob.tel_ok ? "Service ready" : "Service unavailable"));
    (void)bh_ui_info_row(card, "Power", g_mob.pwr_status_msg[0] ? g_mob.pwr_status_msg : (g_mob.pwr_ok ? "Service ready" : "Service unavailable"));
    if (g_mob.has_pwr_event) {
        char evbuf[32];
        lv_snprintf(evbuf, sizeof(evbuf), "type=%u sev=%u", (unsigned)g_mob.last_pwr_event.type, (unsigned)g_mob.last_pwr_event.severity);
        (void)bh_ui_info_row(card, "Last Power Ev", evbuf);
    }
}

void bh_mobile_ui_render(lv_obj_t *root, lv_group_t *nav_group) {
    if (!root) {
        return;
    }
    g_mob.root = root;
    g_mob.nav_group = nav_group;
    lv_obj_clean(root);
    poll_services();

    lv_obj_t *col = bh_ui_column(root);
    lv_obj_set_size(col, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_pad_all(col, bh_ui_gap(), 0);
    lv_obj_set_style_pad_row(col, bh_ui_gap(), 0);

    build_status_bar(col);

    lv_obj_t *body = bh_ui_column(col);
    lv_obj_set_width(body, LV_PCT(100));
    lv_obj_set_flex_grow(body, 1);

    switch (g_mob.view) {
        case BH_MOB_VIEW_LOCK: build_lock(body); break;
        case BH_MOB_VIEW_PHONE: build_phone(body); break;
        case BH_MOB_VIEW_MESSAGES: build_messages(body); break;
        case BH_MOB_VIEW_CONTACTS: build_contacts(body); break;
        case BH_MOB_VIEW_CONNECTIVITY: build_connectivity(body); break;
        case BH_MOB_VIEW_POWER: build_power(body); break;
        case BH_MOB_VIEW_SYSINFO: build_sysinfo(body); break;
        case BH_MOB_VIEW_QUICK_SETTINGS: build_quick_settings(body); break;
        case BH_MOB_VIEW_NOTIFICATIONS: build_notifications(body); break;
        case BH_MOB_VIEW_HOME:
        default:
            build_home(body);
            break;
    }

    build_bottom_nav(col);
}

void bh_mobile_ui_cleanup(void) {
    if (g_mob.tel == &g_mob.default_tel) {
        bh_mobile_native_transport_close(&g_mob.tel_tx);
    }
    if (g_mob.pwr == &g_mob.default_pwr) {
        bh_power_native_transport_close(&g_mob.pwr_tx);
    }
    g_mob.root = NULL;
    g_mob.nav_group = NULL;
}
