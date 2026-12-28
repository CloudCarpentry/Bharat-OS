/*
 * TLB flushes across x86 CPUs when one of them is slow or stops. One host thread plays
 * all CPUs: the others act whenever the asking CPU waits. Each CPU has one TLB entry.
 */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>

#include "smp.h"
#include "hal/hal.h"
#include "hal/hal_ipi.h"
#include "hal/hal_timer.h"

#define CPUS 4U
#define PAGE 0x5000U

static uint32_t g_cpu;
static uint64_t g_now;
static bool g_stopped[CPUS];
static bool g_stale[CPUS];     /* still has the old translation of PAGE */
static uint64_t g_waited;      /* polls of the last request */
static uint32_t g_answers_after;

uint32_t hal_cpu_get_id(void) { return g_cpu; }
hal_irq_state_t hal_irq_save_disable(void) { return 0; }
void hal_irq_restore(hal_irq_state_t state) { (void)state; }
uint64_t hal_timer_read_counter(void) { return g_now; }
uint64_t hal_timer_read_freq(void) { return 1000000U; }
static uint64_t g_interrupted;
void hal_ipi_broadcast(uint64_t cpus, hal_ipi_reason_t reason) { g_interrupted = cpus; (void)reason; }

void x86_tlb_flush_here(uint64_t start, uint64_t len) {
    if (start <= PAGE && PAGE - start < len) g_stale[g_cpu] = false;
}

void arch_cpu_relax(void) {
    uint32_t asking = g_cpu;
    g_now += 1000U;
    if (++g_waited > g_answers_after) {
        for (g_cpu = 0; g_cpu < CPUS; ++g_cpu) {
            if (g_cpu != asking && !g_stopped[g_cpu]) x86_tlb_serve_request();
        }
    }
    g_cpu = asking;
}

static bool any_stale(void) {
    for (uint32_t i = 0; i < CPUS; ++i) {
        if (g_stale[i]) return true;
    }
    return false;
}

/* The page table changed; every CPU may have cached the old entry. */
static kstatus_t change_and_flush(uint32_t cpu, uint64_t start) {
    g_cpu = cpu;
    g_waited = 0;
    for (uint32_t i = 0; i < CPUS; ++i) g_stale[i] = start == PAGE;
    return x86_tlb_flush_all_cpus(start, 4096U);
}

static void continue_cpu(uint32_t cpu) {
    g_stopped[cpu] = false;
    g_cpu = cpu;
    x86_tlb_serve_request();
}

int main(void) {
    for (g_cpu = 0; g_cpu < CPUS; ++g_cpu) x86_tlb_join_requests();

    assert(change_and_flush(0U, PAGE) == K_OK && !any_stale());
    g_answers_after = 1000U; /* slow, but in time */
    assert(change_and_flush(1U, PAGE) == K_OK && !any_stale());
    g_answers_after = 0U;

    /* Only these CPUs can know the page: the others are left alone, and also if they are slow */
    g_stopped[1] = g_stopped[3] = true;
    g_cpu = 0U;
    g_stale[0] = g_stale[1] = g_stale[2] = true;
    assert(x86_tlb_flush_cpus(5U, PAGE, 4096U) == K_OK && g_interrupted == 4U);
    assert(!g_stale[0] && g_stale[1] && !g_stale[2]);
    g_interrupted = 0U;
    g_waited = 0U;
    g_stale[0] = true;
    assert(x86_tlb_flush_cpus(1U, PAGE, 4096U) == K_OK && !g_stale[0]);
    assert(g_interrupted == 0U && g_waited == 0U); /* nobody to ask */
    g_stopped[1] = g_stopped[3] = false;

    /* A stopped CPU: the request ends, and says that the old entry may still be used. */
    g_stopped[2] = true;
    uint64_t begin = g_now;
    assert(change_and_flush(0U, PAGE) == K_ERR_TIMEOUT);
    assert(g_now - begin < 10U * 1000000U);
    assert(g_stale[2] && !g_stale[1] && !g_stale[3]);

    /* Others do not wait for it again, still flush each other, and get no false success */
    assert(change_and_flush(3U, PAGE) == K_ERR_TIMEOUT);
    assert(g_waited < 5U && g_stale[2] && !g_stale[0] && !g_stale[1]);
    assert(x86_tlb_flush_cpus(1U << 2, PAGE, 4096U) == K_ERR_TIMEOUT);
    assert(x86_tlb_flush_cpus(1U << 1, PAGE, 4096U) == K_OK);

    /* The last request before it continues was for another page. It must drop both. */
    g_stale[2] = true;
    g_cpu = 1U;
    assert(x86_tlb_flush_all_cpus(0x9000U, 4096U) == K_ERR_TIMEOUT);
    assert(g_stale[2]);
    continue_cpu(2U);
    assert(!any_stale());
    g_cpu = 0U;
    assert(x86_tlb_flush_all_cpus(PAGE, 4096U) == K_OK); /* the retry succeeds */

    /* It takes part normally again. */
    assert(change_and_flush(0U, PAGE) == K_OK && !any_stale());
    assert(change_and_flush(2U, PAGE) == K_OK && !any_stale());
    printf("test_x86_tlb_request passed\n");
    return 0;
}
