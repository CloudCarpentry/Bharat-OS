/* SPDX-License-Identifier: MIT */
#include "simulated_windows.h"

#include "bharat/uapi/bootstrap/service_launch.h"
#include "lvgl.h"
#include "simulator.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

struct bh_sim_front bh_sim_front;

static bh_shell_window_t list[BH_SHELL_MAX_WINDOWS];
static size_t count;
static uint64_t next_handle;
static bool has_windows;

static void focus(uint64_t handle) {
    for (size_t i = 0; i < count; ++i) {
        list[i].focused = list[i].handle == handle;
        if (list[i].focused) list[i].minimized = false;
    }
}

/* The broker tells it with an event, and so not at once */
static void tell(void *unused) {
    (void)unused;
    bh_shell_windows_changed();
}

static size_t get_windows(bh_shell_window_t *out, void *context) {
    (void)context;
    memcpy(out, list, count * sizeof(list[0]));
    return count;
}

static void control(uint64_t handle, bh_shell_window_action_t action, void *context) {
    (void)context;
    if (action == BH_SHELL_WINDOW_ACTIVATE) focus(handle);
    for (size_t i = 0; action == BH_SHELL_WINDOW_MINIMIZE && i < count; ++i) {
        if (list[i].handle != handle) continue;
        list[i].minimized = true;
        list[i].focused = false;
    }
    if (!bh_sim_front.news_is_late) (void)lv_async_call(tell, NULL);
}

static void open_window(lv_timer_t *timer) {
    if (count == BH_SHELL_MAX_WINDOWS) return;
    bh_shell_window_t *window = &list[count++];
    *window = (bh_shell_window_t){.handle = next_handle++};
    (void)snprintf(window->title, sizeof(window->title), "%s", (const char *)lv_timer_get_user_data(timer));
    focus(window->handle);
    bh_shell_windows_changed();
}

static bool start(int32_t program, void *context) {
    static const char *const titles[] = {
        [BH_PROGRAM_NOTES] = "Notes", [BH_PROGRAM_UPTIME] = "Uptime", [BH_PROGRAM_PICTURES] = "Pictures",
        [BH_PROGRAM_MONITOR] = "Monitor", [BH_PROGRAM_TERMINAL] = "Terminal"};
    (void)context;
    assert(program >= BH_PROGRAM_NOTES && program <= BH_PROGRAM_TERMINAL);
    if (bh_sim_front.init_is_busy) return false;
    if (bh_sim_front.starts_fail) return true;
    lv_timer_set_repeat_count(lv_timer_create(open_window, BH_SIM_START_MS, (void *)(uintptr_t)titles[program]), 1);
    return true;
}

static void set_front(uint32_t panel_height, const bh_shell_area_t *menu, void *context) {
    (void)context;
    bh_sim_front.panel_height = panel_height;
    bh_sim_front.menu = menu != NULL ? *menu : (bh_shell_area_t){0};
}

static void set_theme(uint32_t theme, void *context) {
    (void)context;
    bh_sim_front.theme = theme;
}

static void open_settings(void *context) {
    (void)context;
    (void)bh_shell_navigate(BH_SHELL_SCREEN_SETTINGS);
}

void bh_sim_windows_start(bool enabled) {
    static const bh_shell_desktop_t desktop = {.windows = get_windows, .control = control, .start = start,
                                               .settings = open_settings,
                                               .set_front = set_front, .set_theme = set_theme};
    has_windows = enabled;
    count = 0;
    next_handle = 1;
    memset(&bh_sim_front, 0, sizeof(bh_sim_front));
    bh_shell_set_desktop(enabled ? &desktop : NULL);
}

size_t bh_sim_windows(bh_shell_window_t *out) { return get_windows(out, NULL); }

void bh_sim_window_focus(const char *title) {
    uint64_t handle = BH_SHELL_DESKTOP_WINDOW;
    for (size_t i = 0; title != NULL && i < count; ++i) {
        if (strcmp(list[i].title, title) == 0) handle = list[i].handle;
    }
    focus(handle);
    bh_shell_windows_changed();
}

void bh_sim_window_close(const char *title) {
    size_t kept = 0;
    for (size_t i = 0; i < count; ++i) {
        if (strcmp(list[i].title, title) != 0) list[kept++] = list[i];
    }
    count = kept;
    bh_shell_windows_changed();
}

bool bh_sim_open_menu(void) {
    if (!has_windows) return false;
    (void)start(BH_PROGRAM_NOTES, NULL);
    bh_sim_run(BH_SIM_START_MS + 100U);
    (void)start(BH_PROGRAM_UPTIME, NULL);
    bh_sim_run(BH_SIM_START_MS + 100U);
    bh_shell_toggle_menu();
    bh_sim_run(100);
    return true;
}
