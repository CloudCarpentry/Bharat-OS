/* Which CPUs take the interrupts of devices (ADR-063): never one that is only for real-time programs. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "hal/hal.h"
#include "irq/bh_irq.h"
#include "sched/cpu_partition.h"
#include "sched/sched.h"
#include "time/ktime.h"

static bharat_execution_config_t g_config;
static bool g_ready;
const bharat_execution_config_t *bharat_execution_mode_get_config(void) { return g_ready ? &g_config : NULL; }

uint32_t hal_cpu_get_id(void) { return 0U; }
void arch_cpu_relax(void) {}
void sched_wait_queue_init(wait_queue_t *queue) { (void)queue; }
void bh_thread_yield(void) {}
uint64_t sched_get_ticks(void) { return 0U; }
bh_kdeadline_t bh_deadline_after_ns(uint64_t ns) { return ns; }
bool bh_deadline_expired(bh_kdeadline_t deadline) { (void)deadline; return true; }

#define IRQ 7U

static uint64_t allowed(bharat_execution_mode_t mode, uint32_t cpus) {
    memset(&g_config, 0, sizeof(g_config));
    g_config.execution_mode = mode;
    g_config.active_cpu_count = cpus;
    assert(cpu_partition_init(&g_config) == K_OK);
    g_ready = true;
    uint64_t mask = 0U;
    for (uint32_t cpu = 0U; cpu < 8U; ++cpu)
        if (cpu_partition_should_receive_irq(cpu)) mask |= 1ULL << cpu;
    return mask;
}

static void check_roles(void) {
    const bharat_execution_mode_t gp = BHARAT_EXEC_MODE_GENERAL_PURPOSE, rt = BHARAT_EXEC_MODE_REALTIME,
                                  mix = BHARAT_EXEC_MODE_MIXED_CRITICAL;
    for (uint32_t cpus = 1U; cpus <= 6U; ++cpus) assert(allowed(gp, cpus) == (1ULL << cpus) - 1U);
    for (uint32_t cpus = 1U; cpus <= 6U; ++cpus) assert(allowed(rt, cpus) == 1U);
    assert(allowed(mix, 1U) == 1U);
    assert(allowed(mix, 2U) == 2U);
    assert(allowed(mix, 3U) == 5U);
    assert(allowed(mix, 4U) == 9U);
    assert(allowed(mix, 6U) == 0x39U);
}

static uint64_t g_set;
static int set_affinity(uint32_t irq, bh_irq_affinity_t affinity) {
    assert(irq == IRQ);
    g_set = affinity.mask;
    return 0;
}

static void check_affinity(void) {
    static const bh_irq_controller_ops_t controller = {.set_affinity = set_affinity};
    bh_irq_init_boot();
    assert(bh_irq_set_controller(IRQ, &controller) == K_OK);
    const bh_irq_handle_t handle = bh_irq_make_handle(IRQ, bh_irq_get_descriptor(IRQ)->generation, 0, 1);
    bh_irq_affinity_t now;

    /* Before the CPUs have roles, as before */
    g_ready = false;
    assert(bh_irq_cpu_for_device(2U) == 2U && bh_irq_pick_target_cpu(IRQ) == 0U);

    assert(allowed(BHARAT_EXEC_MODE_MIXED_CRITICAL, 4U) == 9U);
    assert(bh_irq_cpu_for_device(0U) == 0U && bh_irq_cpu_for_device(3U) == 3U);
    assert(bh_irq_cpu_for_device(1U) == 0U && bh_irq_cpu_for_device(2U) == 0U);
    assert(bh_irq_cpu_for_device(100U) == 0U);

    /* Of a mixed request the others are left */
    assert(bh_irq_set_affinity(handle, (bh_irq_affinity_t){.mask = 0xEU}) == K_OK && g_set == 8U);
    assert(bh_irq_pick_target_cpu(IRQ) == 3U);
    /* One for real-time CPUs only changes nothing */
    g_set = 0U;
    assert(bh_irq_set_affinity(handle, (bh_irq_affinity_t){.mask = 6U}) == K_ERR_DENIED && g_set == 0U);
    assert(bh_irq_set_affinity(handle, (bh_irq_affinity_t){.mask = 0U}) == K_ERR_DENIED);
    assert(bh_irq_get_affinity(handle, &now) == K_OK && now.mask == 8U);

    assert(allowed(BHARAT_EXEC_MODE_MIXED_CRITICAL, 2U) == 2U);
    assert(bh_irq_cpu_for_device(0U) == 1U);
}

int main(void) {
    check_roles();
    check_affinity();
    printf("IRQ CPUS: PASS\n");
    return 0;
}
