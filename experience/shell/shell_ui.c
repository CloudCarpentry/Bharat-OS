/* SPDX-License-Identifier: MIT */
#include "bharat_shell.h"
#include "shell_layout.h"
#include "shell_taskbar.h"
#include "bharat/ui/components.h"
#include "bharat/ui/images.h"
#include "bharat/uapi/boot/boot_events.h"
#include "bharat/uapi/bootstrap/service_launch.h"

#define HISTORY_DEPTH 8
#define MAX_TILE_COLUMNS 6
#define MAX_PAIRS 2
#define LIVE_PERIOD_MS 1000U
#define SPLASH_PERIOD_MS 200U
/* The splash stays long enough to be read, and does not wait for ever for a boot that says nothing. */
#define SPLASH_MIN_MS 800U
#define SPLASH_MAX_MS 3000U
#define MAX_HOME_ROWS 5
#define NOT_AVAILABLE "Not available"

typedef struct {
    bh_shell_screen_id_t id;
    const char *name;
    const lv_image_dsc_t *icon;
    const lv_image_dsc_t *large_icon;
} entry_t;

#define ICON(name) &bh_image_##name##_32x32_lvgl_a8, &bh_image_##name##_48x48_lvgl_a8

static const entry_t entries[] = {
    {BH_SHELL_SCREEN_LAUNCHER, "Home", ICON(icon_home)},
    {BH_SHELL_SCREEN_SYSTEM, "System", ICON(icon_processor)},
    {BH_SHELL_SCREEN_DEVICES, "Devices", ICON(icon_storage)},
    {BH_SHELL_SCREEN_DIAGNOSTICS, "Diagnostics", ICON(icon_diagnostics)},
    {BH_SHELL_SCREEN_SETTINGS, "Settings", ICON(icon_settings)},
};
#define ENTRY_COUNT (sizeof(entries) / sizeof(entries[0]))

static bh_shell_screen_id_t history[HISTORY_DEPTH];
static size_t history_count;
static bh_shell_screen_id_t current_screen = BH_SHELL_SCREEN_SPLASH;
static bh_shell_layout_t layout;
static bh_ui_size_t text_size;
static bool round_screen;
static uint32_t splash_start_ms;
static lv_obj_t *root;
static lv_obj_t *pairs[MAX_PAIRS];
static size_t pair_count;
static lv_timer_t *live_timer;
static lv_group_t *navigation_group;
static bh_shell_mobile_hook_t g_mobile_hook;
static bh_boot_event_snapshot_t boot_events; /* 4 KB, too much for a small stack */

void bh_shell_set_mobile_hook(bh_shell_mobile_hook_t hook) {
    g_mobile_hook = hook;
}

/* The parts of the current screen that change while it is shown; NULL if it does not have them */
static struct {
    lv_obj_t *uptime, *clock, *network, *power, *cpu, *memory, *battery, *boot_bar, *boot_text;
} live;

static void show(bh_shell_screen_id_t target);

static void key_event(lv_event_t *event) {
    switch (lv_event_get_key(event)) {
    case LV_KEY_ESC: (void)bh_shell_navigate_back(); break;
    case LV_KEY_DOWN:
    case LV_KEY_RIGHT: lv_group_focus_next(navigation_group); break;
    case LV_KEY_UP:
    case LV_KEY_LEFT: lv_group_focus_prev(navigation_group); break;
    default: break;
    }
}

static void scroll_key_event(lv_event_t *event) {
    if (lv_event_get_key(event) == LV_KEY_ESC) (void)bh_shell_navigate_back();
}

static void navigation_event(lv_event_t *event) {
    (void)bh_shell_navigate((bh_shell_screen_id_t)(uintptr_t)lv_event_get_user_data(event));
}

static void terminal_event(lv_event_t *event) {
    (void)event;
    bh_shell_taskbar_start_program(BH_PROGRAM_TERMINAL);
}

static void quick_settings_event(lv_event_t *event) {
    (void)event;
    (void)bh_shell_navigate(BH_SHELL_SCREEN_SETTINGS);
}

static void back_event(lv_event_t *event) {
    (void)event;
    (void)bh_shell_navigate_back();
}

static void theme_event(lv_event_t *event) {
    const uint32_t theme = (uint32_t)(uintptr_t)lv_event_get_user_data(event);
    (void)bh_theme_select((bh_theme_id_t)theme);
    bh_shell_reload();
    bh_shell_taskbar_theme_changed(theme);
}

/* ---- pictures that depend on the theme ---- */

static bool is_light(uint32_t rgb) {
    return ((rgb >> 16 & 0xFFU) * 3U + (rgb >> 8 & 0xFFU) * 6U + (rgb & 0xFFU)) > 1280U;
}

static lv_obj_t *add_picture(lv_obj_t *parent, const lv_image_dsc_t *dark, const lv_image_dsc_t *light,
                             const lv_image_dsc_t *shape) {
    lv_obj_t *image = lv_image_create(parent);
    if (bh_theme_selected() == BH_THEME_MONOCHROME) {
        lv_image_set_src(image, shape);
        lv_obj_set_style_image_recolor(image, lv_color_hex(bh_theme_get_active()->text_color_rgb), 0);
        lv_obj_set_style_image_recolor_opa(image, LV_OPA_COVER, 0);
    } else {
        lv_image_set_src(image, is_light(bh_theme_get_active()->bg_color_rgb) ? light : dark);
    }
    return image;
}

