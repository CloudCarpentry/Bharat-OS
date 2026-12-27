#include "messages_app.h"
#include <stdio.h>
#include <string.h>

static void record_message(bh_messages_app_t *app, const bh_sms_message_t *msg) {
    if (app->count == BH_MESSAGES_DEMO_CAP) {
        memmove(&app->history[0], &app->history[1],
                (BH_MESSAGES_DEMO_CAP - 1U) * sizeof(app->history[0]));
        app->count--;
    }
    app->history[app->count++] = *msg;
}

void bh_messages_app_init(bh_messages_app_t *app, bh_mobile_client_t *sdk) {
    if (!app) return;
    memset(app, 0, sizeof(*app));
    app->sdk = sdk;
    app->persistent_storage_supported = 0U;
    app->initialized = 1U;
}

void bh_messages_app_destroy(bh_messages_app_t *app) {
    if (!app) return;
    memset(app, 0, sizeof(*app));
}

void bh_messages_app_set_compose(bh_messages_app_t *app, const char *peer, const char *text) {
    if (!app) return;
    if (peer) snprintf(app->compose_peer, sizeof(app->compose_peer), "%s", peer);
    if (text) snprintf(app->compose_text, sizeof(app->compose_text), "%s", text);
}

bh_tel_status_t bh_messages_app_send(bh_messages_app_t *app) {
    if (!app || !app->sdk) return BH_TEL_ERR_INVALID_ARG;
    bh_sms_message_t sent;
    bh_tel_status_t st = bh_mobile_send_sms(app->sdk, app->compose_peer, app->compose_text, &sent);
    if (st == BH_TEL_OK) {
        record_message(app, &sent);
        app->compose_text[0] = '\0';
    }
    return st;
}

bh_tel_status_t bh_messages_app_poll_incoming(bh_messages_app_t *app) {
    if (!app || !app->sdk) return BH_TEL_ERR_INVALID_ARG;
    bh_sms_message_t rx;
    bh_tel_status_t st = bh_mobile_recv_sms(app->sdk, &rx);
    if (st == BH_TEL_OK) {
        record_message(app, &rx);
        app->has_unread_notification = 1U;
    }
    return st;
}
