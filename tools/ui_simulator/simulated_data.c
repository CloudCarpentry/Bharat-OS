/* SPDX-License-Identifier: MIT */
#include "simulated_data.h"

#include "bharat/uapi/boot/boot_events.h"
#include "bharat_shell.h"
#include "lvgl.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    uint32_t at_ms;
    bh_boot_stage_t stage;
    bh_boot_status_t status;
    int32_t error;
    const char *component;
    const char *message;
} step_t;

#define COMMON_STEPS                                                                                   \
    {0, BH_BOOT_STAGE_EARLY, BH_BOOT_STATUS_OK, 0, "KERNEL", "Console ready"},                         \
    {150, BH_BOOT_STAGE_HAL, BH_BOOT_STATUS_OK, 0, "KERNEL", "Processor and timer ready"},             \
    {300, BH_BOOT_STAGE_MEMORY, BH_BOOT_STATUS_OK, 0, "KERNEL", "Memory ready"},                       \
    {500, BH_BOOT_STAGE_SCHEDULER, BH_BOOT_STATUS_OK, 0, "KERNEL", "Scheduler running"}

static const step_t normal_steps[] = {
    COMMON_STEPS,
    {800, BH_BOOT_STAGE_SERVICES, BH_BOOT_STATUS_OK, 0, "init", "Core services started"},
    {1100, BH_BOOT_STAGE_USERSPACE, BH_BOOT_STATUS_OK, 0, "init", "Desktop started"},
    {1300, BH_BOOT_STAGE_READY, BH_BOOT_STATUS_OK, 0, "init", "System ready"},
};
static const step_t degraded_steps[] = {
    COMMON_STEPS,
    {800, BH_BOOT_STAGE_DRIVERS, BH_BOOT_STATUS_WARNING, -5, "devmgr", "Network card did not answer"},
    {1100, BH_BOOT_STAGE_SERVICES, BH_BOOT_STATUS_OK, 0, "init", "Core services started"},
    {1300, BH_BOOT_STAGE_READY, BH_BOOT_STATUS_OK, 0, "init", "System ready"},
};
static const step_t failed_steps[] = {
    COMMON_STEPS,
    {900, BH_BOOT_STAGE_FAILURE, BH_BOOT_STATUS_ERROR, -12, "vm_manager", "Service stopped during the start"},
};

static const struct { const step_t *steps; size_t count; } scripts[BH_SIM_SCENARIO_COUNT] = {
    [BH_SIM_NORMAL] = {normal_steps, sizeof(normal_steps) / sizeof(normal_steps[0])},
    [BH_SIM_DEGRADED] = {degraded_steps, sizeof(degraded_steps) / sizeof(degraded_steps[0])},
    [BH_SIM_FAILED] = {failed_steps, sizeof(failed_steps) / sizeof(failed_steps[0])},
};

const char *const bh_sim_scenario_names[BH_SIM_SCENARIO_COUNT] = {"normal", "degraded", "failed", "unavailable",
                                                                 "full-log"};

static bh_sim_scenario_t active;
static bool has_battery;
static uint32_t start_ms;

static void get_system(bh_shell_system_info_t *info, void *context) {
    const uint32_t seconds = lv_tick_elaps(start_ms) / 1000U;
    const uint32_t wave = seconds % 20U < 10U ? seconds % 20U : 20U - seconds % 20U;
    (void)context;
    info->known = BH_SHELL_KNOWS_UPTIME | BH_SHELL_KNOWS_CPU_CORES | BH_SHELL_KNOWS_CPU_LOAD |
                  BH_SHELL_KNOWS_MEMORY | BH_SHELL_KNOWS_FEATURES;
    info->architecture = "Simulated";
    info->profile = "Host simulator";
    info->cpu_cores = 4;
    info->cpu_load_percent = 12U + wave * 3U;
    info->memory_total_mb = 512;
    info->memory_used_mb = 196U + wave;
    info->features = BH_SHELL_CAP_MMU | BH_SHELL_CAP_SMP | BH_SHELL_CAP_TIMER | BH_SHELL_CAP_ATOMIC |
                     BH_SHELL_CAP_DISPLAY;
    info->uptime_seconds = seconds;
    if (has_battery) {
        info->known |= BH_SHELL_KNOWS_BATTERY;
        info->battery_percent = 76;
    }
}

static const bh_shell_device_t *get_devices(size_t *count, void *context) {
    static const bh_shell_device_t healthy[] = {
        {"Display", "Simulated screen", BH_SHELL_DEVICE_READY},
        {"Input", "Simulated keys and pointer", BH_SHELL_DEVICE_READY},
        {"Network", "Simulated network card", BH_SHELL_DEVICE_READY},
        {"Storage", "Simulated disk", BH_SHELL_DEVICE_READY},
    };
    static const bh_shell_device_t broken[] = {
        {"Display", "Simulated screen", BH_SHELL_DEVICE_READY},
        {"Input", "Simulated keys and pointer", BH_SHELL_DEVICE_READY},
        {"Network", "Simulated network card", BH_SHELL_DEVICE_UNAVAILABLE},
        {"Storage", "Simulated disk", BH_SHELL_DEVICE_DEGRADED},
    };
    (void)context;
    *count = sizeof(healthy) / sizeof(healthy[0]);
    return active == BH_SIM_NORMAL || active == BH_SIM_FULL_LOG ? healthy : broken;
}

void bh_sim_data_start(bh_sim_scenario_t scenario, bool battery) {
    static const bh_shell_provider_t provider = {
        .source = BH_SHELL_DATA_SIMULATED, .system = get_system, .devices = get_devices};
    active = scenario;
    has_battery = battery;
    start_ms = lv_tick_get();
    bh_shell_set_provider(scenario == BH_SIM_UNAVAILABLE ? NULL : &provider);
}

/* ---- in place of core/lib/runtime/src/boot_events_client.c, which asks the kernel ---- */

void bh_boot_events_get_snapshot(bh_boot_event_snapshot_t *snapshot) {
    const uint32_t now_ms = lv_tick_elaps(start_ms);
    memset(snapshot, 0, sizeof(*snapshot));
    for (size_t i = 0; i < scripts[active].count && scripts[active].steps[i].at_ms <= now_ms; ++i) {
        const step_t *step = &scripts[active].steps[i];
        bh_boot_event_record_t *event = &snapshot->events[snapshot->count++];
        event->timestamp_ns = (uint64_t)step->at_ms * 1000000U;
        event->stage = step->stage;
        event->status = step->status;
        event->error_code = step->error;
        (void)snprintf(event->component, sizeof(event->component), "%s", step->component);
        (void)snprintf(event->message, sizeof(event->message), "%s", step->message);
    }
    while (active == BH_SIM_FULL_LOG && snapshot->count < BH_BOOT_EVENT_RING_CAPACITY) {
        bh_boot_event_record_t *event = &snapshot->events[snapshot->count++];
        event->stage = BH_BOOT_STAGE_READY;
        event->status = BH_BOOT_STATUS_IN_PROGRESS;
        memset(event->component, 'w', sizeof(event->component) - 1U);
        memset(event->message, 'W', sizeof(event->message) - 1U);
    }
    snapshot->total_events = snapshot->count;
}

const char *bh_boot_status_name(bh_boot_status_t status) {
    static const char *const names[] = {"PENDING", "IN_PROGRESS", "OK", "WARNING", "ERROR"};
    return (size_t)status < sizeof(names) / sizeof(names[0]) ? names[status] : "UNKNOWN";
}
