#include "device/watchdog.h"
#include "hal/hal.h"
#include "syscall/usercopy.h"
#include "time/ktime.h"
#include "trap/syscall_status.h"
#include <bharat/uapi/bootstrap/service_launch.h>

static bh_watchdog_device_t g_device; /* written before there are programs */
static uint32_t g_timeout_ms;         /* 0 until it is armed */

void bh_system_watchdog_find(void) {
    bool found = false;
#if defined(BHARAT_ENABLE_HW_WATCHDOG)
    found = bh_i6300esb_find(&g_device);
#endif
#if defined(BHARAT_ENABLE_SW_WATCHDOG)
    if (!found) {
        g_device = bh_virtual_watchdog;
        found = true;
    }
#endif
    if (!found) {
        hal_serial_write("  [WATCHDOG] No device found.\n");
        return;
    }
    hal_serial_write(g_device.kind == BH_WATCHDOG_KIND_HARDWARE ? "  [WATCHDOG] Hardware: "
                                                                : "  [WATCHDOG] Virtual: ");
    hal_serial_write(g_device.name);
    hal_serial_write("\n");
    if (g_device.reset_reason == BH_RESET_REASON_WATCHDOG)
        hal_serial_write("  [WATCHDOG] It restarted the machine.\n");
}

#if defined(BHARAT_WATCHDOG_STALL_TEST)
/* From some time on the kernel hangs, or with the virtual watchdog, which would hang too,
 * the kicks have no effect. Not in a start that the watchdog caused: that one shows that it
 * worked. */
static bool is_stalled(void) {
    static bh_ktime_t first;
    if (first == 0U) first = bh_ktime_now();
    if (g_device.reset_reason == BH_RESET_REASON_WATCHDOG ||
        bh_ktime_now() - first < 3U * (uint64_t)g_timeout_ms * BH_KTIME_NS_PER_MS) return false;
    if (g_device.kind == BH_WATCHDOG_KIND_VIRTUAL) return true;
    hal_serial_write("  [WATCHDOG] TEST: the kernel hangs now.\n");
    hal_cpu_disable_interrupts();
    for (;;) __asm__ volatile("" ::: "memory");
}
#endif

static kstatus_t arm(uintptr_t timeout_ms) {
    if (g_timeout_ms != 0U) return K_ERR_BUSY;
    if (timeout_ms < g_device.min_timeout_ms || timeout_ms > g_device.max_timeout_ms)
        return K_ERR_INVALID_ARG;
    const kstatus_t status = g_device.start((uint32_t)timeout_ms);
    if (status == K_OK) g_timeout_ms = (uint32_t)timeout_ms;
    return status;
}

static kstatus_t query(uintptr_t result) {
    const bh_watchdog_info_t info = {
        .version = BH_WATCHDOG_ABI_VERSION, .struct_size = sizeof(info),
        .kind = g_device.kind, .reset_reason = g_device.reset_reason,
        .min_timeout_ms = g_device.min_timeout_ms, .max_timeout_ms = g_device.max_timeout_ms,
        .timeout_ms = g_timeout_ms};
    return bh_status_to_kstatus(bh_copy_to_user((void *)result, &info, sizeof(info)));
}

kstatus_t bh_system_watchdog_invoke(uintptr_t opcode, uintptr_t arg0, uintptr_t arg1) {
    if (g_device.start == NULL) return K_ERR_NOT_FOUND;
    switch (opcode) {
    case BH_BOOTSTRAP_OP_ARM_WATCHDOG: return arm(arg0);
    case BH_BOOTSTRAP_OP_KICK_WATCHDOG:
        if (g_timeout_ms == 0U) return K_ERR_BAD_STATE;
#if defined(BHARAT_WATCHDOG_STALL_TEST)
        if (is_stalled()) return K_OK;
#endif
        g_device.kick();
        return K_OK;
    case BH_BOOTSTRAP_OP_QUERY_WATCHDOG: return query(arg1);
    default: return K_ERR_INVALID_ARG;
    }
}
