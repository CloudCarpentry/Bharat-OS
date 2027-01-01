#ifndef BHARAT_MOBILE_UI_H
#define BHARAT_MOBILE_UI_H

#include "bharat_lvgl.h"
#include "bharat_shell.h"
#include "bharat_mobile_sdk.h"
#include "bharat_power_sdk.h"

typedef enum bh_mobile_ui_view {
    BH_MOB_VIEW_LOCK = 0,
    BH_MOB_VIEW_HOME,
    BH_MOB_VIEW_PHONE,
    BH_MOB_VIEW_MESSAGES,
    BH_MOB_VIEW_CONTACTS,
    BH_MOB_VIEW_CONNECTIVITY,
    BH_MOB_VIEW_POWER,
    BH_MOB_VIEW_SYSINFO,
    BH_MOB_VIEW_QUICK_SETTINGS,
    BH_MOB_VIEW_NOTIFICATIONS,
    BH_MOB_VIEW_COUNT
} bh_mobile_ui_view_t;

/* Initializes native SDK transports (or custom test transports if provided) */
void bh_mobile_ui_init_clients(bh_mobile_client_t *tel_client, bh_power_client_t *pwr_client);

/* Renders the active mobile view into `root` using canonical Bharat-OS theme tokens and Anku assets */
void bh_mobile_ui_render(lv_obj_t *root, lv_group_t *nav_group);

/* Programmatic navigation/inspection helpers for host & integration tests */
bh_mobile_ui_view_t bh_mobile_ui_current_view(void);
void bh_mobile_ui_navigate(bh_mobile_ui_view_t view);
void bh_mobile_ui_back(void);
void bh_mobile_ui_cleanup(void);

#endif /* BHARAT_MOBILE_UI_H */
