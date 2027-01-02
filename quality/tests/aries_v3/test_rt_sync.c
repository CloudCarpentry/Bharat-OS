#include "rt/rt_sync.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Stub console_write_raw for host test binary */
void console_write_raw(const char *s, size_t len) {
    (void)fwrite(s, 1, len, stdout);
}

static uint32_t g_task_a_runs = 0;
static uint32_t g_task_b_runs = 0;
static uint32_t g_timer_fires = 0;
static bh_rt_mutex_t g_mtx;
static bh_rt_event_t g_evt;
static bh_rt_sem_t g_sem;
static bh_rt_mqueue_t g_mq;
static uint32_t g_mq_buf[4];

static void timer_cb(void *arg) {
    (void)arg;
    g_timer_fires++;
    bh_rt_event_set(&g_evt, 0x01U);
}

static void task_a(void *arg) {
    (void)arg;
    assert(bh_rt_mutex_lock(&g_mtx) == BH_RT_OK);
    g_task_a_runs++;
    (void)bh_rt_sem_give(&g_sem);
    assert(bh_rt_mutex_unlock(&g_mtx) == BH_RT_OK);
}

static void task_b(void *arg) {
    (void)arg;
    if (bh_rt_sem_take(&g_sem) == BH_RT_OK) {
        g_task_b_runs++;
    }
    (void)bh_rt_event_take(&g_evt, 0x01U);
}

int main(void) {
    bh_rt_sched_init();
    bh_rt_mutex_init(&g_mtx);
    bh_rt_event_init(&g_evt);
    bh_rt_sem_init(&g_sem, 0, 8);
    assert(bh_rt_mqueue_init(&g_mq, g_mq_buf, sizeof(uint32_t), 4U) == BH_RT_OK);

    /* Fault injection: queue exhaustion */
    for (uint32_t i = 0; i < 4U; i++) {
        assert(bh_rt_mqueue_send(&g_mq, &i) == BH_RT_OK);
    }
    uint32_t extra = 99U;
    assert(bh_rt_mqueue_send(&g_mq, &extra) == BH_RT_ERR_FULL);
    assert(g_mq.dropped == 1U);

    uint32_t out = 0U;
    assert(bh_rt_mqueue_recv(&g_mq, &out) == BH_RT_OK && out == 0U);

    /* Periodic tasks + timer + 10,000 scheduler iterations */
    int ta = bh_rt_task_create("task_a", task_a, NULL, 1U, 10U, 100U);
    int tb = bh_rt_task_create("task_b", task_b, NULL, 2U, 10U, 100U);
    assert(ta >= 0 && tb >= 0);

    int tm = bh_rt_timer_start(50U, true, timer_cb, NULL);
    assert(tm >= 0);

    bh_rt_sched_run_iterations(10000U);
    assert(g_task_a_runs >= 900U);
    assert(g_task_b_runs >= 900U);
    assert(g_timer_fires >= 190U);

    /* Fault injection: task pool exhaustion */
    for (uint32_t i = 2; i < BHARAT_RT_MAX_TASKS; i++) {
        assert(bh_rt_task_create("filler", task_a, NULL, 3U, 100U, 0U) >= 0);
    }
    assert(bh_rt_task_create("overflow", task_a, NULL, 3U, 100U, 0U) == BH_RT_ERR_NOMEM);

    printf("HOST_RT_SYNC_TEST: PASS (runs=%u/%u timers=%u)\n",
           g_task_a_runs, g_task_b_runs, g_timer_fires);
    return 0;
}