static const lv_image_dsc_t *icon_of(const entry_t *entry) {
    return text_size == BH_UI_SIZE_LARGE ? entry->large_icon : entry->icon;
}

static lv_obj_t *add_small_logo(lv_obj_t *parent) {
    return add_picture(parent, &bh_image_logo_small_32x32_lvgl_i8, &bh_image_logo_small_light_32x32_lvgl_i8,
                       &bh_image_logo_monochrome_32x32_lvgl_a8);
}

static lv_obj_t *add_anku(lv_obj_t *parent, const lv_image_dsc_t *pose) {
    return add_picture(parent, pose, pose, &bh_image_anku_monochrome_96x96_lvgl_a8);
}

/* ---- the data ---- */

static void set_percent(lv_obj_t *meter, bool known, uint32_t percent) {
    char text[16];
    if (meter == NULL) return;
    if (known) {
        (void)lv_snprintf(text, sizeof(text), "%u%%", (unsigned)percent);
        bh_ui_meter_set(meter, (int32_t)LV_MIN(percent, 100U), text);
    } else {
        /* A ring has little room. */
        const bool gauge = lv_obj_check_type(lv_obj_get_child(meter, 0), &lv_arc_class);
        bh_ui_meter_set(meter, -1, gauge ? "No data" : NOT_AVAILABLE);
    }
}

static const bh_boot_event_record_t *find_failure(void) {
    for (uint32_t i = 0; i < boot_events.count; ++i) {
        const bh_boot_event_record_t *event = &boot_events.events[i];
        if (event->stage == BH_BOOT_STAGE_FAILURE || event->status == BH_BOOT_STATUS_ERROR) return event;
    }
    return NULL;
}

static void read_boot_events(void) {
    bh_shell_boot_events(&boot_events);
}

static void refresh_live(void) {
    bh_shell_system_info_t info;
    char text[32];
    bh_shell_snapshot(&info);
    if (live.uptime != NULL) {
        if ((info.known & BH_SHELL_KNOWS_UPTIME) != 0U) {
            (void)lv_snprintf(text, sizeof(text), "Up %02u:%02u:%02u", (unsigned)(info.uptime_seconds / 3600U),
                              (unsigned)(info.uptime_seconds / 60U % 60U), (unsigned)(info.uptime_seconds % 60U));
            bh_ui_set_text(live.uptime, text);
        } else {
            bh_ui_set_text(live.uptime, "");
        }
    }
    if (live.clock != NULL) bh_ui_set_text(live.clock, "Time unavailable");
    if (live.network != NULL) bh_ui_set_text(live.network, "Network unavailable");
    if (live.power != NULL) {
        if ((info.known & BH_SHELL_KNOWS_BATTERY) != 0U) {
            (void)lv_snprintf(text, sizeof(text), "Battery %u%%", (unsigned)info.battery_percent);
            bh_ui_set_text(live.power, text);
        } else {
            bh_ui_set_text(live.power, "Power unavailable");
        }
    }
    const bool memory = (info.known & BH_SHELL_KNOWS_MEMORY) != 0U && info.memory_total_mb != 0U;
    set_percent(live.cpu, (info.known & BH_SHELL_KNOWS_CPU_LOAD) != 0U, info.cpu_load_percent);
    set_percent(live.memory, memory,
                memory ? (uint32_t)((uint64_t)info.memory_used_mb * 100U / info.memory_total_mb) : 0U);
    set_percent(live.battery, (info.known & BH_SHELL_KNOWS_BATTERY) != 0U, info.battery_percent);
}

static void refresh_splash(void) {
    const uint32_t shown_ms = lv_tick_elaps(splash_start_ms);
    uint32_t reached = 0;
    char text[160] = "Starting";

    read_boot_events();
    for (uint32_t i = 0; i < boot_events.count; ++i) {
        if (boot_events.events[i].stage <= BH_BOOT_STAGE_READY) {
            reached = LV_MAX(reached, (uint32_t)boot_events.events[i].stage);
        }
    }
    if (boot_events.count > 0U) {
        const bh_boot_event_record_t *last = &boot_events.events[boot_events.count - 1U];
        (void)lv_snprintf(text, sizeof(text), "%s: %s", last->component, last->message);
    }
    if (live.boot_text != NULL) bh_ui_set_text(live.boot_text, text);
    if (live.boot_bar != NULL) lv_bar_set_value(live.boot_bar, (int32_t)reached, LV_ANIM_OFF);

    if (shown_ms < SPLASH_MIN_MS) return;
    if (boot_events.count > 0U && boot_events.events[boot_events.count - 1U].stage == BH_BOOT_STAGE_FAILURE) {
        show(BH_SHELL_SCREEN_RECOVERY);
    } else if (reached == BH_BOOT_STAGE_READY || shown_ms >= SPLASH_MAX_MS) {
        show(BH_SHELL_SCREEN_LAUNCHER);
    }
}

static void live_event(lv_timer_t *timer) {
    (void)timer;
    if (current_screen == BH_SHELL_SCREEN_SPLASH) {
        refresh_splash();
    } else {
        refresh_live();
    }
}

/* ---- blocks that several screens use ---- */

