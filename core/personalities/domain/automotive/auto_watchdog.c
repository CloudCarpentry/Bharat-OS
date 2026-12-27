#include <bharat/uapi/safety/bh_watchdog.h>
#include <heartbeat.h>
#include <trace/bh_fast_trace.h>
#include <stddef.h>

#define MAX_WATCHED_TASKS 8
#define ALLOWED_MISSES 1U

static bh_watchdog_heartbeat_t g_heartbeats[MAX_WATCHED_TASKS];
static uint32_t g_num_watched_tasks = 0;

void bh_watchdog_init(void) {
    g_num_watched_tasks = 0;
}

static bh_watchdog_heartbeat_t *find_task(uint32_t task_id) {
    for (uint32_t i = 0; i < g_num_watched_tasks; i++) {
        if (g_heartbeats[i].task_id == task_id) return &g_heartbeats[i];
    }
    return NULL;
}

int bh_watchdog_register(uint32_t task_id, uint64_t period_ns, uint64_t current_ns) {
    if (g_num_watched_tasks >= MAX_WATCHED_TASKS || period_ns == 0U || find_task(task_id)) return -1;
    bh_heartbeat_start(&g_heartbeats[g_num_watched_tasks], task_id, period_ns, current_ns);
    return (int)g_num_watched_tasks++;
}

void bh_watchdog_heartbeat(uint32_t task_id, uint64_t current_ns) {
    bh_watchdog_heartbeat_t *beat = find_task(task_id);
    if (!beat) return;
    bh_heartbeat_seen(beat, current_ns);
    bh_fast_trace_emit(BH_TRACE_AUTO_WATCHDOG_HEARTBEAT, task_id, 0, 0);
}

/* The status of the task that is worst off */
bh_watchdog_status_t bh_watchdog_check(uint64_t current_ns) {
    bh_watchdog_status_t worst_status = BH_WATCHDOG_OK;
    for (uint32_t i = 0; i < g_num_watched_tasks; i++) {
        bh_watchdog_status_t status = bh_heartbeat_check(&g_heartbeats[i], ALLOWED_MISSES, current_ns);
        if (status == BH_WATCHDOG_EXPIRED) {
            bh_fast_trace_emit(BH_TRACE_AUTO_WATCHDOG_MISS, g_heartbeats[i].task_id, g_heartbeats[i].missed_count, 0);
        }
        if (status > worst_status) worst_status = status;
    }
    return worst_status;
}
