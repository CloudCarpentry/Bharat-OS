#include "rt/rt_sync.h"
#include "thejas32_timer.h"
#include "thejas32_irq.h"
#include "aries_app_common.h"

#define BENCH_SAMPLES 32U

extern uint8_t __stack_limit[] __attribute__((weak));
extern uint8_t __stack_top[] __attribute__((weak));

typedef struct {
    uint32_t min;
    uint32_t p50;
    uint32_t p95;
    uint32_t p99;
    uint32_t max;
} bench_pct_t;

static void sort_u32(uint32_t *arr, uint32_t n) {
    for (uint32_t i = 1U; i < n; i++) {
        uint32_t key = arr[i];
        int32_t j = (int32_t)i - 1;
        while (j >= 0 && arr[j] > key) {
            arr[j + 1] = arr[j];
            j--;
        }
        arr[j + 1] = key;
    }
}

static void compute_pct(uint32_t *samples, uint32_t n, bench_pct_t *out) {
    if (n == 0U) {
        out->min = out->p50 = out->p95 = out->p99 = out->max = 0U;
        return;
    }
    sort_u32(samples, n);
    out->min = samples[0];
    out->p50 = samples[n / 2U];
    out->p95 = samples[(n * 95U) / 100U];
    out->p99 = samples[(n * 99U) / 100U];
    out->max = samples[n - 1U];
}

static void log_pct_line(const char *label, const bench_pct_t *p, const char *unit) {
    aries_log("[APP-009] ");
    aries_log(label);
    aries_log(" min=");
    aries_log_u32(p->min);
    aries_log(" p50=");
    aries_log_u32(p->p50);
    aries_log(" p95=");
    aries_log_u32(p->p95);
    aries_log(" p99=");
    aries_log_u32(p->p99);
    aries_log(" max=");
    aries_log_u32(p->max);
    aries_log(" ");
    aries_log(unit);
    aries_log("\n");
}

static bh_rt_mutex_t g_bench_mtx;
static bh_rt_sem_t g_bench_sem;
static bh_rt_event_t g_bench_evt;
static bh_rt_mqueue_t g_bench_mq;
static uint32_t g_bench_mq_buf[8];

static uint32_t g_dispatch_samples[BENCH_SAMPLES];
static uint32_t g_dispatch_idx = 0U;
static volatile uint64_t g_timer_fire_cyc = 0ULL;

static void bench_timer_cb(void *arg) {
    (void)arg;
    g_timer_fire_cyc = thejas32_read_mcycle64();
    bh_rt_event_set(&g_bench_evt, 0x01U);
}

static void bench_periodic_task(void *arg) {
    (void)arg;
    if (bh_rt_event_take(&g_bench_evt, 0x01U) && g_dispatch_idx < BENCH_SAMPLES) {
        uint64_t now = thejas32_read_mcycle64();
        uint32_t delta = (now >= g_timer_fire_cyc) ? (uint32_t)(now - g_timer_fire_cyc) : 0U;
        g_dispatch_samples[g_dispatch_idx++] = delta;
    }
}

static void bench_noop_task(void *arg) {
    (void)arg;
}

static uint32_t measure_stack_hwm_bytes(void) {
    uintptr_t lim = (uintptr_t)__stack_limit;
    uintptr_t top = (uintptr_t)__stack_top;
    if (top <= lim) return 0U;
    uint32_t total = (uint32_t)(top - lim);
    volatile uint8_t probe = 0U;
    uintptr_t sp_approx = (uintptr_t)&probe;
    if (sp_approx >= lim && sp_approx <= top) {
        return (uint32_t)(top - sp_approx);
    }
    return total;
}

