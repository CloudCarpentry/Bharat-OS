/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_SHELL_H
#define BHARAT_SHELL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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
} bh_shell_provider_t;

/* Copies the provider. NULL removes it, and then nothing is available. */
void bh_shell_set_provider(const bh_shell_provider_t *provider);
bh_shell_data_source_t bh_shell_data_source(void);
void bh_shell_snapshot(bh_shell_system_info_t *info);
const bh_shell_device_t *bh_shell_devices(size_t *count);

/* A round screen has less room in the corners. The size comes from the LVGL display. */
void bh_shell_set_round(bool round);

/* Shows the splash screen. It follows the boot events: the launcher comes when the system is
 * ready, and the recovery screen when the start failed. */
void bh_shell_start(void);
/* Builds the current screen again, after a change of theme or display size. */
void bh_shell_reload(void);
int bh_shell_navigate(bh_shell_screen_id_t target);
int bh_shell_navigate_back(void);
bh_shell_screen_id_t bh_shell_current_screen(void);

struct _lv_group_t;
struct _lv_group_t *bh_shell_navigation_group(void);

#endif
