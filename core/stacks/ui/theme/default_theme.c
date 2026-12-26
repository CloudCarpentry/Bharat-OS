/* SPDX-License-Identifier: MIT */
#include "bharat/ui/theme.h"
#include "bharat/ui/theme_tokens.h" /* generated from delivery/assets/themes */

#define THEME(prefix)                                                                       \
    {                                                                                       \
        .brand_name = BH_THEME_BRAND_NAME, .tagline = BH_THEME_TAGLINE,                      \
        .bg_color_rgb = prefix##_BACKGROUND, .surface_color_rgb = prefix##_SURFACE,          \
        .primary_color_rgb = prefix##_PRIMARY, .on_primary_color_rgb = prefix##_ON_PRIMARY,  \
        .accent_color_rgb = prefix##_ACCENT, .text_color_rgb = prefix##_TEXT,                \
        .text_dim_color_rgb = prefix##_TEXT_DIM, .success_color_rgb = prefix##_TEXT_SUCCESS, \
        .error_color_rgb = prefix##_ERROR, .show_spinner = true, .show_milestone_text = true \
    }

static const bh_ui_theme_t g_themes[BH_THEME_COUNT] = {
    [BH_THEME_DARK] = THEME(BH_THEME_COLOR),
    [BH_THEME_LIGHT] = THEME(BH_THEME_LIGHT_COLOR),
    [BH_THEME_HIGH_CONTRAST] = THEME(BH_THEME_HIGH_CONTRAST_COLOR),
    [BH_THEME_MONOCHROME] = THEME(BH_THEME_MONOCHROME_COLOR),
};

static bh_ui_theme_t g_custom_theme;
static bh_theme_id_t g_selected = BH_THEME_DARK;

const bh_ui_theme_t *bh_theme_get(bh_theme_id_t id) {
    return (uint32_t)id < BH_THEME_COUNT ? &g_themes[id] : NULL;
}

int bh_theme_select(bh_theme_id_t id) {
    if ((uint32_t)id >= BH_THEME_COUNT) {
        return -1;
    }
    g_selected = id;
    return 0;
}

bh_theme_id_t bh_theme_selected(void) {
    return g_selected;
}

const bh_ui_theme_t *bh_theme_get_active(void) {
    return g_selected == BH_THEME_COUNT ? &g_custom_theme : &g_themes[g_selected];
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

    g_custom_theme = *custom_theme;
    g_selected = BH_THEME_COUNT;
    return 0;
}

void bh_theme_reset_default(void) {
    g_selected = BH_THEME_DARK;
}
