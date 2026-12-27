#include "connectivity_app.h"
#include <string.h>

void bh_connectivity_app_init(bh_connectivity_app_t *app, bh_mobile_client_t *sdk) {
    if (!app) return;
    memset(app, 0, sizeof(*app));
    app->sdk = sdk;
    /* Wi-Fi, Bluetooth, and GPS have no hardware/driver backends yet -> explicitly unsupported */
    app->wifi_supported = 0U;
    app->bluetooth_supported = 0U;
    app->gps_supported = 0U;
    app->initialized = 1U;
}

void bh_connectivity_app_destroy(bh_connectivity_app_t *app) {
    if (!app) return;
    memset(app, 0, sizeof(*app));
}

bh_tel_status_t bh_connectivity_app_refresh(bh_connectivity_app_t *app) {
    if (!app || !app->sdk) return BH_TEL_ERR_INVALID_ARG;
    bh_tel_status_t st = bh_mobile_get_modem_info(app->sdk, &app->modem);
    if (st != BH_TEL_OK) {
        app->cellular_available = 0U;
        return st;
    }
    app->cellular_available = 1U;
    (void)bh_mobile_get_sim_status(app->sdk, &app->sim);
    (void)bh_mobile_get_reg_status(app->sdk, &app->reg);
    (void)bh_mobile_get_signal(app->sdk, &app->signal);
    (void)bh_mobile_get_data_session(app->sdk, &app->data);
    return BH_TEL_OK;
}

bh_tel_status_t bh_connectivity_app_set_airplane(bh_connectivity_app_t *app, uint8_t enabled) {
    if (!app || !app->sdk) return BH_TEL_ERR_INVALID_ARG;
    bh_tel_status_t st = bh_mobile_set_airplane_mode(app->sdk, enabled);
    if (st == BH_TEL_OK) {
        (void)bh_connectivity_app_refresh(app);
    }
    return st;
}

bh_tel_status_t bh_connectivity_app_connect_data(bh_connectivity_app_t *app, const char *apn) {
    if (!app || !app->sdk) return BH_TEL_ERR_INVALID_ARG;
    return bh_mobile_connect_data(app->sdk, apn, &app->data);
}

bh_tel_status_t bh_connectivity_app_disconnect_data(bh_connectivity_app_t *app) {
    if (!app || !app->sdk) return BH_TEL_ERR_INVALID_ARG;
    return bh_mobile_disconnect_data(app->sdk, &app->data);
}
