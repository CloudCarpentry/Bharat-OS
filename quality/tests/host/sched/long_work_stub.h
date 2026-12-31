/* Long kernel work in tests without the scheduler, see sched_begin_long_work() */
#ifndef LONG_WORK_STUB_H
#define LONG_WORK_STUB_H

#include <stdint.h>

extern uint32_t g_long_work; /* what began and did not end yet */
extern uint32_t g_long_work_pauses;
extern void (*g_in_long_work_pause)(void); /* what another thread does there */

#endif
