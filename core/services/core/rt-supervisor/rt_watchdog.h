#ifndef BHARAT_RT_WATCHDOG_H
#define BHARAT_RT_WATCHDOG_H

#include <stdbool.h>

#if BH_RT_HAS_WATCHDOG
/* From here on the machine restarts if rt_watchdog_kick() is not called for this long */
#define RT_WATCHDOG_TIMEOUT_MS 3000U
/* False if the machine has no watchdog or it does not behave */
bool rt_watchdog_arm(void);
void rt_watchdog_kick(void);
/* True once the machine ran for longer than the timeout, which only the kicks allow */
bool rt_watchdog_has_held(void);
#else
static inline void rt_watchdog_kick(void) {}
#endif

#endif
