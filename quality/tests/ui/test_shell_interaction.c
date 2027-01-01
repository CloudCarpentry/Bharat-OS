/* SPDX-License-Identifier: MIT */
/* Uses the real shell and the real LVGL on simulated devices. */
#undef NDEBUG
#include "bharat/ui/components.h"
#include "bharat_shell.h"
#include "shell_taskbar.h"
#include "bharat/uapi/bootstrap/service_launch.h"
#include "lvgl.h"
#include "simulated_windows.h"
#include "simulator.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void open_device(const char *profile, bh_sim_scenario_t scenario) {
    bh_theme_reset_default();
    assert(bh_sim_open(bh_sim_find_profile(profile), 0, 0, scenario));
}

static lv_obj_t *find_label(lv_obj_t *parent, const char *text) {
    if (lv_obj_check_type(parent, &lv_label_class) && strcmp(lv_label_get_text(parent), text) == 0) return parent;
    for (uint32_t i = 0; i < lv_obj_get_child_count(parent); ++i) {
        lv_obj_t *found = find_label(lv_obj_get_child(parent, (int32_t)i), text);
        if (found != NULL) return found;
    }
    return NULL;
}

static bool on_screen(const char *text) {
    return find_label(lv_screen_active(), text) != NULL;
}

static lv_obj_t *find_menu_container(lv_obj_t *parent) {
    lv_area_t area;
    lv_obj_get_coords(parent, &area);
    if ((uint32_t)area.x1 == bh_sim_front.menu.x && (uint32_t)area.y1 == bh_sim_front.menu.y &&
        (uint32_t)lv_area_get_width(&area) == bh_sim_front.menu.width &&
        (uint32_t)lv_area_get_height(&area) == bh_sim_front.menu.height) {
        return parent;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(parent); ++i) {
        lv_obj_t *found = find_menu_container(lv_obj_get_child(parent, (int32_t)i));
        if (found != NULL) return found;
    }
    return NULL;
}

static lv_obj_t *find_menu_label(lv_obj_t *parent, const char *text) {
    lv_obj_t *menu = find_menu_container(parent);
    return menu != NULL ? find_label(menu, text) : NULL;
}

