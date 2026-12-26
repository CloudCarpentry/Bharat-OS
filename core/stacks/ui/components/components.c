/* SPDX-License-Identifier: MIT */
#include "bharat/ui/components.h"

#include <string.h>

typedef struct {
    const lv_font_t *fonts[BH_UI_TEXT_COUNT];
    int32_t gap;
    int32_t radius;
    int32_t control_height;
} metrics_t;

static const metrics_t g_sizes[] = {
    [BH_UI_SIZE_SMALL] = {{&lv_font_montserrat_20, &lv_font_montserrat_16, &lv_font_montserrat_14,
                           &lv_font_montserrat_14}, 6, 10, 36},
    [BH_UI_SIZE_NORMAL] = {{&lv_font_montserrat_28, &lv_font_montserrat_20, &lv_font_montserrat_16,
                            &lv_font_montserrat_14}, 12, 12, 44},
    [BH_UI_SIZE_LARGE] = {{&lv_font_montserrat_28, &lv_font_montserrat_28, &lv_font_montserrat_20,
                           &lv_font_montserrat_16}, 20, 18, 72},
};

static const metrics_t *g_metrics = &g_sizes[BH_UI_SIZE_NORMAL];

static struct {
    bool ready;
    lv_style_t screen, box, card, badge, control, primary, selected, focused, pressed, disabled;
    lv_style_t track, fill;
} g_style;

static lv_color_t color(uint32_t rgb) {
    return lv_color_hex(rgb);
}

static void fresh(lv_style_t *style) {
    if (g_style.ready) lv_style_reset(style);
    lv_style_init(style);
}

static void solid(lv_style_t *style, uint32_t background, uint32_t text) {
    lv_style_set_bg_opa(style, LV_OPA_COVER);
    lv_style_set_bg_color(style, color(background));
    lv_style_set_text_color(style, color(text));
}

static void border(lv_style_t *style, uint32_t rgb, int32_t width) {
    lv_style_set_border_color(style, color(rgb));
    lv_style_set_border_width(style, width);
}

void bh_ui_style_init(bh_ui_size_t size) {
    const bh_ui_theme_t *theme = bh_theme_get_active();
    g_metrics = &g_sizes[size];

    fresh(&g_style.screen);
    solid(&g_style.screen, theme->bg_color_rgb, theme->text_color_rgb);
    lv_style_set_text_font(&g_style.screen, g_metrics->fonts[BH_UI_TEXT_BODY]);

    fresh(&g_style.box);
    lv_style_set_pad_gap(&g_style.box, g_metrics->gap);

    /* The border shows the edge in themes where the surface has the colour of the background. */
    fresh(&g_style.card);
    solid(&g_style.card, theme->surface_color_rgb, theme->text_color_rgb);
    border(&g_style.card, theme->text_dim_color_rgb, 1);
    lv_style_set_border_opa(&g_style.card, theme->surface_color_rgb == theme->bg_color_rgb ? LV_OPA_COVER : LV_OPA_30);
    lv_style_set_radius(&g_style.card, g_metrics->radius);
    lv_style_set_pad_all(&g_style.card, g_metrics->gap + g_metrics->gap / 3);
    lv_style_set_pad_gap(&g_style.card, g_metrics->gap);

    fresh(&g_style.badge);
    lv_style_set_radius(&g_style.badge, LV_RADIUS_CIRCLE);
    lv_style_set_border_width(&g_style.badge, 1);
    lv_style_set_pad_hor(&g_style.badge, g_metrics->gap);
    lv_style_set_pad_ver(&g_style.badge, 3);
    lv_style_set_text_font(&g_style.badge, g_metrics->fonts[BH_UI_TEXT_CAPTION]);

    fresh(&g_style.control);
    lv_style_copy(&g_style.control, &g_style.card);
    lv_style_set_pad_ver(&g_style.control, g_metrics->gap / 2);
    lv_style_set_pad_gap(&g_style.control, g_metrics->gap / 2);
    lv_style_set_min_height(&g_style.control, g_metrics->control_height);

    fresh(&g_style.primary);
    solid(&g_style.primary, theme->primary_color_rgb, theme->on_primary_color_rgb);

    fresh(&g_style.selected);
    solid(&g_style.selected, theme->primary_color_rgb, theme->on_primary_color_rgb);

    /* Only for keys and wheels: a finger or a mouse needs no mark. */
    fresh(&g_style.focused);
    lv_style_set_outline_color(&g_style.focused, color(theme->primary_color_rgb));
    lv_style_set_outline_width(&g_style.focused, 3);
    lv_style_set_outline_pad(&g_style.focused, 2);

    fresh(&g_style.pressed);
    border(&g_style.pressed, theme->primary_color_rgb, 2);
    lv_style_set_border_opa(&g_style.pressed, LV_OPA_COVER);

    fresh(&g_style.disabled);
    lv_style_set_text_color(&g_style.disabled, color(theme->text_dim_color_rgb));
    lv_style_set_border_opa(&g_style.disabled, LV_OPA_30);

    fresh(&g_style.track);
    lv_style_set_bg_opa(&g_style.track, LV_OPA_30);
    lv_style_set_bg_color(&g_style.track, color(theme->text_dim_color_rgb));
    lv_style_set_arc_opa(&g_style.track, LV_OPA_30);
    lv_style_set_arc_color(&g_style.track, color(theme->text_dim_color_rgb));
    lv_style_set_radius(&g_style.track, LV_RADIUS_CIRCLE);

    fresh(&g_style.fill);
    lv_style_set_bg_opa(&g_style.fill, LV_OPA_COVER);
    lv_style_set_bg_color(&g_style.fill, color(theme->primary_color_rgb));
    lv_style_set_arc_color(&g_style.fill, color(theme->primary_color_rgb));
    lv_style_set_radius(&g_style.fill, LV_RADIUS_CIRCLE);
    g_style.ready = true;
}

