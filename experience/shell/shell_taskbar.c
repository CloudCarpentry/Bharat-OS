/* SPDX-License-Identifier: MIT */
#include "shell_taskbar.h"

#include "bharat/ui/components.h"
#include "bharat/ui/images.h"
#include "bharat/uapi/bootstrap/service_launch.h"

#define ASK_AGAIN_MS 200U
#define START_LASTS_MS 30000U  /* the longest time that a program gets to show its window */
#define FAILURE_SHOWN_MS 5000U
#define START_BUTTON_WIDTH 72
#define WINDOW_BUTTON_WIDTH 190

typedef struct {
    int32_t id;
    const char *title; /* also that of its window */
    const lv_image_dsc_t *icon;
    bool dock;
    bool settings;
} program_t;

static const program_t programs[] = {
    {BH_PROGRAM_TERMINAL, "Terminal", &bh_image_icon_terminal_32x32_lvgl_a8, true, false},
    {BH_PROGRAM_NOTES, "Notes", &bh_image_icon_notes_32x32_lvgl_a8, true, false},
    {BH_PROGRAM_MONITOR, "Monitor", &bh_image_icon_diagnostics_32x32_lvgl_a8, true, false},
    {BH_PROGRAM_PICTURES, "Pictures", &bh_image_icon_pictures_32x32_lvgl_a8, true, false},
    {0, "Settings", &bh_image_icon_settings_32x32_lvgl_a8, true, true},
    {BH_PROGRAM_UPTIME, "Uptime", &bh_image_icon_clock_32x32_lvgl_a8, false, false},
};
#define PROGRAMS (sizeof(programs) / sizeof(programs[0]))

typedef enum { START_NONE, START_ASK, START_WAIT, START_FAILED } start_state_t;
static struct {
    start_state_t state;
    uint32_t since_ms;
} starts[PROGRAMS];

static bh_shell_desktop_t desktop;
static bool has_desktop;
static lv_obj_t *bar, *start_button, *window_list, *menu;
static lv_obj_t *dock_buttons[PROGRAMS];
static lv_timer_t *start_timer;
static uint64_t window_before_menu; /* it gets the focus back */
static bh_shell_window_t windows[BH_SHELL_MAX_WINDOWS];
static size_t window_count;

static void start_program(size_t number);
static const bh_shell_window_t *find_window(const char *title);

void bh_shell_set_desktop(const bh_shell_desktop_t *provider) {
    has_desktop = provider != NULL;
    desktop = has_desktop ? *provider : (bh_shell_desktop_t){0};
    lv_memzero(starts, sizeof(starts));
}

static void dock_event(lv_event_t *event) {
    const size_t number = (size_t)(uintptr_t)lv_event_get_user_data(event);
    if (programs[number].settings) {
        start_program(number);
        return;
    }
    window_count = desktop.windows(windows, desktop.context);
    const bh_shell_window_t *window = find_window(programs[number].title);
    if (window != NULL && !window->closing) {
        desktop.control(window->handle, window->focused ? BH_SHELL_WINDOW_MINIMIZE : BH_SHELL_WINDOW_ACTIVATE,
                        desktop.context);
        return;
    }
    start_program(number);
}

int32_t bh_shell_taskbar_height(void) {
    return has_desktop ? bh_ui_control_height() + bh_ui_gap() : 0;
}

static void update_front(void) {
    bh_shell_area_t area = {0};
    if (!has_desktop) return;
    if (menu != NULL) {
        lv_area_t coords;
        lv_obj_get_coords(menu, &coords);
        area = (bh_shell_area_t){(uint32_t)coords.x1, (uint32_t)coords.y1, (uint32_t)lv_area_get_width(&coords),
                                 (uint32_t)lv_area_get_height(&coords)};
    }
    desktop.set_front(bar != NULL ? (uint32_t)bh_shell_taskbar_height() : 0U, menu != NULL ? &area : NULL,
                      desktop.context);
}

static const bh_shell_window_t *find_window(const char *title) {
    for (size_t i = 0; i < window_count; ++i) {
        if (lv_strcmp(windows[i].title, title) == 0) return &windows[i];
    }
    return NULL;
}

static uint64_t focused_window(void) {
    for (size_t i = 0; i < window_count; ++i) {
        if (windows[i].focused) return windows[i].handle;
    }
    return BH_SHELL_DESKTOP_WINDOW;
}