static void add_meters(lv_obj_t *parent) {
    live.cpu = bh_ui_meter(parent, "Processor");
    live.memory = bh_ui_meter(parent, "Memory");
    bh_shell_system_info_t info;
    bh_shell_snapshot(&info);
    /* A desktop has no battery, so do not list it as missing. */
    if ((info.known & BH_SHELL_KNOWS_BATTERY) != 0U) live.battery = bh_ui_meter(parent, "Battery");
}

static void add_gauges(lv_obj_t *parent) {
    const int32_t size = lv_display_get_vertical_resolution(NULL) * 2 / 5;
    lv_obj_t *row = bh_ui_row(parent);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    live.cpu = bh_ui_gauge(row, "Processor", size);
    live.memory = bh_ui_gauge(row, "Memory", size);
    live.battery = bh_ui_gauge(row, "Battery", size);
}

/* Two cards beside each other. equalize_pairs() gives them the same height. */
static void add_pair(lv_obj_t *parent, uint8_t left_share, uint8_t right_share, lv_obj_t *cards[2]) {
    lv_obj_t *row = bh_ui_row(parent);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    for (int i = 0; i < 2; ++i) {
        cards[i] = bh_ui_card(row);
        lv_obj_set_flex_grow(cards[i], i == 0 ? left_share : right_share);
    }
    if (pair_count < MAX_PAIRS) pairs[pair_count++] = row;
}

static void equalize_pairs(void) {
    for (size_t i = 0; i < pair_count; ++i) {
        lv_obj_t *left = lv_obj_get_child(pairs[i], 0), *right = lv_obj_get_child(pairs[i], 1);
        const int32_t height = LV_MAX(lv_obj_get_height(left), lv_obj_get_height(right));
        lv_obj_set_style_min_height(left, height, 0);
        lv_obj_set_style_min_height(right, height, 0);
    }
}

static void add_tiles(lv_obj_t *parent) {
    /* Files needs a service that does not exist yet, so it is switched off. The terminal is a
     * program with a window, so it is there where windows are. */
    static const entry_t planned[] = {
        {BH_SHELL_SCREEN_COUNT, "Files", ICON(icon_files)},
        {BH_SHELL_SCREEN_COUNT, "Terminal", ICON(icon_terminal)},
    };
    /* LVGL keeps the pointers, so the lists must stay. */
    static const int32_t rows[] = {LV_GRID_CONTENT, LV_GRID_CONTENT, LV_GRID_CONTENT, LV_GRID_CONTENT,
                                   LV_GRID_CONTENT, LV_GRID_CONTENT, LV_GRID_TEMPLATE_LAST};
    static int32_t columns[MAX_TILE_COLUMNS + 1];
    const uint32_t count = LV_MIN(layout.tile_columns, MAX_TILE_COLUMNS);
    for (uint32_t i = 0; i < count; ++i) columns[i] = LV_GRID_FR(1);
    columns[count] = LV_GRID_TEMPLATE_LAST;
    lv_obj_t *grid = bh_ui_row(parent);
    lv_obj_set_grid_dsc_array(grid, columns, rows);
    for (size_t i = 1; i < ENTRY_COUNT + 2U; ++i) {
        const entry_t *entry = i < ENTRY_COUNT ? &entries[i] : &planned[i - ENTRY_COUNT];
        const bool is_terminal = i == ENTRY_COUNT + 1U;
        lv_event_cb_t clicked = NULL;
        if (entry->id != BH_SHELL_SCREEN_COUNT) clicked = navigation_event;
        if (is_terminal && bh_shell_taskbar_height() != 0) clicked = terminal_event;
        lv_obj_t *tile = bh_ui_tile(grid, icon_of(entry), entry->name, layout.kind == BH_LAYOUT_WATCH,
                                    clicked, (void *)(uintptr_t)entry->id);
        const uint32_t place = (uint32_t)i - 1U;
        lv_obj_set_grid_cell(tile, LV_GRID_ALIGN_STRETCH, (int32_t)(place % count), 1, LV_GRID_ALIGN_STRETCH,
                             (int32_t)(place / count), 1);
        if (layout.kind != BH_LAYOUT_WATCH && layout.kind != BH_LAYOUT_CAR) lv_obj_set_style_pad_ver(tile, bh_ui_gap(), 0);
        lv_obj_add_event_cb(tile, key_event, LV_EVENT_KEY, NULL);
    }
}

static void add_button(lv_obj_t *parent, const char *text, bool primary, lv_event_cb_t clicked, uintptr_t value) {
    lv_obj_t *button = bh_ui_button(parent, text, primary, clicked, (void *)value);
    lv_obj_add_event_cb(button, key_event, LV_EVENT_KEY, NULL);
}

static const char *text_or_missing(const char *text) {
    return text != NULL && text[0] != '\0' ? text : NOT_AVAILABLE;
}

