#ifndef BHARAT_MOBILE_SHELL_H
#define BHARAT_MOBILE_SHELL_H

/*
 * Adaptive Bharat Mobile Shell Extension (BH-MOB-025 & BH-MOB-026)
 *
 * Reuses experience/shell/shell_layout.h (BH_LAYOUT_PHONE) and canonical
 * delivery/assets/ Anku asset IDs without creating a second compositor or
 * duplicating asset sources.
 */

#include <stdbool.h>
#include <stdint.h>
#include "shell_layout.h"
#include "bharat_mobile_sdk.h"

typedef enum {
    BH_MOBILE_THEME_DARK = 0,
    BH_MOBILE_THEME_LIGHT,
    BH_MOBILE_THEME_HIGH_CONTRAST,
    BH_MOBILE_THEME_MONOCHROME,
    BH_MOBILE_THEME_COUNT
} bh_mobile_theme_t;

typedef enum {
    BH_ANKU_POSE_BOOTING = 0,
    BH_ANKU_POSE_READY,
    BH_ANKU_POSE_WORKING,
    BH_ANKU_POSE_RECOVERY,
    BH_ANKU_POSE_MONOCHROME
} bh_anku_pose_t;

typedef enum {
    BH_MOBILE_SURFACE_LAUNCHER = 0,
    BH_MOBILE_SURFACE_PHONE,
    BH_MOBILE_SURFACE_MESSAGES,
    BH_MOBILE_SURFACE_CONTACTS,
    BH_MOBILE_SURFACE_CONNECTIVITY,
    BH_MOBILE_SURFACE_DIAGNOSTICS,
    BH_MOBILE_SURFACE_COUNT
} bh_mobile_surface_t;

typedef enum {
    BH_MOBILE_LIFECYCLE_BOOTING = 0,
    BH_MOBILE_LIFECYCLE_READY,
    BH_MOBILE_LIFECYCLE_WORKING,
    BH_MOBILE_LIFECYCLE_ERROR
} bh_mobile_lifecycle_t;

typedef struct {
    uint32_t bg_hex;
    uint32_t surface_hex;
    uint32_t text_hex;
    uint32_t accent_hex;
    uint32_t secondary_hex;
} bh_mobile_palette_t;

typedef struct {
    char connectivity_text[48];
    char battery_text[24];
    char notification_text[64];
    uint8_t signal_bars;
    uint8_t signal_known;
    uint8_t is_simulated;
    uint8_t airplane_mode;
} bh_mobile_status_bar_t;

typedef struct {
    bh_shell_layout_t layout;
    bh_mobile_theme_t theme;
    bh_mobile_lifecycle_t lifecycle;
    bh_mobile_surface_t active_surface;
    bh_mobile_surface_t prev_surface;
    bh_mobile_status_bar_t status;
    char error_text[64];
    uint8_t bottom_nav_visible;
    uint8_t initialized;
} bh_mobile_shell_t;

void bh_mobile_shell_init(bh_mobile_shell_t *sh, uint32_t width, uint32_t height, bh_mobile_theme_t theme);
void bh_mobile_shell_destroy(bh_mobile_shell_t *sh);
void bh_mobile_shell_resize(bh_mobile_shell_t *sh, uint32_t width, uint32_t height);
void bh_mobile_shell_set_theme(bh_mobile_shell_t *sh, bh_mobile_theme_t theme);
bh_mobile_palette_t bh_mobile_theme_palette(bh_mobile_theme_t theme);

/* Selects canonical delivery/assets/ Anku asset ID from genuine state */
bh_anku_pose_t bh_mobile_anku_pose(const bh_mobile_shell_t *sh);
const char *bh_mobile_anku_asset_id(bh_anku_pose_t pose);

/* Navigation: bottom bar Home / Back / Launcher app open */
void bh_mobile_shell_open_surface(bh_mobile_shell_t *sh, bh_mobile_surface_t surface);
void bh_mobile_shell_nav_home(bh_mobile_shell_t *sh);
void bh_mobile_shell_nav_back(bh_mobile_shell_t *sh);

/* Refreshes status bar from SDK (reports "Not available" if unavailable; never invents values) */
void bh_mobile_shell_refresh_status(bh_mobile_shell_t *sh, bh_mobile_client_t *client);

#endif /* BHARAT_MOBILE_SHELL_H */
