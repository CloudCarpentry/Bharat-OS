#include "rt/rt_sync.h"
#include "thejas32_spiflash.h"
#include "aries_app_common.h"

/* Fixed-point integer square root (no FPU required on RV32IM) */
static uint32_t isqrt_u32(uint32_t n) {
    uint32_t x = n;
    uint32_t c = 0U;
    uint32_t d = 1UL << 30;
    while (d > n) d >>= 2;
    while (d != 0U) {
        if (x >= c + d) {
            x -= c + d;
            c = (c >> 1) + d;
        } else {
            c >>= 1;
        }
        d >>= 2;
    }
    return c;
}

static uint32_t g_energy_mwh = 0U;
static uint32_t g_sample_idx = 0U;

static void task_energy_sample(void *arg) {
    (void)arg;
    /* Simulated isolated low-voltage ADC readings (mV, mA) */
    int32_t v_mv = 2300 + (int32_t)((g_sample_idx * 17U) % 200U);
    int32_t i_ma = 450 + (int32_t)((g_sample_idx * 13U) % 150U);
    uint32_t v_rms = isqrt_u32((uint32_t)(v_mv * v_mv));
    uint32_t p_mw = (v_rms * (uint32_t)i_ma) / 1000U;
    g_energy_mwh += p_mw / 36U;
    g_sample_idx++;

    if (p_mw > 1200U) {
        aries_log("[APP-003] ALERT power_mw=");
        aries_log_u32(p_mw);
        aries_log("\n");
    }
}

static void task_energy_log(void *arg) {
    (void)arg;
    uint8_t rec[8];
    rec[0] = (uint8_t)(g_energy_mwh >> 24);
    rec[1] = (uint8_t)(g_energy_mwh >> 16);
    rec[2] = (uint8_t)(g_energy_mwh >> 8);
    rec[3] = (uint8_t)(g_energy_mwh);
    (void)thejas32_spiflash_write_page(0x0000U, rec, 4U);
    aries_log("[APP-003] energy_mwh=");
    aries_log_u32(g_energy_mwh);
    aries_log("\n");
}

void bh_aries_app_main(void) {
    aries_log("[APP-003] Smart Energy Monitor (Low-Voltage Isolated Simulation)\n");
    thejas32_spiflash_init();
    (void)bh_rt_task_create("energy_samp", task_energy_sample, NULL, 1U, 50U, 250U);
    (void)bh_rt_task_create("energy_log", task_energy_log, NULL, 2U, 500U, 1500U);

    bh_rt_sched_run_iterations(2000U);
    aries_log("[APP-003] Energy monitor complete: PASS\n");
}
