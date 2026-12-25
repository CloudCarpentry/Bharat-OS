#include "lock_watch.h"
#include "hal/hal_timer.h"
#include "panic.h"
#include "time/ktime.h"

/* Longer than any wait for another CPU that is made with a lock held */
#define LOCK_WAIT_LIMIT_NS (30ULL * BH_KTIME_NS_PER_SEC)

void bh_lock_watch(uint64_t *since) {
    uint64_t now;
    if (!hal_timer_monotonic_ns(&now)) {
        return; /* early boot, with one CPU */
    }
    if (*since == 0U) {
        *since = now;
    } else if (now - *since > LOCK_WAIT_LIMIT_NS) {
        kernel_panic("a lock was not released; its CPU may have stopped");
    }
}