static void add_devices(lv_obj_t *card, size_t most) {
    static const char *const names[] = {"Ready", "Degraded", "Unavailable", "Found"};
    static const bh_ui_state_t states[] = {BH_UI_STATE_READY, BH_UI_STATE_DEGRADED, BH_UI_STATE_UNAVAILABLE,
                                           BH_UI_STATE_NEUTRAL};
    size_t count = 0;
    const bh_shell_device_t *devices = bh_shell_devices(&count);
    if (count == 0U) {
        (void)bh_ui_paragraph(card, BH_UI_TEXT_BODY, "No device list is available.");
        return;
    }
    for (size_t i = 0; i < LV_MIN(count, most); ++i) {
        const uint32_t state = (uint32_t)devices[i].state <= BH_SHELL_DEVICE_FOUND ? (uint32_t)devices[i].state
                                                                                  : BH_SHELL_DEVICE_UNAVAILABLE;
        lv_obj_t *row = bh_ui_row(card);
        lv_obj_t *words = bh_ui_column(row);
        lv_obj_set_flex_grow(words, 1);
        lv_obj_set_style_pad_gap(words, 0, 0);
        (void)bh_ui_line(words, BH_UI_TEXT_BODY, text_or_missing(devices[i].category));
        (void)bh_ui_line(words, BH_UI_TEXT_CAPTION, text_or_missing(devices[i].driver));
        (void)bh_ui_badge(row, states[state], names[state]);
    }
    if (count > most) {
        lv_label_set_text_fmt(bh_ui_label(card, BH_UI_TEXT_CAPTION, ""), "and %u more", (unsigned)(count - most));
    }
}

static bh_ui_state_t event_state(bh_boot_status_t status) {
    switch (status) {
    case BH_BOOT_STATUS_OK: return BH_UI_STATE_READY;
    case BH_BOOT_STATUS_WARNING: return BH_UI_STATE_DEGRADED;
    case BH_BOOT_STATUS_ERROR: return BH_UI_STATE_UNAVAILABLE;
    default: return BH_UI_STATE_NEUTRAL;
    }
}

static void add_boot_events(lv_obj_t *card, uint32_t most) {
    if (boot_events.count == 0U) (void)bh_ui_label(card, BH_UI_TEXT_BODY, NOT_AVAILABLE);
    for (uint32_t i = boot_events.count > most ? boot_events.count - most : 0U; i < boot_events.count; ++i) {
        const bh_boot_event_record_t *event = &boot_events.events[i];
        lv_obj_t *row = bh_ui_row(card);
        lv_obj_t *words = bh_ui_column(row);
        lv_obj_set_flex_grow(words, 1);
        lv_obj_set_style_pad_gap(words, 0, 0);
        (void)bh_ui_paragraph(words, BH_UI_TEXT_BODY, event->message);
        (void)bh_ui_line(words, BH_UI_TEXT_CAPTION, event->component);
        (void)bh_ui_badge(row, event_state(event->status), bh_boot_status_name(event->status));
    }
}

/* ---- the screens ---- */

static void fill_launcher(lv_obj_t *content) {
    const bh_ui_theme_t *theme = bh_theme_get_active();
    const bh_boot_event_record_t *failure = find_failure();
    const char *state = boot_events.count == 0U ? theme->tagline
                        : failure != NULL       ? "A start step reported a problem"
                                                : "All start steps finished";

    if (layout.kind == BH_LAYOUT_CAR) {
        lv_obj_t *row = bh_ui_row(content);
        lv_obj_t *gauges = bh_ui_card(row);
        lv_obj_set_flex_grow(gauges, 3);
        add_gauges(gauges);
        lv_obj_t *side = bh_ui_column(row);
        lv_obj_set_flex_grow(side, 2);
        add_tiles(side);
        return;
    }
    if (layout.kind == BH_LAYOUT_WATCH) {
        (void)add_small_logo(content);
        live.uptime = bh_ui_label(content, BH_UI_TEXT_HEADING, "");
        add_meters(content);
        add_tiles(content);
        return;
    }

    const bool wide = layout.kind != BH_LAYOUT_PHONE;
    lv_obj_t *cards[2];
    if (wide) {
        add_pair(content, 3, 2, cards);
    } else {
        cards[0] = bh_ui_card(content);
        cards[1] = bh_ui_card(content);
    }
    lv_obj_t *welcome = cards[0], *overview = cards[1];
    lv_obj_t *row = bh_ui_row(welcome);
    (void)add_anku(row, failure != NULL ? &bh_image_anku_recovery_96x96_lvgl_i8 : &bh_image_anku_ready_96x96_lvgl_i8);
    lv_obj_t *words = bh_ui_column(row);
    lv_obj_set_flex_grow(words, 1);
    lv_obj_t *greeting = bh_ui_label(words, layout.kind == BH_LAYOUT_DESKTOP ? BH_UI_TEXT_TITLE : BH_UI_TEXT_HEADING,
                                     "");
    lv_label_set_text_fmt(greeting, "Welcome to\n%s", theme->brand_name);
    (void)bh_ui_paragraph(words, BH_UI_TEXT_CAPTION, state);

    (void)bh_ui_label(overview, BH_UI_TEXT_HEADING, "System overview");
    add_meters(overview);
    add_tiles(content);
    if (layout.kind != BH_LAYOUT_DESKTOP) return;

    add_pair(content, 1, 1, cards);
    (void)bh_ui_label(cards[0], BH_UI_TEXT_HEADING, "Devices");
    add_devices(cards[0], MAX_HOME_ROWS);
    (void)bh_ui_label(cards[1], BH_UI_TEXT_HEADING, "Last start steps");
    add_boot_events(cards[1], MAX_HOME_ROWS);
}

