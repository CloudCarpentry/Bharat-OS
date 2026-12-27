#include "phone_app.h"
#include <stdio.h>
#include <string.h>

static void set_banner(bh_phone_app_t *app, const char *msg) {
    snprintf(app->status_banner, sizeof(app->status_banner), "%s", msg ? msg : "");
}

void bh_phone_app_init(bh_phone_app_t *app, bh_mobile_client_t *sdk) {
    if (!app) return;
    memset(app, 0, sizeof(*app));
    app->sdk = sdk;
    app->initialized = 1U;
    set_banner(app, "Ready");
}

void bh_phone_app_destroy(bh_phone_app_t *app) {
    if (!app) return;
    memset(app, 0, sizeof(*app));
}

void bh_phone_app_keypad_press(bh_phone_app_t *app, char key) {
    if (!app) return;
    if ((key >= '0' && key <= '9') || key == '*' || key == '#' || key == '+') {
        size_t len = strlen(app->keypad_buffer);
        if (len + 1U < sizeof(app->keypad_buffer)) {
            app->keypad_buffer[len] = key;
            app->keypad_buffer[len + 1U] = '\0';
        }
    }
}

void bh_phone_app_keypad_backspace(bh_phone_app_t *app) {
    if (!app) return;
    size_t len = strlen(app->keypad_buffer);
    if (len > 0U) {
        app->keypad_buffer[len - 1U] = '\0';
    }
}

void bh_phone_app_set_number(bh_phone_app_t *app, const char *number) {
    if (!app || !number) return;
    snprintf(app->keypad_buffer, sizeof(app->keypad_buffer), "%s", number);
}

bh_tel_status_t bh_phone_app_dial(bh_phone_app_t *app) {
    if (!app || !app->sdk) return BH_TEL_ERR_INVALID_ARG;
    app->last_status = bh_mobile_dial(app->sdk, app->keypad_buffer, &app->active_call);
    app->is_simulated = app->active_call.is_simulated;
    if (app->last_status == BH_TEL_OK) {
        set_banner(app, app->is_simulated ? "[SIMULATED] Dialing" : "Dialing");
    } else if (app->last_status == BH_TEL_ERR_AIRPLANE_MODE) {
        set_banner(app, "Airplane mode active");
    } else {
        set_banner(app, "Dial failed");
    }
    return app->last_status;
}

bh_tel_status_t bh_phone_app_answer(bh_phone_app_t *app) {
    if (!app || !app->sdk) return BH_TEL_ERR_INVALID_ARG;
    app->last_status = bh_mobile_answer(app->sdk, &app->active_call);
    app->is_simulated = app->active_call.is_simulated;
    set_banner(app, app->last_status == BH_TEL_OK ? "Call active" : "No incoming call");
    return app->last_status;
}

bh_tel_status_t bh_phone_app_hangup(bh_phone_app_t *app) {
    if (!app || !app->sdk) return BH_TEL_ERR_INVALID_ARG;
    app->last_status = bh_mobile_hangup(app->sdk, &app->active_call);
    set_banner(app, app->last_status == BH_TEL_OK ? "Call ended" : "No active call");
    return app->last_status;
}

bh_tel_status_t bh_phone_app_refresh(bh_phone_app_t *app) {
    if (!app || !app->sdk) return BH_TEL_ERR_INVALID_ARG;
    app->last_status = bh_mobile_get_call_state(app->sdk, &app->active_call);
    if (app->last_status == BH_TEL_OK) {
        app->is_simulated = app->active_call.is_simulated;
        if (app->active_call.state == BH_CALL_STATE_RINGING) {
            set_banner(app, app->is_simulated ? "[SIMULATED] Incoming call" : "Incoming call");
        } else if (app->active_call.state == BH_CALL_STATE_ACTIVE) {
            set_banner(app, app->is_simulated ? "[SIMULATED] Active" : "Active");
        }
    }
    return app->last_status;
}