/* ---- the menu ---- */

static void close_menu(void) {
    if (menu == NULL) return;
    /* Later, because the object that was clicked may be a part of it */
    lv_obj_delete_async(lv_obj_get_parent(menu));
    menu = NULL;
    lv_group_focus_freeze(bh_shell_navigation_group(), false);
    if (start_button != NULL) lv_group_focus_obj(start_button);
    update_front();
}

static void leave_menu(void) {
    close_menu();
    if (window_before_menu != BH_SHELL_DESKTOP_WINDOW) {
        desktop.control(window_before_menu, BH_SHELL_WINDOW_ACTIVATE, desktop.context);
    }
}

static void beside_event(lv_event_t *event) {
    (void)event;
    close_menu();
}

static void start_program(size_t number) {
    if (programs[number].settings) {
        if (desktop.settings != NULL) desktop.settings(desktop.context);
        return;
    }
    window_count = desktop.windows(windows, desktop.context);
    const bh_shell_window_t *window = find_window(programs[number].title);
    if (window != NULL && !window->closing) {
        desktop.control(window->handle, BH_SHELL_WINDOW_ACTIVATE, desktop.context);
        return;
    }
    starts[number].state = START_ASK;
    starts[number].since_ms = lv_tick_get();
    lv_timer_resume(start_timer);
    lv_timer_ready(start_timer);
}

void bh_shell_taskbar_start_program(int32_t id) {
    for (size_t i = 0; has_desktop && i < PROGRAMS; ++i) {
        if (programs[i].id == id) start_program(i);
    }
}

static void program_event(lv_event_t *event) {
    close_menu();
    start_program((size_t)(uintptr_t)lv_event_get_user_data(event));
}

static void focus_item(int32_t number) {
    lv_group_t *group = bh_shell_navigation_group();
    lv_group_focus_freeze(group, false);
    lv_group_focus_obj(lv_obj_get_child(menu, number));
    lv_group_focus_freeze(group, true); /* so that Tab does not leave the menu */
}

static void menu_key_event(lv_event_t *event) {
    const int32_t count = (int32_t)lv_obj_get_child_count(menu);
    const int32_t number = lv_obj_get_index(lv_event_get_current_target_obj(event));
    switch (lv_event_get_key(event)) {
    case LV_KEY_ESC: leave_menu(); break;
    case LV_KEY_DOWN:
    case LV_KEY_RIGHT: focus_item((number + 1) % count); break;
    case LV_KEY_UP:
    case LV_KEY_LEFT: focus_item((number + count - 1) % count); break;
    default: break;
    }
}

