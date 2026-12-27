/* SPDX-License-Identifier: MIT */
#include "bharat_shell.h"

#include <string.h>

static bh_shell_provider_t data_provider;

void bh_shell_set_provider(const bh_shell_provider_t *provider) {
    if (provider != NULL) {
        data_provider = *provider;
    } else {
        memset(&data_provider, 0, sizeof(data_provider));
    }
}

bh_shell_data_source_t bh_shell_data_source(void) {
    return data_provider.source;
}

void bh_shell_snapshot(bh_shell_system_info_t *info) {
    if (info == NULL) {
        return;
    }

    memset(info, 0, sizeof(*info));
#if defined(__x86_64__)
    info->architecture = "x86_64";
#elif defined(__aarch64__)
    info->architecture = "aarch64";
#elif defined(__riscv) && (__riscv_xlen == 64)
    info->architecture = "riscv64";
#elif defined(__riscv) && (__riscv_xlen == 32)
    info->architecture = "riscv32";
#elif defined(__arm__)
    info->architecture = "arm32";
#endif

    if (data_provider.system != NULL) {
        data_provider.system(info, data_provider.context);
    }
}

void bh_shell_boot_events(bh_boot_event_snapshot_t *out) {
    if (data_provider.events != NULL) {
        memset(out, 0, sizeof(*out));
        data_provider.events(out, data_provider.context);
    } else {
        bh_boot_events_get_snapshot(out);
    }
    if (out->count > BH_BOOT_EVENT_RING_CAPACITY) {
        out->count = BH_BOOT_EVENT_RING_CAPACITY;
    }
}

const bh_shell_device_t *bh_shell_devices(size_t *count) {
    size_t found = 0;
    const bh_shell_device_t *devices = NULL;
    if (data_provider.devices != NULL) {
        devices = data_provider.devices(&found, data_provider.context);
    }
    if (count != NULL) {
        *count = devices != NULL ? found : 0;
    }
    return devices;
}
