#include "contacts_app.h"
#include <string.h>

void bh_contacts_app_init(bh_contacts_app_t *app) {
    if (!app) return;
    memset(app, 0, sizeof(*app));
    static const bh_contact_entry_t samples[] = {
        {"[SAMPLE] Anku Support", "+911800000101", 1U},
        {"[SAMPLE] Emergency Sim", "112", 1U},
        {"[SAMPLE] Test Echo", "+919876543210", 1U},
    };
    app->count = (uint32_t)(sizeof(samples) / sizeof(samples[0]));
    memcpy(app->entries, samples, sizeof(samples));
    app->initialized = 1U;
}

void bh_contacts_app_destroy(bh_contacts_app_t *app) {
    if (!app) return;
    memset(app, 0, sizeof(*app));
}

const bh_contact_entry_t *bh_contacts_app_get(const bh_contacts_app_t *app, uint32_t index) {
    if (!app || index >= app->count) return NULL;
    return &app->entries[index];
}

bh_tel_status_t bh_contacts_app_call_selected(const bh_contacts_app_t *app, bh_phone_app_t *phone) {
    const bh_contact_entry_t *c = bh_contacts_app_get(app, app ? app->selected_index : 0U);
    if (!c || !phone) return BH_TEL_ERR_INVALID_ARG;
    bh_phone_app_set_number(phone, c->phone_number);
    return bh_phone_app_dial(phone);
}

void bh_contacts_app_message_selected(const bh_contacts_app_t *app, bh_messages_app_t *messages, const char *text) {
    const bh_contact_entry_t *c = bh_contacts_app_get(app, app ? app->selected_index : 0U);
    if (!c || !messages) return;
    bh_messages_app_set_compose(messages, c->phone_number, text);
}
