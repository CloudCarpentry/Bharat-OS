#ifndef BHARAT_CONTACTS_APP_H
#define BHARAT_CONTACTS_APP_H

#include "phone_app.h"
#include "messages_app.h"

#define BH_SAMPLE_CONTACTS_CAP 8U

typedef struct {
    char display_name[32];
    char phone_number[BH_TEL_MAX_NUMBER_LEN];
    uint8_t is_sample; /* always 1 for built-in demo contacts */
} bh_contact_entry_t;

typedef struct {
    bh_contact_entry_t entries[BH_SAMPLE_CONTACTS_CAP];
    uint32_t count;
    uint32_t selected_index;
    uint8_t initialized;
} bh_contacts_app_t;

void bh_contacts_app_init(bh_contacts_app_t *app);
void bh_contacts_app_destroy(bh_contacts_app_t *app);
const bh_contact_entry_t *bh_contacts_app_get(const bh_contacts_app_t *app, uint32_t index);
bh_tel_status_t bh_contacts_app_call_selected(const bh_contacts_app_t *app, bh_phone_app_t *phone);
void bh_contacts_app_message_selected(const bh_contacts_app_t *app, bh_messages_app_t *messages, const char *text);

#endif /* BHARAT_CONTACTS_APP_H */