int bh_aries_app_main(void) {
    aries_log("[APP-009] Bharat-OS Embedded Real-Time Benchmark\n");
    aries_log("[APP-009] EXECUTION_DOMAIN=SIMULATED_VIRTUAL_TIME (NOT silicon hardware)\n");
    aries_log("[APP-009] context_switch=N/A (cooperative callback runtime; no independent preemptive stacks)\n");

    bh_rt_mutex_init(&g_bench_mtx);
    bh_rt_sem_init(&g_bench_sem, 0, 16);
    bh_rt_event_init(&g_bench_evt);
    if (bh_rt_mqueue_init(&g_bench_mq, g_bench_mq_buf, sizeof(uint32_t), 8U) != BH_RT_OK) {
        return -1;
    }

    uint32_t mtx_cyc[BENCH_SAMPLES];
    uint32_t sem_cyc[BENCH_SAMPLES];
    uint32_t mq_cyc[BENCH_SAMPLES];
    uint32_t sched_cyc[BENCH_SAMPLES];

    /* 1. Mutex lock/unlock latency */
    for (uint32_t i = 0; i < BENCH_SAMPLES; i++) {
        uint64_t t0 = thejas32_read_mcycle64();
        (void)bh_rt_mutex_lock(&g_bench_mtx);
        (void)bh_rt_mutex_unlock(&g_bench_mtx);
        uint64_t t1 = thejas32_read_mcycle64();
        mtx_cyc[i] = (uint32_t)(t1 - t0);
    }

    /* 2. Semaphore give/take latency */
    for (uint32_t i = 0; i < BENCH_SAMPLES; i++) {
        uint64_t t0 = thejas32_read_mcycle64();
        (void)bh_rt_sem_give(&g_bench_sem);
        (void)bh_rt_sem_take(&g_bench_sem);
        uint64_t t1 = thejas32_read_mcycle64();
        sem_cyc[i] = (uint32_t)(t1 - t0);
    }

    /* 3. Message queue send/recv latency */
    for (uint32_t i = 0; i < BENCH_SAMPLES; i++) {
        uint32_t val = i, out = 0U;
        uint64_t t0 = thejas32_read_mcycle64();
        (void)bh_rt_mqueue_send(&g_bench_mq, &val);
        (void)bh_rt_mqueue_recv(&g_bench_mq, &out);
        uint64_t t1 = thejas32_read_mcycle64();
        mq_cyc[i] = (uint32_t)(t1 - t0);
    }

    /* 4. Task activation & scheduler overhead */
    uint64_t act_t0 = thejas32_read_mcycle64();
    int tid_noop = bh_rt_task_create("bench_noop", bench_noop_task, NULL, 2U, 10U, 0U);
    int tid_disp = bh_rt_task_create("bench_disp", bench_periodic_task, NULL, 1U, 10U, 100U);
    uint64_t act_t1 = thejas32_read_mcycle64();
    uint32_t task_act_cyc = (uint32_t)(act_t1 - act_t0);
    if (tid_noop < 0 || tid_disp < 0) return -1;

    for (uint32_t i = 0; i < BENCH_SAMPLES; i++) {
        uint64_t t0 = thejas32_read_mcycle64();
        (void)bh_rt_sched_run_once();
        uint64_t t1 = thejas32_read_mcycle64();
        sched_cyc[i] = (uint32_t)(t1 - t0);
    }

    /* 5. Timer event-to-task dispatch over 500 ms hardware-driven run */
    int tm = bh_rt_timer_start(20U, true, bench_timer_cb, NULL);
    if (tm < 0) return -1;
    bh_rt_sched_run_for_ms(500U);
    bh_rt_timer_stop(tm);

    bench_pct_t p_mtx, p_sem, p_mq, p_sched, p_disp;
    compute_pct(mtx_cyc, BENCH_SAMPLES, &p_mtx);
    compute_pct(sem_cyc, BENCH_SAMPLES, &p_sem);
    compute_pct(mq_cyc, BENCH_SAMPLES, &p_mq);
    compute_pct(sched_cyc, BENCH_SAMPLES, &p_sched);
    compute_pct(g_dispatch_samples, g_dispatch_idx, &p_disp);

    log_pct_line("mutex_lock_unlock", &p_mtx, "cycles");
    log_pct_line("sem_give_take", &p_sem, "cycles");
    log_pct_line("mqueue_send_recv", &p_mq, "cycles");
    log_pct_line("sched_overhead", &p_sched, "cycles");
    log_pct_line("timer_to_task_dispatch", &p_disp, "cycles");

    thejas32_timer_stats_t t_st;
    thejas32_timer_get_stats(0U, &t_st);
    bh_rt_sched_stats_t s_st;
    bh_rt_sched_get_stats(&s_st);
    bh_rt_memory_stats_t m_st;
    bh_rt_get_memory_stats(&m_st);
    const bh_rt_task_t *disp_info = bh_rt_task_info(tid_disp);
    uint32_t stack_hwm = measure_stack_hwm_bytes();

    aries_log("[APP-009] task_activation_cycles=");
    aries_log_u32(task_act_cyc);
    aries_log(" timer_irqs=");
    aries_log_u32((uint32_t)t_st.irq_count);
    aries_log(" max_timer_drift_cycles=");
    aries_log_i32(t_st.max_abs_drift_cycles);
    aries_log(" deadline_misses=");
    aries_log_u32(disp_info ? disp_info->missed_deadlines : 0U);
    aries_log("\n");

    aries_log("[APP-009] cpu_busy_us=");
    aries_log_u32((uint32_t)s_st.busy_us);
    aries_log(" cpu_total_us=");
    aries_log_u32((uint32_t)s_st.total_us);
    aries_log(" idle_wfi=");
    aries_log_u32((uint32_t)s_st.idle_wfi_count);
    aries_log(" stack_hwm_bytes=");
    aries_log_u32(stack_hwm);
    aries_log(" heap_hwm_bytes=0(static)\n");

    aries_log("[APP-009] sram_total_bytes=");
    aries_log_u32(m_st.total_static_bytes);
    aries_log(" image_bytes=");
    aries_log_u32(m_st.text_bytes + m_st.rodata_bytes + m_st.data_bytes);
    aries_log(" headroom_bytes=");
    aries_log_u32(m_st.headroom_bytes);
    aries_log("\n");

    if (t_st.irq_count < 400ULL || g_dispatch_idx == 0U) {
        aries_log("[APP-009] FAIL: insufficient hardware timer events\n");
        return -1;
    }

    aries_log("[APP-009] Benchmark complete: PASS\n");
    return 0;
}
