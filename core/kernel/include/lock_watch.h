#ifndef BHARAT_LOCK_WATCH_H
#define BHARAT_LOCK_WATCH_H

#include <stdint.h>

/* Every wait for a lock calls this now and then. A CPU that stopped while it held a lock
 * would otherwise stop all others silently, one after the other. The lock cannot be taken
 * from it, because what it protects may be half changed, so the system panics instead.
 * since starts at 0. Weak, so that code which is tested alone does not need it. */
void bh_lock_watch(uint64_t *since) __attribute__((weak));

#define BH_LOCK_WATCH_POLLS 0x10000U

static inline void bh_lock_waited(uint32_t *polls, uint64_t *since) {
    if (++*polls % BH_LOCK_WATCH_POLLS == 0U && bh_lock_watch) {
        bh_lock_watch(since);
    }
}

#endif
