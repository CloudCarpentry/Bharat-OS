#include "device/watchdog.h"
#include "hal/hal.h"
#include "hal/hal_irq.h"
#include "time/ktime.h"
#include <bharat/uapi/bootstrap/service_launch.h>

#define NO_CPU UINT32_MAX

/* Used only by the CPU that armed it. Its timer interrupt can come between the two halves of
 * a 64-bit store, so g_deadline changes with interrupts off. */
static uint32_t g_cpu = NO_CPU;
static bh_kdeadline_t g_deadline;
static uint64_t g_timeout_ns;

static bool is_here(void) {
    return __atomic_load_n(&g_cpu, __ATOMIC_ACQUIRE) == hal_cpu_get_id();
}

static void kick(void) {
    const hal_irq_state_t state = hal_irq_save_disable();
    g_deadline = bh_deadline_after_ns(g_timeout_ns);
    hal_irq_restore(state);
}

static kstatus_t start(uint32_t timeout_ms) {
    g_timeout_ns = timeout_ms * BH_KTIME_NS_PER_MS;
    kick();
    __atomic_store_n(&g_cpu, hal_cpu_get_id(), __ATOMIC_RELEASE);
    return K_OK;
}

const bh_watchdog_device_t bh_virtual_watchdog = {
    .name = "a timer of the kernel, which does not help if the kernel hangs",
    .kind = BH_WATCHDOG_KIND_VIRTUAL,
    .reset_reason = BH_RESET_REASON_UNKNOWN, /* nothing here survives the restart */
    .min_timeout_ms = 100U,
    .max_timeout_ms = 3600000U,
    .start = start,
    .kick = kick,
};

void bh_virtual_watchdog_tick(void) {
    if (!is_here() || !bh_deadline_expired(g_deadline)) return;
    hal_serial_write("  [WATCHDOG] Nobody kicked the virtual watchdog. Restarting.\n");
    hal_cpu_reboot();
}

uint64_t bh_virtual_watchdog_remaining_ns(void) {
    return is_here() ? bh_deadline_remaining_ns(g_deadline) : UINT64_MAX;
}