static void tap_label(const char *text) {
    lv_area_t area;
    lv_obj_t *label = bh_sim_front.menu.width != 0U
                          ? find_menu_label(lv_screen_active(), text)
                          : find_label(lv_screen_active(), text);
    assert(label != NULL);
    lv_obj_get_coords(label, &area);
    bh_sim_tap((area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2);
}

static void test_start(void) {
    open_device("qemu", BH_SIM_NORMAL);
    bh_sim_run(650);
    assert(bh_shell_current_screen() == BH_SHELL_SCREEN_SPLASH);
    assert(on_screen("KERNEL: Scheduler running"));
    bh_sim_run(1050);
    assert(bh_shell_current_screen() == BH_SHELL_SCREEN_LAUNCHER);
    assert(bh_shell_navigate_back() == -1);

    /* A failed start does not look like a working system. */
    open_device("qemu", BH_SIM_FAILED);
    bh_sim_run(1500);
    assert(bh_shell_current_screen() == BH_SHELL_SCREEN_RECOVERY);
    assert(on_screen("vm_manager: Service stopped during the start (error -12)"));

    /* Nobody reports the boot: wait, but not for ever. */
    open_device("qemu", BH_SIM_UNAVAILABLE);
    bh_sim_run(2500);
    assert(bh_shell_current_screen() == BH_SHELL_SCREEN_SPLASH);
    bh_sim_run(1000);
    assert(bh_shell_current_screen() == BH_SHELL_SCREEN_LAUNCHER);
}

static void test_honest_data(void) {
    open_device("qemu", BH_SIM_NORMAL);
    assert(bh_sim_show("home"));
    assert(on_screen("Simulated data") && !on_screen("Not available"));

    open_device("qemu", BH_SIM_UNAVAILABLE);
    assert(bh_sim_show("home"));
    assert(on_screen("Not available") && !on_screen("Simulated data") && !on_screen("Ready"));
    assert(bh_sim_show("devices"));
    assert(on_screen("No device list is available."));

    open_device("qemu", BH_SIM_DEGRADED);
    assert(bh_sim_show("devices"));
    assert(on_screen("Unavailable") && on_screen("Degraded"));
}

static void test_navigation(void) {
    open_device("qemu", BH_SIM_NORMAL);
    assert(bh_sim_show("home"));
    assert(bh_shell_navigate(BH_SHELL_SCREEN_COUNT) == -1);
    assert(bh_shell_navigate((bh_shell_screen_id_t)-1) == -1);
    assert(bh_shell_navigate(BH_SHELL_SCREEN_LAUNCHER) == 0);
    assert(bh_shell_navigate(BH_SHELL_SCREEN_SYSTEM) == 0);
    assert(bh_shell_navigate(BH_SHELL_SCREEN_DEVICES) == 0);
    assert(bh_shell_navigate_back() == 0 && bh_shell_current_screen() == BH_SHELL_SCREEN_SYSTEM);
    assert(bh_shell_navigate_back() == 0 && bh_shell_current_screen() == BH_SHELL_SCREEN_LAUNCHER);
    assert(bh_shell_navigate_back() == -1);

    /* The way back is limited, the way forward is not. */
    for (int i = 0; i < 20; ++i) {
        assert(bh_shell_navigate(i % 2 == 0 ? BH_SHELL_SCREEN_SYSTEM : BH_SHELL_SCREEN_DEVICES) == 0);
    }
    int steps = 0;
    while (bh_shell_navigate_back() == 0) ++steps;
    assert(steps == 8);
}

static void test_pointer(void) {
    open_device("qemu", BH_SIM_NORMAL);
    assert(bh_sim_show("home"));
    tap_label("Diagnostics");
    assert(bh_shell_current_screen() == BH_SHELL_SCREEN_DIAGNOSTICS);
    tap_label("Settings");
    assert(bh_shell_current_screen() == BH_SHELL_SCREEN_SETTINGS);
    tap_label("Light");
    assert(bh_theme_selected() == BH_THEME_LIGHT && bh_sim_front.theme == BH_THEME_LIGHT);
    assert(bh_shell_current_screen() == BH_SHELL_SCREEN_SETTINGS);

    /* Planned programs do nothing. */
    tap_label("Home");
    assert(bh_shell_current_screen() == BH_SHELL_SCREEN_LAUNCHER);
    tap_label("Files");
    assert(bh_shell_current_screen() == BH_SHELL_SCREEN_LAUNCHER);
}

static void test_keys(const char *profile) {
    open_device(profile, BH_SIM_NORMAL);
    assert(bh_sim_show("home"));
    lv_obj_t *first = lv_group_get_focused(bh_shell_navigation_group());
    assert(first != NULL);
    bh_sim_type(LV_KEY_NEXT);
    assert(lv_group_get_focused(bh_shell_navigation_group()) != first);
    assert(lv_obj_has_state(lv_group_get_focused(bh_shell_navigation_group()), LV_STATE_FOCUS_KEY));
    bh_sim_type(LV_KEY_UP);
    assert(lv_group_get_focused(bh_shell_navigation_group()) == first);
    bh_sim_type(LV_KEY_ENTER);
    assert(bh_shell_current_screen() == BH_SHELL_SCREEN_SYSTEM);
    bh_sim_type(LV_KEY_ESC);
    assert(bh_shell_current_screen() == BH_SHELL_SCREEN_LAUNCHER);

    /* The rotary knob */
    first = lv_group_get_focused(bh_shell_navigation_group());
    bh_sim_wheel(1);
    bh_sim_run(100);
    assert(lv_group_get_focused(bh_shell_navigation_group()) != first);
}

/* Every screen of every device: no text or button outside the display, and nothing left behind. */
static void check_width(lv_obj_t *obj, int32_t width) {
    lv_area_t area;
    lv_obj_get_coords(obj, &area);
    if (area.x1 < 0 || area.x2 >= width) {
        printf("outside the screen %d: x %d to %d\n", (int)bh_shell_current_screen(), (int)area.x1, (int)area.x2);
        if (lv_obj_check_type(obj, &lv_label_class)) {
            printf("out-of-bounds label: %s\n", lv_label_get_text(obj));
        }
        printf("object size: %d x %d, children=%u\n", (int)lv_area_get_width(&area),
               (int)lv_area_get_height(&area), (unsigned)lv_obj_get_child_count(obj));
        assert(false);
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i) check_width(lv_obj_get_child(obj, (int32_t)i), width);
}

static size_t visit_all(void) {
    lv_mem_monitor_t memory;
    for (int theme = 0; theme < BH_THEME_COUNT; ++theme) {
        assert(bh_theme_select((bh_theme_id_t)theme) == 0);
        for (int screen = BH_SHELL_SCREEN_LAUNCHER; screen < BH_SHELL_SCREEN_COUNT; ++screen) {
            assert(bh_shell_navigate((bh_shell_screen_id_t)screen) == 0);
            bh_shell_reload();
            bh_sim_run(50);
            check_width(lv_screen_active(), lv_display_get_horizontal_resolution(NULL));
        }
    }
    assert(bh_shell_navigate(BH_SHELL_SCREEN_LAUNCHER) == 0);
    bh_sim_run(50);
    lv_mem_monitor(&memory);
    return memory.total_size - memory.free_size;
}

static void test_all_screens(void) {
    size_t count;
    const bh_sim_profile_t *profiles = bh_sim_profiles(&count);
    for (size_t i = 0; i < count; ++i) {
        if (profiles[i].format == BH_SIM_MONO1) continue;
        open_device(profiles[i].name, BH_SIM_DEGRADED);
        assert(bh_sim_show("home"));
        (void)visit_all();
        const size_t before = visit_all();
        for (int round = 0; round < 5; ++round) (void)visit_all();
        const size_t after = visit_all();
        printf("%-10s LVGL memory %u bytes, after 6 more rounds %u\n", profiles[i].name, (unsigned)before,
               (unsigned)after);
        assert(after <= before + 64U); /* free blocks may be split differently */
    }
}

/* The largest screen that the kernel's boot events can make */
static void test_full_log(void) {
    lv_mem_monitor_t memory;
    const char *const devices[] = {"qemu", "wearable", "mobile"};
    for (size_t i = 0; i < 3; ++i) {
        open_device(devices[i], BH_SIM_FULL_LOG);
        assert(bh_sim_show("diagnostics"));
        lv_mem_monitor(&memory);
        printf("%-10s LVGL memory with a full log: %u free of %u bytes\n", devices[i], (unsigned)memory.free_size,
               (unsigned)memory.total_size);
        assert(memory.free_size > memory.total_size / 4U);
    }
}

static void test_idle(void) {
    open_device("qemu", BH_SIM_UNAVAILABLE);
    assert(bh_sim_show("home"));
    const bh_sim_counters_t before = bh_sim_counters();
    bh_sim_run(10000);
    assert(bh_sim_counters().draws == before.draws); /* nothing changed, so nothing is drawn */
}

static void test_tiny(void) {
    uint32_t width, height, ink = 0;
    open_device("tiny", BH_SIM_NORMAL);
    assert(bh_sim_show("home"));
    const uint32_t *pixels = bh_sim_screen(&width, &height);
    assert(width == 128U && height == 64U);
    for (uint32_t i = 0; i < width * height; ++i) {
        assert(pixels[i] == 0U || pixels[i] == 0xFFFFFFU);
        ink += pixels[i] != 0U;
    }
    assert(ink > 200U && ink < width * height / 2U);
}

static lv_obj_t *button_of(const char *text) {
    lv_obj_t *label = find_label(lv_screen_active(), text);
    return label != NULL ? lv_obj_get_parent(label) : NULL;
}

/* The first window that has this title in the list of the simulator */
static bh_shell_window_t window_of(const char *title) {
    bh_shell_window_t list[BH_SHELL_MAX_WINDOWS];
    for (size_t i = 0, count = bh_sim_windows(list); i < count; ++i) {
        if (strcmp(list[i].title, title) == 0) return list[i];
    }
    return (bh_shell_window_t){0};
}

static bool menu_is_open(void) {
    return bh_sim_front.menu.width != 0U;
}

static void test_taskbar(void) {
    bh_shell_window_t list[BH_SHELL_MAX_WINDOWS];
    open_device("qemu", BH_SIM_NORMAL);
    bh_sim_run(100);
    assert(bh_sim_front.panel_height == 0U); /* not during the start */
    bh_shell_toggle_menu();
    bh_shell_windows_changed();
    assert(!menu_is_open());
    assert(bh_sim_show("home"));
    assert(bh_sim_front.panel_height > 0U && bh_sim_front.panel_height <= 768U / 4U && !menu_is_open());
    assert(on_screen("Bharat-OS") && on_screen("Time unavailable") && on_screen("Network unavailable") &&
           on_screen("Power unavailable"));
    assert(on_screen("Apps") && on_screen("Terminal") && on_screen("Notes") && on_screen("Monitor") &&
           on_screen("Pictures") && on_screen("Settings") && !on_screen("Files"));

    tap_label("Apps");
    assert(menu_is_open() && find_menu_label(lv_screen_active(), "Notes") != NULL &&
           find_menu_label(lv_screen_active(), "Pictures") != NULL &&
           find_menu_label(lv_screen_active(), "Settings") != NULL);
    /* The whole menu is in the area that the broker shows above the windows */
    lv_area_t area;
    lv_obj_t *menu_notes = find_menu_label(lv_screen_active(), "Notes");
    assert(menu_notes != NULL);
    lv_obj_get_coords(lv_obj_get_parent(lv_obj_get_parent(menu_notes)), &area);
    assert((uint32_t)area.x1 == bh_sim_front.menu.x && (uint32_t)area.y1 == bh_sim_front.menu.y &&
           (uint32_t)lv_area_get_width(&area) == bh_sim_front.menu.width &&
           bh_sim_front.menu.y + bh_sim_front.menu.height <= 768U - bh_sim_front.panel_height);
    bh_sim_tap(900, 300); /* beside it */
    assert(!menu_is_open() && find_menu_label(lv_screen_active(), "Notes") == NULL &&
           bh_sim_windows(list) == 0U);

    tap_label("Apps");
    tap_label("Settings");
    assert(!menu_is_open() && bh_shell_current_screen() == BH_SHELL_SCREEN_SETTINGS);
    assert(bh_shell_navigate(BH_SHELL_SCREEN_LAUNCHER) == 0);

    tap_label("Apps");
    tap_label("Notes");
    assert(!menu_is_open() && on_screen("Starting Notes") && bh_sim_windows(list) == 0U);
    bh_sim_run(BH_SIM_START_MS + 300U);
    assert(!on_screen("Starting Notes") && window_of("Notes").focused);
    assert(lv_obj_has_state(button_of("Notes"), LV_STATE_CHECKED));

    /* The button of the window: minimize it, show it, bring it to the front */
    tap_label("Notes");
    assert(window_of("Notes").minimized && !lv_obj_has_state(button_of("Notes"), LV_STATE_CHECKED));
    tap_label("Notes");
    assert(window_of("Notes").focused && !window_of("Notes").minimized);
    bh_sim_window_focus(NULL);
    tap_label("Notes");
    assert(window_of("Notes").focused);
    /* One copy of each program */
    bh_sim_window_focus(NULL);
    bh_shell_toggle_menu();
    bh_sim_run(50);
    bh_sim_type(LV_KEY_DOWN); /* Notes is already running */
    bh_sim_type(LV_KEY_ENTER);
    bh_sim_run(1000);
    assert(bh_sim_windows(list) == 1U && list[0].focused);

    /* Another screen of the shell keeps the bar. A window that closes loses its button. */
    assert(bh_shell_navigate(BH_SHELL_SCREEN_SYSTEM) == 0 && window_of("Notes").handle != 0U);
    bh_sim_window_close("Notes");
    assert(window_of("Notes").handle == 0U);
}

/* Clicks on the button of a window that come faster than the news about it */
static void test_quick_clicks(void) {
    lv_area_t area;
    open_device("qemu", BH_SIM_NORMAL);
    assert(bh_sim_show("home"));
    tap_label("Apps");
    tap_label("Notes");
    bh_sim_run(BH_SIM_START_MS + 300U);
    lv_obj_get_coords(button_of("Notes"), &area);
    const int32_t x = (area.x1 + area.x2) / 2, y = (area.y1 + area.y2) / 2;

    /* The news about the first click comes while the button is down for the second one */
    bh_sim_front.news_is_late = true;
    bh_sim_tap(x, y);
    assert(window_of("Notes").minimized);
    bh_sim_pointer(x, y, true);
    bh_sim_run(50);
    bh_shell_windows_changed();
    assert(!lv_obj_has_state(button_of("Notes"), LV_STATE_CHECKED));
    bh_sim_run(50);
    bh_sim_pointer(x, y, false);
    bh_sim_run(100);
    assert(window_of("Notes").focused && !window_of("Notes").minimized);
    bh_shell_windows_changed();
    assert(lv_obj_has_state(button_of("Notes"), LV_STATE_CHECKED));

    /* It comes after the second click */
    bh_sim_tap(x, y);
    bh_sim_tap(x, y);
    assert(window_of("Notes").focused && !window_of("Notes").minimized);
    bh_sim_front.news_is_late = false;
}

/* The tile starts a program where there are windows, and is off elsewhere */
static void test_terminal_tile(void) {
    open_device("qemu", BH_SIM_NORMAL);
    assert(bh_sim_show("home"));
    tap_label("Terminal");
    bh_sim_run(BH_SIM_START_MS + 300U);
    assert(window_of("Terminal").focused);
    bh_sim_window_focus(NULL);
    tap_label("Files"); /* there is no service for it yet */
    assert(bh_shell_current_screen() == BH_SHELL_SCREEN_LAUNCHER && !window_of("Terminal").focused);
}

static void test_menu_keys(void) {
    open_device("qemu", BH_SIM_NORMAL);
    assert(bh_sim_show("home"));
    bh_shell_toggle_menu();
    bh_sim_run(50);
    bh_sim_type(LV_KEY_UP); /* from the first one to the last */
    bh_sim_type(LV_KEY_NEXT);
    bh_sim_type(LV_KEY_ENTER);
    assert(!menu_is_open());
    bh_sim_run(BH_SIM_START_MS + 300U);
    assert(window_of("Uptime").focused);

    /* The window gets the keys back when the user changes his mind */
    for (int by_key = 0; by_key < 2; ++by_key) {
        bh_shell_toggle_menu();
        bh_sim_run(50);
        assert(menu_is_open() && !window_of("Uptime").focused);
        if (by_key != 0) bh_sim_type(LV_KEY_ESC);
        if (by_key == 0) bh_shell_toggle_menu();
        bh_sim_run(50);
        assert(!menu_is_open() && window_of("Uptime").focused);
    }
    /* A click into a window closes the menu */
    bh_shell_toggle_menu();
    bh_sim_run(50);
    bh_sim_window_focus("Uptime");
    assert(!menu_is_open() && window_of("Uptime").focused);
    /* And a new screen does */
    bh_shell_toggle_menu();
    bh_shell_reload();
    bh_sim_run(50);
    assert(!menu_is_open() && find_menu_label(lv_screen_active(), "Uptime") == NULL);
    bh_sim_type(LV_KEY_NEXT); /* Tab works again */
    assert(lv_group_get_focused(bh_shell_navigation_group()) != NULL);
}

static void test_start_problems(void) {
    bh_shell_window_t list[BH_SHELL_MAX_WINDOWS];
    open_device("qemu", BH_SIM_NORMAL);
    assert(bh_sim_show("home"));
    /* init still has other work: it gets both requests later */
    bh_sim_front.init_is_busy = true;
    tap_label("Apps");
    tap_label("Notes");
    tap_label("Apps");
    tap_label("Uptime");
    bh_sim_run(10000);
    assert(on_screen("Starting Notes") && on_screen("Starting Uptime"));
    bh_sim_front.init_is_busy = false;
    bh_sim_run(BH_SIM_START_MS + 500U);
    assert(bh_sim_windows(list) == 2U && !on_screen("Starting Notes") && !on_screen("Starting Uptime"));
    /* A program that never comes */
    bh_sim_front.starts_fail = true;
    bh_shell_taskbar_start_program(BH_PROGRAM_PICTURES);
    bh_sim_run(31000);
    assert(on_screen("Pictures did not start") && !on_screen("Starting Pictures"));
    bh_sim_run(6000);
    assert(!on_screen("Pictures did not start"));
}

/* A phone, a panel and a watch have one screen, and nothing of all this */
static void test_devices_without_windows(void) {
    static const char *const devices[] = {"mobile", "industrial", "automotive", "wearable"};
    for (size_t i = 0; i < sizeof(devices) / sizeof(devices[0]); ++i) {
        open_device(devices[i], BH_SIM_NORMAL);
        assert(bh_sim_show("home"));
        bh_shell_toggle_menu();
        bh_shell_windows_changed();
        bh_sim_run(100);
        assert(!on_screen("Apps") && !on_screen("Notes") && bh_sim_front.panel_height == 0U);
    }
}

int main(void) {
    test_start();
    test_honest_data();
    test_navigation();
    test_pointer();
    test_keys("qemu");
    test_keys("automotive");
    test_keys("wearable");
    test_taskbar();
    test_quick_clicks();
    test_terminal_tile();
    test_menu_keys();
    test_start_problems();
    test_devices_without_windows();
    test_all_screens();
    test_full_log();
    test_idle();
    test_tiny();
    puts("Shell interaction tests PASSED");
    return 0;
}
