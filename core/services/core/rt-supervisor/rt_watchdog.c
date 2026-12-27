#include "rt_watchdog.h"
#include "rt_programs.h"
#include <bharat/uapi/bootstrap/service_launch.h>
#include <stddef.h>

static uint64_t g_armed_ns;

bool rt_watchdog_arm(void) {
    bh_watchdog_info_t info = {0};
    if (rt_bootstrap(BH_BOOTSTRAP_OP_QUERY_WATCHDOG, 0U, &info) != 0 ||
        info.version != BH_WATCHDOG_ABI_VERSION || info.struct_size != sizeof(info) ||
        info.timeout_ms != 0U) return false;
    if (info.reset_reason == BH_RESET_REASON_WATCHDOG) rt_log("RT_WATCHDOG: RESTARTED_THE_MACHINE\n");

    /* Not before it is armed, not outside of its limits, and only once */
    if (rt_bootstrap(BH_BOOTSTRAP_OP_KICK_WATCHDOG, 0U, NULL) == 0 ||
        rt_bootstrap(BH_BOOTSTRAP_OP_ARM_WATCHDOG, info.min_timeout_ms - 1U, NULL) == 0 ||
        rt_bootstrap(BH_BOOTSTRAP_OP_ARM_WATCHDOG, info.max_timeout_ms + 1U, NULL) == 0 ||
        rt_bootstrap(BH_BOOTSTRAP_OP_ARM_WATCHDOG, RT_WATCHDOG_TIMEOUT_MS, NULL) != 0 ||
        rt_bootstrap(BH_BOOTSTRAP_OP_ARM_WATCHDOG, info.max_timeout_ms, NULL) == 0 ||
        rt_bootstrap(BH_BOOTSTRAP_OP_QUERY_WATCHDOG, 0U, &info) != 0 ||
        info.timeout_ms != RT_WATCHDOG_TIMEOUT_MS) return false;
    g_armed_ns = rt_now_ns();
    rt_log(info.kind == BH_WATCHDOG_KIND_HARDWARE ? "RT_WATCHDOG: ARMED_HARDWARE\n"
                                                  : "RT_WATCHDOG: ARMED_VIRTUAL\n");
    return true;
}

void rt_watchdog_kick(void) { (void)rt_bootstrap(BH_BOOTSTRAP_OP_KICK_WATCHDOG, 0U, NULL); }

bool rt_watchdog_has_held(void) {
    return rt_now_ns() - g_armed_ns > 2ULL * RT_WATCHDOG_TIMEOUT_MS * 1000000ULL;
}