static void open_menu(void) {
    window_count = desktop.windows(windows, desktop.context);
    window_before_menu = focused_window();

    lv_obj_t *all = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(all);
    lv_obj_set_size(all, LV_PCT(100), lv_display_get_vertical_resolution(NULL) - bh_shell_taskbar_height());
    lv_obj_add_event_cb(all, beside_event, LV_EVENT_CLICKED, NULL);
    menu = bh_ui_card(all);
    lv_obj_set_size(menu, 240, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(menu, 0, 0); /* the display broker copies a rectangle */
    lv_obj_set_style_pad_all(menu, bh_ui_gap() / 2, 0);
    lv_obj_set_style_pad_row(menu, bh_ui_gap() / 2, 0);
    for (size_t i = 0; i < PROGRAMS; ++i) {
        lv_obj_t *item = bh_ui_tile(menu, programs[i].icon, programs[i].title, true, program_event,
                                    (void *)(uintptr_t)i);
        lv_obj_set_width(item, LV_PCT(100));
        lv_obj_set_style_border_width(item, 0, 0);
        lv_obj_add_event_cb(item, menu_key_event, LV_EVENT_KEY, NULL);
    }
    lv_obj_align(menu, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_update_layout(all);
    focus_item(0);
    /* The keys are for the menu now */
    desktop.control(BH_SHELL_DESKTOP_WINDOW, BH_SHELL_WINDOW_ACTIVATE, desktop.context);
    update_front();
}

void bh_shell_toggle_menu(void) {
    if (bar == NULL) return;
    if (menu != NULL) {
        leave_menu();
    } else {
        open_menu();
    }
}

static void start_event(lv_event_t *event) {
    (void)event;
    bh_shell_toggle_menu();
}

static void bar_key_event(lv_event_t *event) {
    lv_group_t *group = bh_shell_navigation_group();
    switch (lv_event_get_key(event)) {
    case LV_KEY_DOWN:
    case LV_KEY_RIGHT: lv_group_focus_next(group); break;
    case LV_KEY_UP:
    case LV_KEY_LEFT: lv_group_focus_prev(group); break;
    default: break;
    }
}

/* ---- the windows ---- */

static void window_event(lv_event_t *event) {
    const size_t number = (size_t)(uintptr_t)lv_event_get_user_data(event);
    if (number >= window_count) return;
    const uint64_t handle = windows[number].handle;
    close_menu();
    /* The answer to the last click may not have come yet, so ask what the window is now */
    bh_shell_window_t now[BH_SHELL_MAX_WINDOWS];
    const size_t count = desktop.windows(now, desktop.context);
    for (size_t i = 0; i < count; ++i) {
        if (now[i].handle != handle) continue;
        desktop.control(handle, now[i].focused ? BH_SHELL_WINDOW_MINIMIZE : BH_SHELL_WINDOW_ACTIVATE,
                        desktop.context);
        return;
    }
}

static lv_obj_t *add_window_button(const char *text, lv_event_cb_t clicked, size_t number) {
    lv_obj_t *button = bh_ui_button(window_list, text, false, clicked, (void *)(uintptr_t)number);
    lv_obj_t *label = lv_obj_get_child(button, 0);
    lv_obj_set_flex_grow(button, 1);
    lv_obj_set_style_max_width(button, WINDOW_BUTTON_WIDTH, 0);
    lv_obj_set_width(label, LV_PCT(100));
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(label, lv_font_get_line_height(lv_obj_get_style_text_font(label, 0)));
    lv_obj_add_event_cb(button, bar_key_event, LV_EVENT_KEY, NULL);
    return button;
}

static void show_window_states(void) {
    const bh_ui_theme_t *theme = bh_theme_get_active();
    for (size_t i = 0; i < window_count; ++i) {
        lv_obj_t *button = lv_obj_get_child(window_list, (int32_t)i);
        bh_ui_set_selected(button, windows[i].focused);
        if (windows[i].minimized) {
            lv_obj_set_style_text_color(button, lv_color_hex(theme->text_dim_color_rgb), 0);
            lv_obj_set_style_bg_opa(button, LV_OPA_TRANSP, 0);
        } else {
            (void)lv_obj_remove_local_style_prop(button, LV_STYLE_TEXT_COLOR, 0);
            (void)lv_obj_remove_local_style_prop(button, LV_STYLE_BG_OPA, 0);
        }
    }
    for (size_t i = 0; i < PROGRAMS; ++i) {
        if (!programs[i].dock || dock_buttons[i] == NULL) continue;
        const bh_shell_window_t *window = find_window(programs[i].title);
        const bool running = window != NULL && !window->closing;
        bh_ui_set_selected(dock_buttons[i], running && window->focused);
        lv_obj_set_style_border_width(dock_buttons[i], running ? 1 : 0, 0);
        lv_obj_set_style_border_color(dock_buttons[i], lv_color_hex(theme->primary_color_rgb), 0);
    }
}

static void fill_window_list(void) {
    static const char *const states[] = {[START_ASK] = "Starting %s", [START_WAIT] = "Starting %s",
                                         [START_FAILED] = "%s did not start"};
    char text[48];

    lv_obj_clean(window_list);
    for (size_t i = 0; i < window_count; ++i) (void)add_window_button(windows[i].title, window_event, i);
    show_window_states();
    for (size_t i = 0; i < PROGRAMS; ++i) {
        if (starts[i].state == START_NONE) continue;
        (void)lv_snprintf(text, sizeof(text), states[starts[i].state], programs[i].title);
        lv_obj_t *button = add_window_button(text, NULL, 0);
        if (starts[i].state == START_FAILED) {
            lv_obj_set_style_min_width(button, WINDOW_BUTTON_WIDTH, 0);
        }
    }
}

void bh_shell_windows_changed(void) {
    if (bar == NULL) return;
    bh_shell_window_t now[BH_SHELL_MAX_WINDOWS];
    const size_t count = desktop.windows(now, desktop.context);
    bool same_buttons = count == window_count;
    for (size_t i = 0; i < count; ++i) {
        same_buttons = same_buttons && now[i].handle == windows[i].handle &&
                       lv_strcmp(now[i].title, windows[i].title) == 0;
        windows[i] = now[i];
    }
    window_count = count;
    for (size_t i = 0; i < PROGRAMS; ++i) {
        const bh_shell_window_t *window = find_window(programs[i].title);
        if (window == NULL || window->closing || starts[i].state == START_NONE) continue;
        starts[i].state = START_NONE;
        same_buttons = false;
    }
    if (menu != NULL && focused_window() != BH_SHELL_DESKTOP_WINDOW) close_menu(); /* a click there */
    /* A new button would not know that it is pressed, and the click would be lost */
    if (same_buttons) {
        show_window_states();
    } else {
        fill_window_list();
    }
}

/* init takes one request at a time, and none before it has finished the boot */
static void follow_starts(lv_timer_t *timer) {
    bool any = false, changed = false;
    for (size_t i = 0; i < PROGRAMS; ++i) {
        const start_state_t before = starts[i].state;
        const uint32_t elapsed = lv_tick_elaps(starts[i].since_ms);
        if (before == START_NONE) continue;
        if (before == START_FAILED) {
            if (elapsed >= FAILURE_SHOWN_MS) starts[i].state = START_NONE;
        } else if (elapsed >= START_LASTS_MS) {
            starts[i].state = START_FAILED;
            starts[i].since_ms = lv_tick_get();
        } else if (before == START_ASK && desktop.start(programs[i].id, desktop.context)) {
            starts[i].state = START_WAIT;
        }
        changed = changed || starts[i].state != before || elapsed < ASK_AGAIN_MS;
        any = any || starts[i].state != START_NONE;
    }
    if (changed && bar != NULL) fill_window_list();
    if (!any) lv_timer_pause(timer);
}

/* ---- the bar ---- */

void bh_shell_taskbar_remove(void) {
    if (bar == NULL) return;
    lv_obj_t *old = bar;
    bar = start_button = window_list = NULL;
    lv_memzero(dock_buttons, sizeof(dock_buttons));
    close_menu();
    lv_obj_delete(old);
}

void bh_shell_taskbar_create(lv_obj_t *(*add_logo)(lv_obj_t *parent)) {
    if (!has_desktop) return;
    if (start_timer == NULL) {
        start_timer = lv_timer_create(follow_starts, ASK_AGAIN_MS, NULL);
        lv_timer_pause(start_timer);
    }
    bar = bh_ui_row(lv_screen_active());
    lv_obj_set_height(bar, bh_shell_taskbar_height());
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_align(bar, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(bh_theme_get_active()->surface_color_rgb), 0);
    lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(bar, 1, 0);
    lv_obj_set_style_border_color(bar, lv_color_hex(bh_theme_get_active()->text_dim_color_rgb), 0);
    lv_obj_set_style_pad_hor(bar, bh_ui_gap() / 2, 0);

    start_button = bh_ui_button(bar, "Apps", false, start_event, NULL);
    lv_obj_set_size(start_button, START_BUTTON_WIDTH, bh_ui_control_height());
    lv_obj_set_flex_flow(start_button, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(start_button, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_move_to_index(add_logo(start_button), 0);
    lv_obj_set_style_pad_ver(start_button, 0, 0);
    lv_obj_add_event_cb(start_button, bar_key_event, LV_EVENT_KEY, NULL);

    for (size_t i = 0; i < PROGRAMS; ++i) {
        if (!programs[i].dock) continue;
        lv_obj_t *button = bh_ui_tile(bar, programs[i].icon, programs[i].title, false, dock_event,
                                      (void *)(uintptr_t)i);
        lv_obj_set_width(button, 68);
        lv_obj_set_height(button, bh_ui_control_height());
        lv_obj_set_flex_align(button, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_all(button, 0, 0);
        lv_obj_set_style_pad_row(button, 0, 0);
        lv_obj_add_event_cb(button, bar_key_event, LV_EVENT_KEY, NULL);
        dock_buttons[i] = button;
    }

    window_list = bh_ui_row(bar);
    lv_obj_set_flex_grow(window_list, 1);
    window_count = desktop.windows(windows, desktop.context);
    fill_window_list();
    show_window_states();
    update_front();
}

void bh_shell_taskbar_theme_changed(uint32_t theme) {
    if (has_desktop) desktop.set_theme(theme, desktop.context);
}
