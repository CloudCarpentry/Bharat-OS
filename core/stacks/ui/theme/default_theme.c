/* SPDX-License-Identifier: MIT */
#include "bharat/ui/theme.h"
#include "bharat/ui/theme_tokens.h" /* generated from delivery/assets/themes/tokens.json */

#define BH_DEFAULT_THEME                                                                       \
    {                                                                                          \
        .brand_name = BH_THEME_BRAND_NAME, .tagline = BH_THEME_TAGLINE,                         \
        .bg_color_rgb = BH_THEME_COLOR_BACKGROUND, .primary_color_rgb = BH_THEME_COLOR_PRIMARY, \
        .accent_color_rgb = BH_THEME_COLOR_ACCENT, .text_color_rgb = BH_THEME_COLOR_TEXT,       \
        .text_dim_color_rgb = BH_THEME_COLOR_TEXT_DIM, .error_color_rgb = BH_THEME_COLOR_ERROR, \
        .show_spinner = true, .show_milestone_text = true,                                     \
        .logo_bitmap = NULL, .logo_width = 0, .logo_height = 0                                 \
    }

static const bh_ui_theme_t g_default_bharat_theme = BH_DEFAULT_THEME;
static bh_ui_theme_t g_active_theme = BH_DEFAULT_THEME;

const bh_ui_theme_t *bh_theme_get_active(void) {
    return &g_active_theme;
}

int bh_theme_set_custom(const bh_ui_theme_t *custom_theme) {
    if (!custom_theme) {
        return -1;
    }

    if (!custom_theme->brand_name || custom_theme->brand_name[0] == '\0') {
        return -2; /* Brand name required */
    }

    if (custom_theme->logo_bitmap != NULL && (custom_theme->logo_width == 0 || custom_theme->logo_height == 0)) {
        return -3; /* Invalid dimensions for provided logo bitmap */
    }

    g_active_theme = *custom_theme;
    return 0;
}

void bh_theme_reset_default(void) {
    g_active_theme = g_default_bharat_theme;
}
