#ifndef BHARAT_PHONE_APP_H
#define BHARAT_PHONE_APP_H

#include "bharat_mobile_sdk.h"

typedef struct {
    bh_mobile_client_t *sdk;
    char keypad_buffer[BH_TEL_MAX_NUMBER_LEN];
    bh_call_info_t active_call;
    bh_tel_status_t last_status;
    char status_banner[64];
    uint8_t is_simulated;
    uint8_t initialized;
} bh_phone_app_t;

void bh_phone_app_init(bh_phone_app_t *app, bh_mobile_client_t *sdk);
void bh_phone_app_destroy(bh_phone_app_t *app);
void bh_phone_app_keypad_press(bh_phone_app_t *app, char key);
void bh_phone_app_keypad_backspace(bh_phone_app_t *app);
void bh_phone_app_set_number(bh_phone_app_t *app, const char *number);
bh_tel_status_t bh_phone_app_dial(bh_phone_app_t *app);
bh_tel_status_t bh_phone_app_answer(bh_phone_app_t *app);
bh_tel_status_t bh_phone_app_hangup(bh_phone_app_t *app);
bh_tel_status_t bh_phone_app_refresh(bh_phone_app_t *app);

#endif /* BHARAT_PHONE_APP_H */