static void fill_system(lv_obj_t *content) {
    static const struct { uint32_t bit; const char *name; } features[] = {
        {BH_SHELL_CAP_MMU, "MMU"}, {BH_SHELL_CAP_SMP, "SMP"}, {BH_SHELL_CAP_TIMER, "Timer"},
        {BH_SHELL_CAP_ATOMIC, "Atomic"}, {BH_SHELL_CAP_DISPLAY, "Display"}, {BH_SHELL_CAP_NETWORK, "Network"},
    };
    bh_shell_system_info_t info;
    char text[32];
    bh_shell_snapshot(&info);

    lv_obj_t *card = bh_ui_card(content);
    (void)bh_ui_info_row(card, "Architecture", text_or_missing(info.architecture));
    (void)lv_snprintf(text, sizeof(text), "%u", (unsigned)info.cpu_cores);
    (void)bh_ui_info_row(card, "CPU cores", (info.known & BH_SHELL_KNOWS_CPU_CORES) != 0U ? text : NOT_AVAILABLE);
    (void)lv_snprintf(text, sizeof(text), "%u of %u MB", (unsigned)info.memory_used_mb, (unsigned)info.memory_total_mb);
    (void)bh_ui_info_row(card, "Memory used", (info.known & BH_SHELL_KNOWS_MEMORY) != 0U ? text : NOT_AVAILABLE);
    (void)bh_ui_info_row(card, "Profile", text_or_missing(info.profile));
    (void)bh_ui_info_row(card, "Kernel", text_or_missing(info.kernel_build));

    card = bh_ui_card(content);
    (void)bh_ui_label(card, BH_UI_TEXT_HEADING, "Load");
    add_meters(card);

    card = bh_ui_card(content);
    (void)bh_ui_label(card, BH_UI_TEXT_HEADING, "Hardware features");
    if ((info.known & BH_SHELL_KNOWS_FEATURES) == 0U) {
        (void)bh_ui_label(card, BH_UI_TEXT_BODY, NOT_AVAILABLE);
        return;
    }
    lv_obj_t *row = bh_ui_row(card);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);
    for (size_t i = 0; i < sizeof(features) / sizeof(features[0]); ++i) {
        const bool present = (info.features & features[i].bit) != 0U;
        /* Not by colour alone */
        (void)lv_snprintf(text, sizeof(text), present ? "%s" : "No %s", features[i].name);
        (void)bh_ui_badge(row, present ? BH_UI_STATE_READY : BH_UI_STATE_NEUTRAL, text);
    }
}

static void fill_devices(lv_obj_t *content) {
    add_devices(bh_ui_card(content), UINT32_MAX);
}

static void fill_diagnostics(lv_obj_t *content) {
    lv_obj_t *card = bh_ui_card(content);
    lv_obj_t *summary = bh_ui_paragraph(card, BH_UI_TEXT_CAPTION, "");
    lv_label_set_text_fmt(summary, "%u boot events, %u dropped", (unsigned)boot_events.total_events,
                          (unsigned)boot_events.dropped_events);
    add_boot_events(card, BH_BOOT_EVENT_RING_CAPACITY);
}

static void fill_settings(lv_obj_t *content) {
    static const char *const names[BH_THEME_COUNT] = {"Dark", "Light", "High contrast", "Monochrome"};
    lv_obj_t *card = bh_ui_card(content);
    (void)bh_ui_label(card, BH_UI_TEXT_HEADING, "Theme");
    lv_obj_t *row = bh_ui_row(card);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);
    for (uint32_t i = 0; i < BH_THEME_COUNT; ++i) {
        lv_obj_t *button = bh_ui_button(row, names[i], false, theme_event, (void *)(uintptr_t)i);
        lv_obj_add_event_cb(button, key_event, LV_EVENT_KEY, NULL);
        bh_ui_set_selected(button, bh_theme_selected() == (bh_theme_id_t)i);
        if (bh_theme_selected() == (bh_theme_id_t)i) lv_group_focus_obj(button);
    }

    card = bh_ui_card(content);
    (void)bh_ui_label(card, BH_UI_TEXT_HEADING, "Display");
    char text[32];
    (void)lv_snprintf(text, sizeof(text), "%d x %d", (int)lv_display_get_horizontal_resolution(NULL),
                      (int)lv_display_get_vertical_resolution(NULL));
    (void)bh_ui_info_row(card, "Resolution", text);
    (void)bh_ui_info_row(card, "Layout", bh_layout_name(layout.kind));
}

static void fill_recovery(lv_obj_t *content) {
    const bh_boot_event_record_t *failure = find_failure();
    lv_obj_t *card = bh_ui_card(content);
    if (layout.kind != BH_LAYOUT_WATCH) (void)add_anku(card, &bh_image_anku_recovery_96x96_lvgl_i8);
    (void)bh_ui_paragraph(card, BH_UI_TEXT_HEADING, "The start did not finish");
    lv_obj_t *text = bh_ui_paragraph(card, BH_UI_TEXT_BODY, "No step reported why.");
    if (failure != NULL) {
        lv_label_set_text_fmt(text, "%s: %s (error %d)", failure->component, failure->message,
                              (int)failure->error_code);
    }
    lv_obj_t *row = bh_ui_row(card);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);
    add_button(row, "Show details", true, navigation_event, BH_SHELL_SCREEN_DIAGNOSTICS);
    add_button(row, "Continue", false, navigation_event, BH_SHELL_SCREEN_LAUNCHER);
}

