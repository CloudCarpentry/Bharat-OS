/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_SHELL_H
#define BHARAT_SHELL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "bharat/uapi/boot/boot_events.h"

typedef enum {
    BH_SHELL_SCREEN_SPLASH = 0,
    BH_SHELL_SCREEN_LAUNCHER,
    BH_SHELL_SCREEN_SYSTEM,
    BH_SHELL_SCREEN_DEVICES,
    BH_SHELL_SCREEN_DIAGNOSTICS,
    BH_SHELL_SCREEN_SETTINGS,
    BH_SHELL_SCREEN_RECOVERY,
    BH_SHELL_SCREEN_COUNT
} bh_shell_screen_id_t;

/* Where the numbers on the screen come from. The shell marks simulated data as such. */
typedef enum {
    BH_SHELL_DATA_NONE = 0,
    BH_SHELL_DATA_LIVE,
    BH_SHELL_DATA_SIMULATED,
} bh_shell_data_source_t;

/* Bits for bh_shell_system_info_t.known. The shell shows "Not available" for everything else. */
enum {
    BH_SHELL_KNOWS_UPTIME = 1U << 0,
    BH_SHELL_KNOWS_CPU_CORES = 1U << 1,
    BH_SHELL_KNOWS_CPU_LOAD = 1U << 2,
    BH_SHELL_KNOWS_MEMORY = 1U << 3,
    BH_SHELL_KNOWS_BATTERY = 1U << 4,
    BH_SHELL_KNOWS_FEATURES = 1U << 5,
};

/* Bits for bh_shell_system_info_t.features */
enum {
    BH_SHELL_CAP_MMU = 1U << 0,
    BH_SHELL_CAP_SMP = 1U << 1,
    BH_SHELL_CAP_TIMER = 1U << 2,
    BH_SHELL_CAP_ATOMIC = 1U << 3,
    BH_SHELL_CAP_DISPLAY = 1U << 4,
    BH_SHELL_CAP_NETWORK = 1U << 5,
};

typedef struct {
    uint32_t known;            /* which of the numbers below are valid */
    const char *architecture;  /* texts are NULL when they are not known */
    const char *profile;
    const char *kernel_build;
    uint32_t cpu_cores;
    uint32_t cpu_load_percent;
    uint32_t memory_total_mb;
    uint32_t memory_used_mb;
    uint32_t battery_percent;
    uint32_t features;
    uint64_t uptime_seconds;
} bh_shell_system_info_t;

typedef enum {
    BH_SHELL_DEVICE_READY = 0,
    BH_SHELL_DEVICE_DEGRADED,
    BH_SHELL_DEVICE_UNAVAILABLE,
    BH_SHELL_DEVICE_FOUND, /* it is there, and nobody says if a driver uses it */
} bh_shell_device_state_t;

typedef struct {
    const char *category;
    const char *driver;
    bh_shell_device_state_t state;
} bh_shell_device_t;

/* Supplies the data. Each function may be NULL. They run in the thread of the shell. */
typedef struct {
    bh_shell_data_source_t source;
    void *context;
    /* info is empty, apart from the architecture that the shell was built for */
    void (*system)(bh_shell_system_info_t *info, void *context);
    /* The list must stay valid until the next call. */
    const bh_shell_device_t *(*devices)(size_t *count, void *context);
    /* Fills the empty snapshot with the steps of the boot. NULL: the runtime library asks. */
    void (*events)(bh_boot_event_snapshot_t *out, void *context);
} bh_shell_provider_t;

/* Copies the provider. NULL removes it, and then nothing is available. */
void bh_shell_set_provider(const bh_shell_provider_t *provider);
bh_shell_data_source_t bh_shell_data_source(void);
void bh_shell_snapshot(bh_shell_system_info_t *info);
const bh_shell_device_t *bh_shell_devices(size_t *count);
void bh_shell_boot_events(bh_boot_event_snapshot_t *out);

/* ---- windows of other programs ---- */

#define BH_SHELL_MAX_WINDOWS 8U
#define BH_SHELL_DESKTOP_WINDOW UINT64_C(0) /* for control(): the shell itself */

typedef struct {
    uint64_t handle;
    bool focused;
    bool minimized;
    bool closing; /* the user has closed it, and it is about to go away */
    char title[32];
} bh_shell_window_t;

typedef enum {
    BH_SHELL_WINDOW_ACTIVATE = 0, /* shows it, and gives it the keys */
    BH_SHELL_WINDOW_MINIMIZE,
} bh_shell_window_action_t;

typedef struct {
    uint32_t x, y, width, height;
} bh_shell_area_t;

/* What the shell needs for a taskbar and a menu with programs. All functions are necessary. */
typedef struct {
    void *context;
    /* Writes up to BH_SHELL_MAX_WINDOWS and returns how many. The shell itself is not one. */
    size_t (*windows)(bh_shell_window_t *out, void *context);
    void (*control)(uint64_t handle, bh_shell_window_action_t action, void *context);
    /* Asks for the start of a program, BH_PROGRAM_*. False if it has to be asked again later. */
    bool (*start)(int32_t program, void *context);
    /* Opens the shell's built-in settings screen, when this desktop has one. */
    void (*settings)(void *context);
    /* The lowest panel_height rows, and menu if it is not NULL, are to be above all windows */
    void (*set_front)(uint32_t panel_height, const bh_shell_area_t *menu, void *context);
    /* The user chose the theme bh_theme_id_t */
    void (*set_theme)(uint32_t theme, void *context);
} bh_shell_desktop_t;

/* Without this, or with NULL, the shell has the whole screen and no taskbar, as phones and
 * panels need it. Copies it. Call it before bh_shell_start(). */
void bh_shell_set_desktop(const bh_shell_desktop_t *desktop);
/* The list of windows is not the same any more, or another one has the focus */
void bh_shell_windows_changed(void);
/* Opens the menu with the programs, or closes it. For a key that does this. */
void bh_shell_toggle_menu(void);

/* A round screen has less room in the corners. The size comes from the LVGL display. */
void bh_shell_set_round(bool round);

/* Shows the splash screen. It follows the boot events: the launcher comes when the system is
 * ready, and the recovery screen when the start failed. */
void bh_shell_start(void);
/* Builds the current screen again, after a change of theme or display size. */
void bh_shell_reload(void);
/* The provider has other devices, events or features than before. The load, the memory and the
 * time are read about once a second, and do not need this. */
void bh_shell_data_changed(void);
int bh_shell_navigate(bh_shell_screen_id_t target);
int bh_shell_navigate_back(void);
bh_shell_screen_id_t bh_shell_current_screen(void);

struct _lv_group_t;
struct _lv_obj_t;
struct _lv_group_t *bh_shell_navigation_group(void);

typedef void (*bh_shell_mobile_hook_t)(struct _lv_obj_t *root, struct _lv_group_t *nav_group);
void bh_shell_set_mobile_hook(bh_shell_mobile_hook_t hook);

#endif
