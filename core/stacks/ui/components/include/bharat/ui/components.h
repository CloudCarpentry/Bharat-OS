/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_UI_COMPONENTS_H
#define BHARAT_UI_COMPONENTS_H

#include "bharat/ui/theme.h"
#include "lvgl.h"

/* Building blocks for LVGL screens in the colours of the active theme. They keep no state of
 * their own: LVGL frees them together with their parent. */

typedef enum {
    BH_UI_TEXT_TITLE = 0,
    BH_UI_TEXT_HEADING,
    BH_UI_TEXT_BODY,
    BH_UI_TEXT_CAPTION, /* in the dim text colour */
    BH_UI_TEXT_COUNT
} bh_ui_text_t;

typedef enum {
    BH_UI_STATE_NEUTRAL = 0,
    BH_UI_STATE_READY,
    BH_UI_STATE_DEGRADED,
    BH_UI_STATE_UNAVAILABLE,
} bh_ui_state_t;

typedef enum {
    BH_UI_SIZE_SMALL = 0, /* watch */
    BH_UI_SIZE_NORMAL,
    BH_UI_SIZE_LARGE, /* dense screens, or screens that are far from the eyes */
} bh_ui_size_t;

/* Takes the colours of the active theme. Call it before the first screen and after each change
 * of theme or size, then build the screens again. */
void bh_ui_style_init(bh_ui_size_t size);

int32_t bh_ui_gap(void);            /* space between two blocks */
int32_t bh_ui_control_height(void); /* smallest height of something to touch */

void bh_ui_screen(lv_obj_t *obj);           /* background and text colour of a whole screen */
lv_obj_t *bh_ui_row(lv_obj_t *parent);      /* invisible, full width, children side by side */
lv_obj_t *bh_ui_column(lv_obj_t *parent);   /* invisible, full width, children below each other */
lv_obj_t *bh_ui_card(lv_obj_t *parent);     /* a column on the surface colour */
lv_obj_t *bh_ui_label(lv_obj_t *parent, bh_ui_text_t style, const char *text); /* as wide as the text */
lv_obj_t *bh_ui_line(lv_obj_t *parent, bh_ui_text_t style, const char *text); /* full width, cut with ... */
lv_obj_t *bh_ui_paragraph(lv_obj_t *parent, bh_ui_text_t style, const char *text); /* full width, wrapped */
lv_obj_t *bh_ui_icon(lv_obj_t *parent, const lv_image_dsc_t *shape); /* lvgl_a8, in the text colour */
lv_obj_t *bh_ui_badge(lv_obj_t *parent, bh_ui_state_t state, const char *text);
/* A name with its value beside it, or below it in the small size. */
lv_obj_t *bh_ui_info_row(lv_obj_t *parent, const char *name, const char *value);

lv_obj_t *bh_ui_button(lv_obj_t *parent, const char *text, bool primary, lv_event_cb_t clicked, void *user_data);
/* An icon above its name, or beside it when the tile is wide. Without clicked it is switched off. */
lv_obj_t *bh_ui_tile(lv_obj_t *parent, const lv_image_dsc_t *shape, const char *text, bool wide,
                     lv_event_cb_t clicked, void *user_data);
void bh_ui_set_selected(lv_obj_t *button, bool selected);

/* A list to choose from, above everything else. at: a place on the screen, near which it opens.
 * chosen gets the number of the item from bh_ui_menu_choice(). A click beside it closes it. */
void bh_ui_menu(lv_point_t at, const char *const *items, uint32_t count, lv_event_cb_t chosen,
                void *user_data);
uint32_t bh_ui_menu_choice(lv_event_t *event);

/* A name, a value and a bar. percent below 0 means that the value is not known. */
lv_obj_t *bh_ui_meter(lv_obj_t *parent, const char *name);
/* The same as a ring of size pixels. */
lv_obj_t *bh_ui_gauge(lv_obj_t *parent, const char *name, int32_t size);
void bh_ui_meter_set(lv_obj_t *meter_or_gauge, int32_t percent, const char *value);

/* Changes a label only if the text differs, so that an unchanged screen is not drawn again. */
void bh_ui_set_text(lv_obj_t *label, const char *text);

#endif /* BHARAT_UI_COMPONENTS_H */