static void create_splash(void) {
    const bh_ui_theme_t *theme = bh_theme_get_active();
    const bool watch = layout.kind == BH_LAYOUT_WATCH;
    lv_obj_t *column = bh_ui_column(root);
    lv_obj_set_flex_align(column, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_center(column);
    if (watch) {
        (void)add_picture(column, &bh_image_logo_compact_64x64_lvgl_i8, &bh_image_logo_compact_light_64x64_lvgl_i8,
                          &bh_image_logo_monochrome_64x64_lvgl_a8);
    } else {
        (void)add_picture(column, &bh_image_logo_full_160x160_lvgl_i8, &bh_image_logo_full_light_160x160_lvgl_i8,
                          &bh_image_logo_monochrome_160x160_lvgl_a8);
    }
    (void)bh_ui_label(column, BH_UI_TEXT_TITLE, theme->brand_name);
    if (!watch) (void)bh_ui_label(column, BH_UI_TEXT_CAPTION, theme->tagline);

    lv_obj_t *meter = bh_ui_meter(column, "");
    lv_obj_set_width(meter, LV_PCT(watch ? 60 : 40));
    live.boot_bar = lv_obj_get_child(meter, 1);
    lv_bar_set_range(live.boot_bar, 0, BH_BOOT_STAGE_READY);
    lv_obj_delete(lv_obj_get_child(meter, 0));
    live.boot_text = bh_ui_label(column, BH_UI_TEXT_CAPTION, "");
    lv_obj_set_width(live.boot_text, LV_PCT(80));
    lv_obj_set_style_text_align(live.boot_text, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(live.boot_text, LV_LABEL_LONG_MODE_DOTS);
}

/* ---- the frame around a screen ---- */

static const char *screen_name(bh_shell_screen_id_t id) {
    for (size_t i = 0; i < ENTRY_COUNT; ++i) {
        if (entries[i].id == id) return entries[i].name;
    }
    return "Recovery";
}

static void add_source_badge(lv_obj_t *parent) {
    if (bh_shell_data_source() == BH_SHELL_DATA_SIMULATED) {
        (void)bh_ui_badge(parent, BH_UI_STATE_DEGRADED,
                          layout.kind == BH_LAYOUT_WATCH ? "Simulated" : "Simulated data");
    }
}

static lv_obj_t *add_bar(lv_obj_t *parent, lv_obj_t *(*make)(lv_obj_t *)) {
    lv_obj_t *bar = make(parent);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(bh_theme_get_active()->surface_color_rgb), 0);
    lv_obj_set_style_pad_all(bar, bh_ui_gap() / 2, 0);
    return bar;
}

static void add_header(lv_obj_t *parent) {
    lv_obj_t *header = add_bar(parent, bh_ui_row);
    lv_obj_set_style_pad_hor(header, bh_ui_gap(), 0);
    (void)add_small_logo(header);
    if (layout.kind == BH_LAYOUT_DESKTOP) {
        lv_obj_t *identity = bh_ui_column(header);
        lv_obj_set_width(identity, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_gap(identity, 0, 0);
        (void)bh_ui_label(identity, BH_UI_TEXT_HEADING, "Bharat-OS");
        (void)bh_ui_line(identity, BH_UI_TEXT_CAPTION, screen_name(current_screen));

        lv_obj_t *spacer = lv_obj_create(header);
        lv_obj_remove_style_all(spacer);
        lv_obj_set_flex_grow(spacer, 1);

        live.clock = bh_ui_label(header, BH_UI_TEXT_CAPTION, "Time unavailable");
        live.network = bh_ui_label(header, BH_UI_TEXT_CAPTION, "Network unavailable");
        live.power = bh_ui_label(header, BH_UI_TEXT_CAPTION, "Power unavailable");
        lv_obj_add_flag(live.clock, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(live.network, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(live.power, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(live.clock, quick_settings_event, LV_EVENT_CLICKED, NULL);
        lv_obj_add_event_cb(live.network, quick_settings_event, LV_EVENT_CLICKED, NULL);
        lv_obj_add_event_cb(live.power, quick_settings_event, LV_EVENT_CLICKED, NULL);
        lv_obj_t *settings = bh_ui_button(header, "Quick settings", false, quick_settings_event, NULL);
        lv_group_remove_obj(settings);
    } else {
        lv_obj_t *title = bh_ui_label(header, BH_UI_TEXT_HEADING, screen_name(current_screen));
        lv_obj_set_flex_grow(title, 1);
    }
    add_source_badge(header);
    if (layout.kind != BH_LAYOUT_PHONE && layout.kind != BH_LAYOUT_DESKTOP) {
        live.uptime = bh_ui_label(header, BH_UI_TEXT_CAPTION, "");
    }
}

static uint32_t wallpaper_tint(uint32_t base, uint32_t accent, uint32_t amount) {
    const uint32_t inverse = 100U - amount;
    const uint32_t red = (((base >> 16) & 0xFFU) * inverse + ((accent >> 16) & 0xFFU) * amount) / 100U;
    const uint32_t green = (((base >> 8) & 0xFFU) * inverse + ((accent >> 8) & 0xFFU) * amount) / 100U;
    const uint32_t blue = ((base & 0xFFU) * inverse + (accent & 0xFFU) * amount) / 100U;
    return (red << 16) | (green << 8) | blue;
}

static void add_wallpaper_shape(lv_obj_t *parent, uint32_t size, int32_t x, int32_t y, uint32_t color) {
    lv_obj_t *shape = lv_obj_create(parent);
    lv_obj_remove_style_all(shape);
    lv_obj_set_size(shape, (int32_t)size, (int32_t)size);
    lv_obj_set_style_radius(shape, (int32_t)(size / 2U), 0);
    lv_obj_set_style_bg_opa(shape, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(shape, lv_color_hex(color), 0);
    lv_obj_set_style_border_width(shape, 0, 0);
    lv_obj_add_flag(shape, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_clear_flag(shape, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(shape, x, y);
}

static void add_desktop_wallpaper(lv_obj_t *parent) {
    const bh_ui_theme_t *theme = bh_theme_get_active();
    const uint32_t width = (uint32_t)lv_display_get_horizontal_resolution(NULL);
    const uint32_t height = (uint32_t)lv_display_get_vertical_resolution(NULL);
    const uint32_t large = LV_MIN(width, height) * 2U / 3U;
    const uint32_t small = large / 2U;

    add_wallpaper_shape(parent, large, (int32_t)(width - large), (int32_t)(height / 7U),
                        wallpaper_tint(theme->bg_color_rgb, theme->primary_color_rgb, 16U));
    add_wallpaper_shape(parent, small, (int32_t)(width - small), (int32_t)(height * 2U / 3U),
                        wallpaper_tint(theme->bg_color_rgb, theme->accent_color_rgb, 12U));
}

static void add_navigation(lv_obj_t *parent) {
    const bool rail = layout.rail_width != 0U;
    lv_obj_t *bar = add_bar(parent, rail ? bh_ui_column : bh_ui_row);
    if (rail) lv_obj_set_size(bar, layout.rail_width, LV_PCT(100));
    if (rail) lv_obj_set_style_pad_gap(bar, bh_ui_gap() / 2, 0);
    for (size_t i = 0; i < ENTRY_COUNT; ++i) {
        const bool names = layout.kind == BH_LAYOUT_DESKTOP;
        lv_obj_t *button = bh_ui_tile(bar, icon_of(&entries[i]), names ? entries[i].name : NULL, names, navigation_event,
                                      (void *)(uintptr_t)entries[i].id);
        lv_obj_set_style_border_width(button, 0, 0);
        if (rail) {
            /* On a low screen the buttons share the height. */
            lv_obj_set_width(button, LV_PCT(100));
            lv_obj_set_flex_grow(button, 1);
            lv_obj_set_style_min_height(button, 0, 0);
            lv_obj_set_style_max_height(button, bh_ui_control_height(), 0);
        } else {
            lv_obj_set_flex_grow(button, 1);
        }
        bh_ui_set_selected(button, entries[i].id == current_screen);
        lv_obj_add_event_cb(button, key_event, LV_EVENT_KEY, NULL);
    }
}

static lv_obj_t *add_content(lv_obj_t *parent) {
    lv_obj_t *content = bh_ui_column(parent);
    lv_obj_set_flex_grow(content, 1);
    lv_obj_add_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(content, LV_DIR_VER);
    lv_obj_set_style_pad_hor(content, layout.side_margin + bh_ui_gap(), 0);
    lv_obj_set_style_pad_ver(content, layout.end_margin + bh_ui_gap(), 0);
    lv_obj_set_scrollbar_mode(content, LV_SCROLLBAR_MODE_OFF);
    return content;
}

/* Lets the arrow keys scroll a screen that has nothing to press. */
static void allow_scroll_keys(lv_obj_t *content) {
    if (lv_group_get_obj_count(navigation_group) != 0U) return;
    lv_obj_add_flag(content, LV_OBJ_FLAG_SCROLL_WITH_ARROW);
    lv_group_add_obj(navigation_group, content);
    lv_obj_add_event_cb(content, scroll_key_event, LV_EVENT_KEY, NULL);
}

static lv_obj_t *create_framed(void (*fill)(lv_obj_t *)) {
    lv_obj_t *content;
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    if (layout.kind == BH_LAYOUT_WATCH) {
        content = add_content(root);
        lv_obj_set_flex_align(content, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        if (current_screen != BH_SHELL_SCREEN_LAUNCHER) {
            (void)bh_ui_label(content, BH_UI_TEXT_HEADING, screen_name(current_screen));
        }
        add_source_badge(content);
        fill(content);
        if (current_screen != BH_SHELL_SCREEN_LAUNCHER && history_count > 0U) {
            add_button(content, "Back", false, back_event, 0);
        }
        return content;
    }
    add_header(root);
    if (layout.rail_width == 0U) {
        content = add_content(root);
        fill(content);
        allow_scroll_keys(content);
        add_navigation(root);
        return content;
    }
    lv_obj_t *middle = bh_ui_row(root);
    lv_obj_set_flex_grow(middle, 1);
    lv_obj_set_style_pad_gap(middle, 0, 0);
    lv_obj_set_flex_align(middle, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    content = add_content(middle);
    lv_obj_set_height(content, LV_PCT(100));
    fill(content);
    allow_scroll_keys(content);
    /* Made last, so that keys reach the content first, but shown on the left. */
    add_navigation(middle);
    lv_obj_move_to_index(content, 1);
    return content;
}

static void show(bh_shell_screen_id_t target) {
    static void (*const fill[BH_SHELL_SCREEN_COUNT])(lv_obj_t *) = {
        [BH_SHELL_SCREEN_LAUNCHER] = fill_launcher,       [BH_SHELL_SCREEN_SYSTEM] = fill_system,
        [BH_SHELL_SCREEN_DEVICES] = fill_devices,         [BH_SHELL_SCREEN_DIAGNOSTICS] = fill_diagnostics,
        [BH_SHELL_SCREEN_SETTINGS] = fill_settings,       [BH_SHELL_SCREEN_RECOVERY] = fill_recovery,
    };
    static const bh_ui_size_t sizes[] = {
        [BH_LAYOUT_WATCH] = BH_UI_SIZE_SMALL,  [BH_LAYOUT_PHONE] = BH_UI_SIZE_LARGE,
        [BH_LAYOUT_PANEL] = BH_UI_SIZE_NORMAL, [BH_LAYOUT_CAR] = BH_UI_SIZE_LARGE,
        [BH_LAYOUT_DESKTOP] = BH_UI_SIZE_NORMAL,
    };

    if (lv_screen_active() == NULL) return;
    lv_memzero(&live, sizeof(live));
    pair_count = 0;
    bh_shell_taskbar_remove();
    if (root != NULL) lv_obj_delete(root);

    current_screen = target;
    layout = bh_shell_layout_for((uint32_t)lv_display_get_horizontal_resolution(NULL),
                                 (uint32_t)lv_display_get_vertical_resolution(NULL), round_screen);
    text_size = sizes[layout.kind];
    /* A large monitor has room for large letters, and a small phone has not. */
    if (layout.kind == BH_LAYOUT_DESKTOP && lv_display_get_horizontal_resolution(NULL) >= 1600) text_size = BH_UI_SIZE_LARGE;
    if (layout.kind == BH_LAYOUT_PHONE && lv_display_get_horizontal_resolution(NULL) < 600) text_size = BH_UI_SIZE_NORMAL;
    bh_ui_style_init(text_size);
    root = lv_obj_create(lv_screen_active());
    bh_ui_screen(root);
    if (target != BH_SHELL_SCREEN_SPLASH && layout.kind == BH_LAYOUT_DESKTOP) {
        add_desktop_wallpaper(root);
    }
    if (target == BH_SHELL_SCREEN_SPLASH) {
        create_splash();
        refresh_splash();
    } else if (target == BH_SHELL_SCREEN_LAUNCHER && g_mobile_hook != NULL) {
        read_boot_events();
        g_mobile_hook(root, navigation_group);
        lv_obj_update_layout(root);
    } else {
        read_boot_events();
        lv_obj_set_height(root, lv_display_get_vertical_resolution(NULL) - bh_shell_taskbar_height());
        lv_obj_t *content = create_framed(fill[target]);
        refresh_live();
        lv_obj_update_layout(root);
        equalize_pairs();
        /* The first control has the focus, and that may have scrolled to it. */
        lv_obj_scroll_to_y(content, 0, LV_ANIM_OFF);
        bh_shell_taskbar_create(add_small_logo);
    }
    if (live_timer != NULL) {
        lv_timer_set_period(live_timer, current_screen == BH_SHELL_SCREEN_SPLASH ? SPLASH_PERIOD_MS : LIVE_PERIOD_MS);
    }
}

int bh_shell_navigate(bh_shell_screen_id_t target) {
    if ((uint32_t)target >= BH_SHELL_SCREEN_COUNT) return -1;
    if (target == current_screen) return 0;

    if (target == BH_SHELL_SCREEN_LAUNCHER) {
        history_count = 0;
    } else if (current_screen != BH_SHELL_SCREEN_SPLASH) {
        if (history_count == HISTORY_DEPTH) {
            /* Forget the oldest screen, so that the user can always go on. */
            for (size_t i = 1; i < HISTORY_DEPTH; ++i) history[i - 1U] = history[i];
            history_count--;
        }
        history[history_count++] = current_screen;
    }
    show(target);
    return 0;
}

int bh_shell_navigate_back(void) {
    if (history_count == 0U) return -1;
    show(history[--history_count]);
    return 0;
}

bh_shell_screen_id_t bh_shell_current_screen(void) {
    return current_screen;
}

void bh_shell_set_round(bool round) {
    round_screen = round;
}

void bh_shell_reload(void) {
    show(current_screen);
}

void bh_shell_data_changed(void) {
    if (current_screen != BH_SHELL_SCREEN_SPLASH && current_screen != BH_SHELL_SCREEN_SETTINGS) show(current_screen);
}

void bh_shell_start(void) {
    history_count = 0;
    if (navigation_group == NULL) navigation_group = lv_group_create();
    lv_group_set_default(navigation_group);
    if (live_timer == NULL) live_timer = lv_timer_create(live_event, SPLASH_PERIOD_MS, NULL);
    splash_start_ms = lv_tick_get();
    show(BH_SHELL_SCREEN_SPLASH);
}

lv_group_t *bh_shell_navigation_group(void) {
    return navigation_group;
}
