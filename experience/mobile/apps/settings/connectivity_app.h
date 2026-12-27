#ifndef BHARAT_CONNECTIVITY_APP_H
#define BHARAT_CONNECTIVITY_APP_H

#include "bharat_mobile_sdk.h"

typedef struct {
    bh_mobile_client_t *sdk;
    bh_modem_info_t modem;
    bh_sim_status_t sim;
    bh_reg_status_t reg;
    bh_signal_quality_t signal;
    bh_data_session_t data;
    uint8_t wifi_supported;
    uint8_t bluetooth_supported;
    uint8_t gps_supported;
    uint8_t cellular_available;
    uint8_t initialized;
} bh_connectivity_app_t;

void bh_connectivity_app_init(bh_connectivity_app_t *app, bh_mobile_client_t *sdk);
void bh_connectivity_app_destroy(bh_connectivity_app_t *app);
bh_tel_status_t bh_connectivity_app_refresh(bh_connectivity_app_t *app);
bh_tel_status_t bh_connectivity_app_set_airplane(bh_connectivity_app_t *app, uint8_t enabled);
bh_tel_status_t bh_connectivity_app_connect_data(bh_connectivity_app_t *app, const char *apn);
bh_tel_status_t bh_connectivity_app_disconnect_data(bh_connectivity_app_t *app);

#endif /* BHARAT_CONNECTIVITY_APP_H */
