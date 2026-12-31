#include "backend.h"
#include "native_support.h"

/* Native SDK runtime backend. It consumes the generated syscall ABI through
 * private native support helpers and exposes only the public SDK status model. */

static bh_status_t status_from_native(int result) {
    if (result == 0) return BH_OK;
    if (result == -1) return BH_ERR_INVALID_ARGUMENT;
    if (result == -4) return BH_ERR_ACCESS_DENIED;
    if (result == -3) return BH_ERR_UNSUPPORTED;
    if (result == -6) return BH_ERR_NO_MEMORY;
    if (result == -10) return BH_ERR_TIMEOUT;
    return BH_ERR_IO;
}

static void copy_literal(char *destination, size_t capacity, const char *source) {
    if (!destination || capacity == 0U) return;
    size_t i = 0U;
    while (i + 1U < capacity && source && source[i]) {
        destination[i] = source[i];
        ++i;
    }
    destination[i] = '\0';
}

bh_status_t bh_backend_console_write(const char *message) {
    if (!message) return BH_ERR_INVALID_ARGUMENT;
    size_t length = 0U;
    while (message[length]) ++length;
    return bh_native_sdk_console_write(message, length) == 0 ? BH_OK : BH_ERR_IO;
}

bh_status_t bh_backend_system_info(bh_system_info_t *info) {
    if (!info) return BH_ERR_INVALID_ARGUMENT;
    uint32_t cpu_count = 1U;
    int result = bh_native_sdk_query_system(&cpu_count);
    if (result != 0) return status_from_native(result);
    info->cpu_count = cpu_count;
    info->page_size = 4096U;
    copy_literal(info->os_name, sizeof(info->os_name), "Bharat-OS");
    copy_literal(info->os_version, sizeof(info->os_version), "0.1.0");
    return BH_OK;
}

bh_status_t bh_backend_time_now(uint64_t *nanoseconds) {
    if (!nanoseconds) return BH_ERR_INVALID_ARGUMENT;
    return bh_native_sdk_time_now(nanoseconds) == 0 ? BH_OK : BH_ERR_IO;
}

bh_status_t bh_backend_sleep(uint64_t nanoseconds) {
    const uint64_t ns_per_tick = UINT64_C(1000000);
    uint64_t ticks = nanoseconds / ns_per_tick;
    if (nanoseconds % ns_per_tick) ticks += 1U;
    return status_from_native((int)bh_native_sdk_sleep_ticks(ticks));
}

void bh_backend_exit(int32_t status) {
    bh_native_sdk_process_exit(status);
}
