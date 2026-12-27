/* SPDX-License-Identifier: MIT */
#undef NDEBUG
#include "bharat_shell.h"

#include <assert.h>
#include <string.h>

static void test_system(bh_shell_system_info_t *info, void *context) {
    info->known = BH_SHELL_KNOWS_UPTIME;
    info->uptime_seconds = *(const uint64_t *)context;
}

static const bh_shell_device_t *test_devices(size_t *count, void *context) {
    static const bh_shell_device_t device = {"Display", "test-gpu", BH_SHELL_DEVICE_DEGRADED};
    (void)context;
    *count = 1;
    return &device;
}

static const bh_shell_device_t *no_devices(size_t *count, void *context) {
    (void)context;
    *count = 5; /* wrong on purpose */
    return NULL;
}

static void test_events(bh_boot_event_snapshot_t *out, void *context) {
    (void)context;
    assert(out->count == 0U && out->total_events == 0U); /* it gets an empty one */
    out->count = 1000; /* wrong on purpose */
}

void bh_boot_events_get_snapshot(bh_boot_event_snapshot_t *snapshot) {
    memset(snapshot, 0, sizeof(*snapshot));
    snapshot->count = 3;
}

int main(void) {
    static bh_boot_event_snapshot_t events;
    bh_shell_system_info_t info;
    size_t count = 7;
    uint64_t uptime = 3661;

    /* Without a provider nothing is made up. */
    bh_shell_snapshot(&info);
    assert(bh_shell_data_source() == BH_SHELL_DATA_NONE);
    assert(info.known == 0U && info.cpu_cores == 0U && info.memory_total_mb == 0U);
    assert(info.profile == NULL && info.kernel_build == NULL);
    assert(info.architecture == NULL || strlen(info.architecture) > 0);
    assert(bh_shell_devices(&count) == NULL && count == 0);
    bh_shell_snapshot(NULL);

    bh_shell_provider_t provider = {.source = BH_SHELL_DATA_LIVE, .context = &uptime,
                                    .system = test_system, .devices = test_devices};
    bh_shell_set_provider(&provider);
    bh_shell_snapshot(&info);
    assert(bh_shell_data_source() == BH_SHELL_DATA_LIVE);
    assert(info.known == BH_SHELL_KNOWS_UPTIME && info.uptime_seconds == uptime);
    const bh_shell_device_t *devices = bh_shell_devices(&count);
    assert(count == 1 && devices[0].state == BH_SHELL_DEVICE_DEGRADED);

    /* Without events of the provider the runtime library is asked */
    bh_shell_boot_events(&events);
    assert(events.count == 3U);
    provider.events = test_events;
    provider.devices = no_devices;
    bh_shell_set_provider(&provider);
    assert(bh_shell_devices(&count) == NULL && count == 0);
    bh_shell_boot_events(&events);
    assert(events.count == BH_BOOT_EVENT_RING_CAPACITY);

    bh_shell_set_provider(NULL);
    assert(bh_shell_data_source() == BH_SHELL_DATA_NONE);
    bh_shell_snapshot(&info);
    assert(info.known == 0U);
    return 0;
}
