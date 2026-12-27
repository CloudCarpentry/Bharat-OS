#include "mobile_shell.h"
#include <stdio.h>
#include <string.h>

static void safe_copy(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0U) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t i = 0U;
    while (i + 1U < cap && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

void bh_mobile_shell_init(bh_mobile_shell_t *sh, uint32_t width, uint32_t height, bh_mobile_theme_t theme) {
    if (!sh) return;
    memset(sh, 0, sizeof(*sh));
    sh->layout = bh_shell_layout_for(width, height, false);
    sh->theme = (uint32_t)theme < BH_MOBILE_THEME_COUNT ? theme : BH_MOBILE_THEME_DARK;
    sh->lifecycle = BH_MOBILE_LIFECYCLE_BOOTING;
    sh->active_surface = BH_MOBILE_SURFACE_LAUNCHER;
    sh->prev_surface = BH_MOBILE_SURFACE_LAUNCHER;
    sh->bottom_nav_visible = (sh->layout.kind == BH_LAYOUT_PHONE) ? 1U : 0U;
    safe_copy(sh->status.connectivity_text, sizeof(sh->status.connectivity_text), "Not available");
    safe_copy(sh->status.battery_text, sizeof(sh->status.battery_text), "Not available");
    safe_copy(sh->status.notification_text, sizeof(sh->status.notification_text), "No notifications");
    sh->initialized = 1U;
}

void bh_mobile_shell_destroy(bh_mobile_shell_t *sh) {
    if (!sh) return;
    memset(sh, 0, sizeof(*sh));
}

void bh_mobile_shell_resize(bh_mobile_shell_t *sh, uint32_t width, uint32_t height) {
    if (!sh) return;
    sh->layout = bh_shell_layout_for(width, height, false);
    sh->bottom_nav_visible = (sh->layout.kind == BH_LAYOUT_PHONE) ? 1U : 0U;
}

void bh_mobile_shell_set_theme(bh_mobile_shell_t *sh, bh_mobile_theme_t theme) {
    if (!sh) return;
    if ((uint32_t)theme < BH_MOBILE_THEME_COUNT) {
        sh->theme = theme;
    }
}

bh_mobile_palette_t bh_mobile_theme_palette(bh_mobile_theme_t theme) {
    switch (theme) {
        case BH_MOBILE_THEME_LIGHT:
            return (bh_mobile_palette_t){0xF4F6FAU, 0xE2E8F0U, 0x0A0F1EU, 0xFF9933U, 0x138808U};
        case BH_MOBILE_THEME_HIGH_CONTRAST:
            return (bh_mobile_palette_t){0x000000U, 0x1A1A1AU, 0xFFFFFFU, 0xFF9933U, 0x46B83AU};
        case BH_MOBILE_THEME_MONOCHROME:
            return (bh_mobile_palette_t){0x000000U, 0x222222U, 0xFFFFFFU, 0xFFFFFFU, 0xAAAAAAU};
        case BH_MOBILE_THEME_DARK:
        default:
            /* Canonical Bharat-OS Navy (#0A0F1E), Slate (#2D3A4A), Saffron (#FF9933), India Green (#138808) */
            return (bh_mobile_palette_t){0x0A0F1EU, 0x2D3A4AU, 0xF8FAFCU, 0xFF9933U, 0x138808U};
    }
}

bh_anku_pose_t bh_mobile_anku_pose(const bh_mobile_shell_t *sh) {
    if (!sh) return BH_ANKU_POSE_RECOVERY;
    if (sh->theme == BH_MOBILE_THEME_MONOCHROME) return BH_ANKU_POSE_MONOCHROME;
    switch (sh->lifecycle) {
        case BH_MOBILE_LIFECYCLE_BOOTING: return BH_ANKU_POSE_BOOTING;
        case BH_MOBILE_LIFECYCLE_WORKING: return BH_ANKU_POSE_WORKING;
        case BH_MOBILE_LIFECYCLE_ERROR:   return BH_ANKU_POSE_RECOVERY;
        case BH_MOBILE_LIFECYCLE_READY:
        default:                          return BH_ANKU_POSE_READY;
    }
}

const char *bh_mobile_anku_asset_id(bh_anku_pose_t pose) {
    switch (pose) {
        case BH_ANKU_POSE_BOOTING:    return "anku_booting";
        case BH_ANKU_POSE_WORKING:    return "anku_working";
        case BH_ANKU_POSE_RECOVERY:   return "anku_recovery";
        case BH_ANKU_POSE_MONOCHROME: return "anku_monochrome";
        case BH_ANKU_POSE_READY:
        default:                      return "anku_ready";
    }
}

void bh_mobile_shell_open_surface(bh_mobile_shell_t *sh, bh_mobile_surface_t surface) {
    if (!sh || (uint32_t)surface >= BH_MOBILE_SURFACE_COUNT) return;
    if (surface != sh->active_surface) {
        sh->prev_surface = sh->active_surface;
        sh->active_surface = surface;
    }
}

void bh_mobile_shell_nav_home(bh_mobile_shell_t *sh) {
    if (!sh) return;
    sh->prev_surface = sh->active_surface;
    sh->active_surface = BH_MOBILE_SURFACE_LAUNCHER;
}

void bh_mobile_shell_nav_back(bh_mobile_shell_t *sh) {
    if (!sh) return;
    if (sh->active_surface != BH_MOBILE_SURFACE_LAUNCHER) {
        bh_mobile_surface_t target = sh->prev_surface;
        sh->prev_surface = sh->active_surface;
        sh->active_surface = target;
    }
}

void bh_mobile_shell_refresh_status(bh_mobile_shell_t *sh, bh_mobile_client_t *client) {
    if (!sh) return;
    sh->status.signal_known = 0U;
    sh->status.signal_bars = 0U;
    sh->status.is_simulated = 0U;
    /* No PMIC battery driver yet -> honestly report Not available */
    safe_copy(sh->status.battery_text, sizeof(sh->status.battery_text), "Not available");

    if (!client) {
        sh->lifecycle = BH_MOBILE_LIFECYCLE_ERROR;
        safe_copy(sh->status.connectivity_text, sizeof(sh->status.connectivity_text), "Not available");
        safe_copy(sh->error_text, sizeof(sh->error_text), "Telephony service unavailable");
        return;
    }

    bh_modem_info_t minfo;
    bh_reg_status_t reg;
    bh_signal_quality_t sig;
    if (bh_mobile_get_modem_info(client, &minfo) != BH_TEL_OK) {
        sh->lifecycle = BH_MOBILE_LIFECYCLE_ERROR;
        safe_copy(sh->status.connectivity_text, sizeof(sh->status.connectivity_text), "Not available");
        safe_copy(sh->error_text, sizeof(sh->error_text), "Modem unavailable");
        return;
    }

    sh->status.is_simulated = minfo.is_simulated;
    sh->status.airplane_mode = minfo.airplane_mode;
    if (minfo.state == BH_MODEM_STATE_FAULT) {
        sh->lifecycle = BH_MOBILE_LIFECYCLE_ERROR;
        safe_copy(sh->status.connectivity_text, sizeof(sh->status.connectivity_text), "Modem fault");
        safe_copy(sh->error_text, sizeof(sh->error_text), "Modem fault; restart required");
        return;
    }

    sh->lifecycle = BH_MOBILE_LIFECYCLE_READY;
    sh->error_text[0] = '\0';

    if (minfo.airplane_mode) {
        safe_copy(sh->status.connectivity_text, sizeof(sh->status.connectivity_text),
                  minfo.is_simulated ? "[SIM] Airplane" : "Airplane");
        return;
    }

    if (bh_mobile_get_reg_status(client, &reg) == BH_TEL_OK &&
        (reg.state == BH_REG_STATE_HOME || reg.state == BH_REG_STATE_ROAMING)) {
        snprintf(sh->status.connectivity_text, sizeof(sh->status.connectivity_text),
                 "%s%s", reg.is_simulated ? "[SIM] " : "", reg.operator_name[0] ? reg.operator_name : "Registered");
        if (bh_mobile_get_signal(client, &sig) == BH_TEL_OK) {
            sh->status.signal_known = 1U;
            sh->status.signal_bars = sig.bars;
        }
    } else {
        safe_copy(sh->status.connectivity_text, sizeof(sh->status.connectivity_text),
                  minfo.is_simulated ? "[SIM] No service" : "No service");
    }
}
