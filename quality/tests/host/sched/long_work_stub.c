#include "long_work_stub.h"

#include <assert.h>
#include <stddef.h>

#include "sched/sched.h"

uint32_t g_long_work;
uint32_t g_long_work_pauses;
void (*g_in_long_work_pause)(void);

uint32_t sched_begin_long_work(void) {
    ++g_long_work;
    return 1U;
}

void sched_end_long_work(uint32_t begun) {
    assert(begun == 1U && g_long_work != 0U);
    --g_long_work;
}

void sched_pause_long_work(void) {
    ++g_long_work_pauses;
    void (*const other)(void) = g_in_long_work_pause;
    if (!other) return;
    g_in_long_work_pause = NULL; /* the other thread's own calls do not pause */
    other();
    g_in_long_work_pause = other;
}