int32_t bh_ui_gap(void) {
    return g_metrics->gap;
}

int32_t bh_ui_control_height(void) {
    return g_metrics->control_height;
}

void bh_ui_screen(lv_obj_t *obj) {
    lv_obj_remove_style_all(obj);
    lv_obj_add_style(obj, &g_style.screen, 0);
    lv_obj_set_size(obj, LV_PCT(100), LV_PCT(100));
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
}

static lv_obj_t *box(lv_obj_t *parent, lv_flex_flow_t flow) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_add_style(obj, &g_style.box, 0);
    lv_obj_set_size(obj, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(obj, flow);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}

lv_obj_t *bh_ui_row(lv_obj_t *parent) {
    lv_obj_t *obj = box(parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(obj, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return obj;
}

lv_obj_t *bh_ui_column(lv_obj_t *parent) {
    return box(parent, LV_FLEX_FLOW_COLUMN);
}

lv_obj_t *bh_ui_card(lv_obj_t *parent) {
    lv_obj_t *obj = bh_ui_column(parent);
    lv_obj_add_style(obj, &g_style.card, 0);
    return obj;
}

lv_obj_t *bh_ui_label(lv_obj_t *parent, bh_ui_text_t style, const char *text) {
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, g_metrics->fonts[style], 0);
    if (style == BH_UI_TEXT_CAPTION) {
        lv_obj_set_style_text_color(label, color(bh_theme_get_active()->text_dim_color_rgb), 0);
    }
    lv_label_set_text(label, text);
    return label;
}

lv_obj_t *bh_ui_line(lv_obj_t *parent, bh_ui_text_t style, const char *text) {
    lv_obj_t *label = bh_ui_label(parent, style, text);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(label, LV_PCT(100), lv_font_get_line_height(g_metrics->fonts[style]));
    return label;
}

lv_obj_t *bh_ui_paragraph(lv_obj_t *parent, bh_ui_text_t style, const char *text) {
    lv_obj_t *label = bh_ui_label(parent, style, text);
    lv_obj_set_width(label, LV_PCT(100));
    return label;
}

static void tint(lv_obj_t *image, uint32_t rgb) {
    lv_obj_set_style_image_recolor(image, color(rgb), 0);
    lv_obj_set_style_image_recolor_opa(image, LV_OPA_COVER, 0);
}

lv_obj_t *bh_ui_icon(lv_obj_t *parent, const lv_image_dsc_t *shape) {
    lv_obj_t *image = lv_image_create(parent);
    lv_image_set_src(image, shape);
    tint(image, bh_theme_get_active()->text_color_rgb);
    return image;
}

lv_obj_t *bh_ui_badge(lv_obj_t *parent, bh_ui_state_t state, const char *text) {
    const bh_ui_theme_t *theme = bh_theme_get_active();
    uint32_t rgb = theme->text_dim_color_rgb;
    if (state == BH_UI_STATE_READY) rgb = theme->success_color_rgb;
    if (state == BH_UI_STATE_DEGRADED) rgb = theme->primary_color_rgb;
    if (state == BH_UI_STATE_UNAVAILABLE) rgb = theme->error_color_rgb;

    lv_obj_t *label = lv_label_create(parent);
    lv_obj_add_style(label, &g_style.badge, 0);
    lv_obj_set_style_text_color(label, color(rgb), 0);
    lv_obj_set_style_border_color(label, color(rgb), 0);
    lv_label_set_text(label, text);
    return label;
}

static lv_obj_t *name_and_value(lv_obj_t *parent, const char *name, const char *value) {
    lv_obj_t *row = bh_ui_row(parent);
    lv_obj_t *label = bh_ui_label(row, BH_UI_TEXT_BODY, name);
    lv_obj_set_flex_grow(label, 1);
    lv_obj_set_style_text_color(label, color(bh_theme_get_active()->text_dim_color_rgb), 0);
    (void)bh_ui_label(row, BH_UI_TEXT_BODY, value);
    return row;
}

lv_obj_t *bh_ui_info_row(lv_obj_t *parent, const char *name, const char *value) {
    if (g_metrics != &g_sizes[BH_UI_SIZE_SMALL]) return name_and_value(parent, name, value);
    lv_obj_t *column = bh_ui_column(parent);
    lv_obj_set_style_pad_gap(column, 0, 0);
    (void)bh_ui_line(column, BH_UI_TEXT_CAPTION, name);
    (void)bh_ui_line(column, BH_UI_TEXT_BODY, value);
    return column;
}

static lv_obj_t *control(lv_obj_t *parent, lv_event_cb_t clicked, void *user_data) {
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_remove_style_all(button);
    lv_obj_add_style(button, &g_style.control, 0);
    lv_obj_add_style(button, &g_style.selected, LV_STATE_CHECKED);
    lv_obj_add_style(button, &g_style.focused, LV_STATE_FOCUS_KEY);
    lv_obj_add_style(button, &g_style.pressed, LV_STATE_PRESSED);
    lv_obj_add_style(button, &g_style.disabled, LV_STATE_DISABLED);
    if (clicked != NULL) {
        lv_obj_add_event_cb(button, clicked, LV_EVENT_CLICKED, user_data);
    } else {
        lv_obj_add_state(button, LV_STATE_DISABLED);
        lv_group_remove_obj(button);
    }
    return button;
}

lv_obj_t *bh_ui_button(lv_obj_t *parent, const char *text, bool primary, lv_event_cb_t clicked, void *user_data) {
    lv_obj_t *button = control(parent, clicked, user_data);
    if (primary) lv_obj_add_style(button, &g_style.primary, 0);
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_center(label);
    return button;
}

lv_obj_t *bh_ui_tile(lv_obj_t *parent, const lv_image_dsc_t *shape, const char *text, bool wide,
                     lv_event_cb_t clicked, void *user_data) {
    lv_obj_t *tile = control(parent, clicked, user_data);
    lv_obj_set_flex_flow(tile, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(tile, wide ? LV_FLEX_ALIGN_START : LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_t *icon = bh_ui_icon(tile, shape);
    if (clicked == NULL) tint(icon, bh_theme_get_active()->text_dim_color_rgb);
    if (text != NULL) {
        lv_obj_t *label = lv_label_create(tile);
        lv_label_set_text(label, text);
    }
    return tile;
}

void bh_ui_set_selected(lv_obj_t *button, bool selected) {
    const bh_ui_theme_t *theme = bh_theme_get_active();
    lv_obj_t *icon = lv_obj_get_child(button, 0);
    lv_obj_set_state(button, LV_STATE_CHECKED, selected);
    /* A picture does not take the text colour of its parent. */
    if (lv_obj_check_type(icon, &lv_image_class)) {
        tint(icon, selected ? theme->on_primary_color_rgb : theme->text_color_rgb);
    }
}

/* A meter has the children: row with name and value, bar. A gauge has: arc with the value, name. */
lv_obj_t *bh_ui_meter(lv_obj_t *parent, const char *name) {
    lv_obj_t *meter = bh_ui_column(parent);
    lv_obj_set_style_pad_gap(meter, g_metrics->gap / 2, 0);
    (void)name_and_value(meter, name, "");
    lv_obj_t *bar = lv_bar_create(meter);
    lv_obj_remove_style_all(bar);
    lv_obj_add_style(bar, &g_style.track, LV_PART_MAIN);
    lv_obj_add_style(bar, &g_style.fill, LV_PART_INDICATOR);
    lv_obj_set_size(bar, LV_PCT(100), g_metrics->gap / 2 + 2);
    return meter;
}

lv_obj_t *bh_ui_gauge(lv_obj_t *parent, const char *name, int32_t size) {
    lv_obj_t *gauge = bh_ui_column(parent);
    lv_obj_set_size(gauge, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_align(gauge, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *arc = lv_arc_create(gauge);
    lv_obj_remove_style_all(arc);
    lv_obj_add_style(arc, &g_style.track, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_add_style(arc, &g_style.fill, LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(arc, size / 12, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, size / 12, LV_PART_INDICATOR);
    lv_obj_set_size(arc, size, size);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    lv_group_remove_obj(arc);
    lv_obj_center(bh_ui_label(arc, BH_UI_TEXT_HEADING, ""));
    (void)bh_ui_label(gauge, BH_UI_TEXT_CAPTION, name);
    return gauge;
}

void bh_ui_meter_set(lv_obj_t *meter, int32_t percent, const char *value) {
    if (percent > 100) percent = 100;
    lv_obj_t *first = lv_obj_get_child(meter, 0);
    if (lv_obj_check_type(first, &lv_arc_class)) {
        if (lv_arc_get_value(first) != LV_MAX(percent, 0)) lv_arc_set_value(first, LV_MAX(percent, 0));
        bh_ui_set_text(lv_obj_get_child(first, 0), value);
        return;
    }
    lv_obj_t *bar = lv_obj_get_child(meter, 1);
    if (lv_bar_get_value(bar) != LV_MAX(percent, 0)) lv_bar_set_value(bar, LV_MAX(percent, 0), LV_ANIM_OFF);
    bh_ui_set_text(lv_obj_get_child(first, 1), value);
}

void bh_ui_set_text(lv_obj_t *label, const char *text) {
    if (lv_strcmp(lv_label_get_text(label), text) != 0) lv_label_set_text(label, text);
}

static void close_menu(lv_event_t *event) {
    lv_obj_t *all = lv_event_get_user_data(event);
    /* Later, because the object that was clicked is a part of it */
    lv_obj_delete_async(all);
}

void bh_ui_menu(lv_point_t at, const char *const *items, uint32_t count, lv_event_cb_t chosen,
                void *user_data) {
    lv_obj_t *all = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(all);
    lv_obj_set_size(all, LV_PCT(100), LV_PCT(100));
    lv_obj_add_event_cb(all, close_menu, LV_EVENT_CLICKED, all);
    lv_obj_t *menu = bh_ui_card(all);
    lv_obj_set_size(menu, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(menu, bh_ui_gap() / 2, 0);
    lv_obj_set_style_pad_row(menu, bh_ui_gap() / 2, 0);
    for (uint32_t i = 0; i < count; ++i) {
        lv_obj_t *item = bh_ui_button(menu, items[i], false, chosen, user_data);
        lv_obj_add_event_cb(item, close_menu, LV_EVENT_CLICKED, all);
    }
    lv_obj_update_layout(menu);
    const int32_t width = lv_obj_get_content_width(menu); /* of the widest item */
    for (uint32_t i = 0; i < count; ++i) lv_obj_set_width(lv_obj_get_child(menu, (int32_t)i), width);
    lv_obj_set_pos(menu, LV_MAX(0, LV_MIN(at.x, lv_obj_get_width(all) - lv_obj_get_width(menu))),
                   LV_MAX(0, LV_MIN(at.y, lv_obj_get_height(all) - lv_obj_get_height(menu))));
}

uint32_t bh_ui_menu_choice(lv_event_t *event) {
    return (uint32_t)lv_obj_get_index(lv_event_get_current_target_obj(event));
}
