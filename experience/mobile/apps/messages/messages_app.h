#ifndef BHARAT_MESSAGES_APP_H
#define BHARAT_MESSAGES_APP_H

#include "bharat_mobile_sdk.h"

#define BH_MESSAGES_DEMO_CAP 16U

typedef struct {
    bh_mobile_client_t *sdk;
    bh_sms_message_t history[BH_MESSAGES_DEMO_CAP]; /* non-persistent demo buffer */
    uint32_t count;
    char compose_peer[BH_TEL_MAX_NUMBER_LEN];
    char compose_text[BH_TEL_MAX_SMS_LEN];
    uint8_t has_unread_notification;
    uint8_t persistent_storage_supported; /* always 0: demo memory only */
    uint8_t initialized;
} bh_messages_app_t;

void bh_messages_app_init(bh_messages_app_t *app, bh_mobile_client_t *sdk);
void bh_messages_app_destroy(bh_messages_app_t *app);
void bh_messages_app_set_compose(bh_messages_app_t *app, const char *peer, const char *text);
bh_tel_status_t bh_messages_app_send(bh_messages_app_t *app);
bh_tel_status_t bh_messages_app_poll_incoming(bh_messages_app_t *app);

#endif /* BHARAT_MESSAGES_APP_H */
