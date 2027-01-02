#include "rt/rt_sync.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Stub console_write_raw for host test binary */
void console_write_raw(const char *s, size_t len) {
    (void)fwrite(s, 1, len, stdout);
}

static uint32_t g_cb100_count = 0U;
static uint32_t g_cb250_count = 0U;
static uint32_t g_eq1_runs = 0U;
static uint32_t g_eq2_runs = 0U;
static uint32_t g_oneshot_runs = 0U;
static bh_rt_mutex_t g_mtx;
static bh_rt_event_t g_evt;
static bh_rt_sem_t g_sem;
static bh_rt_mqueue_t g_mq;
static uint32_t g_mq_buf[4];

static void cb_100ms(void *arg) {
    (void)arg;
    g_cb100_count++;
}

static void cb_250ms(void *arg) {
    (void)arg;
    g_cb250_count++;
}

static void task_eq1(void *arg) {
    (void)arg;
    g_eq1_runs++;
}

static void task_eq2(void *arg) {
    (void)arg;
    g_eq2_runs++;
}

static void task_oneshot(void *arg) {
    (void)arg;
    g_oneshot_runs++;
}

static int g_owner_task_id = -1;
static void task_mutex_owner(void *arg) {
    (void)arg;
    assert(bh_rt_mutex_lock(&g_mtx) == BH_RT_OK);
    assert(g_mtx.owner_task == (uint32_t)g_owner_task_id);
}

static void task_mutex_thief(void *arg) {
    (void)arg;
    assert(bh_rt_mutex_unlock(&g_mtx) == BH_RT_ERR_PERM);
}

static void run_host_ms(uint32_t ms) {
    for (uint32_t i = 0; i < ms; i++) {
        (void)bh_rt_sched_run_once();
        bh_rt_test_tick_advance(1U);
    }
}

int main(void) {
    /* 1. Init, queue-full, semaphore, event */
    bh_rt_sched_init();
    bh_rt_mutex_init(&g_mtx);
    bh_rt_event_init(&g_evt);
    bh_rt_sem_init(&g_sem, 0, 8);
    assert(bh_rt_mqueue_init(&g_mq, g_mq_buf, sizeof(uint32_t), 4U) == BH_RT_OK);

    for (uint32_t i = 0; i < 4U; i++) {
        assert(bh_rt_mqueue_send(&g_mq, &i) == BH_RT_OK);
    }
    uint32_t extra = 99U;
    assert(bh_rt_mqueue_send(&g_mq, &extra) == BH_RT_ERR_FULL);
    assert(g_mq.dropped == 1U);
    uint32_t out = 0U;
    assert(bh_rt_mqueue_recv(&g_mq, &out) == BH_RT_OK && out == 0U);

    assert(bh_rt_sem_give(&g_sem) == BH_RT_OK);
    assert(bh_rt_sem_take(&g_sem) == BH_RT_OK);
    assert(bh_rt_sem_take(&g_sem) == BH_RT_ERR_BUSY);

    bh_rt_event_set(&g_evt, 0x05U);
    assert(bh_rt_event_take(&g_evt, 0x01U) == 0x01U);
    assert(bh_rt_event_peek(&g_evt) == 0x04U);

    /* 2. 100 ms and 250 ms periodic callbacks over 10,000 ms (10s) */
    int t100 = bh_rt_timer_start(100U, true, cb_100ms, NULL);
    int t250 = bh_rt_timer_start(250U, true, cb_250ms, NULL);
    assert(t100 >= 0 && t250 >= 0);

    run_host_ms(10050U);
    assert(g_cb100_count == 100U);
    assert(g_cb250_count == 40U);

    /* 3. Timer cancellation & restart (no catch-up storm) */
    bh_rt_timer_stop(t100);
    uint32_t saved_100 = g_cb100_count;
    run_host_ms(500U);
    assert(g_cb100_count == saved_100);
    assert(bh_rt_timer_restart(t100, 100U) == BH_RT_OK);
    run_host_ms(250U);
    assert(g_cb100_count == saved_100 + 2U);

    /* 4. Fair round-robin for equal-priority tasks + one-shot completion */
    bh_rt_sched_init();
    int eq1 = bh_rt_task_create("eq1", task_eq1, NULL, 2U, 1U, 0U);
    int eq2 = bh_rt_task_create("eq2", task_eq2, NULL, 2U, 1U, 0U);
    int os = bh_rt_task_create("oneshot", task_oneshot, NULL, 1U, 0U, 0U);
    assert(eq1 >= 0 && eq2 >= 0 && os >= 0);
    run_host_ms(200U);
    assert(g_oneshot_runs == 1U);
    assert(bh_rt_task_info(os)->state == BH_RT_TASK_COMPLETED);
    assert(g_eq1_runs >= 95U && g_eq2_runs >= 95U);

    /* 5. Mutex ownership enforcement */
    bh_rt_sched_init();
    bh_rt_mutex_init(&g_mtx);
    g_owner_task_id = bh_rt_task_create("owner", task_mutex_owner, NULL, 1U, 0U, 0U);
    int thief = bh_rt_task_create("thief", task_mutex_thief, NULL, 2U, 0U, 0U);
    assert(g_owner_task_id >= 0 && thief >= 0);
    (void)bh_rt_sched_run_once(); /* owner runs and locks */
    (void)bh_rt_sched_run_once(); /* thief runs and fails unlock with BH_RT_ERR_PERM */

    /* 6. 32-bit tick wraparound correctness */
    bh_rt_sched_init();
    g_cb100_count = 0U;
    bh_rt_test_tick_advance(0xFFFFFFA0U);
    assert(bh_rt_timer_start(100U, true, cb_100ms, NULL) >= 0);
    run_host_ms(250U);
    assert(g_cb100_count == 2U);

    /* 7. Task pool exhaustion */
    for (uint32_t i = 0; i < BHARAT_RT_MAX_TASKS; i++) {
        assert(bh_rt_task_create("filler", task_eq1, NULL, 3U, 100U, 0U) >= 0);
    }
    assert(bh_rt_task_create("overflow", task_eq1, NULL, 3U, 100U, 0U) == BH_RT_ERR_NOMEM);

    printf("HOST_RT_SYNC_TEST: PASS (eq1=%u eq2=%u wrap_cb=%u)\n",
           g_eq1_runs, g_eq2_runs, g_cb100_count);
    return 0;
}
