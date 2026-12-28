#include "smp.h"
#include "hal/hal.h"
#include "hal/hal_ipi.h"
#include "hal/hal_timer.h"
#include "arch/cpu_relax.h"
#include <stdatomic.h>

/*
 * x86 has no instruction that flushes the TLB of another CPU, so one CPU asks the others
 * and waits. Every loop that waits for another CPU calls arch_cpu_relax(), which answers
 * requests: otherwise a CPU that waits with interrupts off for a lock held by the asking
 * CPU would never answer.
 *
 * A CPU that does not answer in time is marked in g_tlb_missed. Until it has flushed
 * everything no request succeeds, and none waits for it again.
 */
#define TLB_ANSWER_TIMEOUT_US 2000000U

static _Atomic uint64_t g_tlb_cpus;    /* CPUs that answer requests */
static _Atomic uint64_t g_tlb_pending; /* CPUs that still have to flush */
static _Atomic uint64_t g_tlb_missed;  /* CPUs that owe a flush of everything */
static _Atomic uint32_t g_tlb_lock;    /* protects the request below */
static _Atomic uint64_t g_tlb_start;
static _Atomic uint64_t g_tlb_len;

void x86_tlb_join_requests(void) {
    atomic_fetch_or_explicit(&g_tlb_cpus, 1ULL << hal_cpu_get_id(), memory_order_seq_cst);
}

void x86_tlb_serve_request(void) {
    /* Interrupts stay off, or the handler for the same request could answer it and
     * a new one could take its place halfway. */
    hal_irq_state_t irq_state = hal_irq_save_disable();
    uint64_t self = 1ULL << hal_cpu_get_id();
    if ((atomic_load_explicit(&g_tlb_pending, memory_order_acquire) & self) != 0U) {
        x86_tlb_flush_here(atomic_load_explicit(&g_tlb_start, memory_order_relaxed),
                           atomic_load_explicit(&g_tlb_len, memory_order_relaxed));
        atomic_fetch_and_explicit(&g_tlb_pending, ~self, memory_order_release);
    }
    /* Second, because the request above may have been given up and replaced meanwhile */
    if ((atomic_load_explicit(&g_tlb_missed, memory_order_seq_cst) & self) != 0U) {
        x86_tlb_flush_here(0U, UINT64_MAX);
        atomic_fetch_and_explicit(&g_tlb_missed, ~self, memory_order_seq_cst);
    }
    hal_irq_restore(irq_state);
}

kstatus_t x86_tlb_flush_all_cpus(uint64_t start, uint64_t len) {
    return x86_tlb_flush_cpus(UINT64_MAX, start, len);
}

kstatus_t x86_tlb_flush_cpus(uint64_t cpus, uint64_t start, uint64_t len) {
    hal_irq_state_t irq_state = hal_irq_save_disable();
    cpus &= ~(1ULL << hal_cpu_get_id());
    if ((atomic_load_explicit(&g_tlb_cpus, memory_order_seq_cst) & cpus) == 0U) {
        x86_tlb_flush_here(start, len);
        hal_irq_restore(irq_state);
        return K_OK;
    }
    while (atomic_exchange_explicit(&g_tlb_lock, 1U, memory_order_seq_cst) != 0U) {
        arch_cpu_relax();
    }
    uint64_t others = atomic_load_explicit(&g_tlb_cpus, memory_order_seq_cst) & cpus;
    /* A CPU that leaves this mask later has flushed after the caller's change */
    uint64_t missed = atomic_load_explicit(&g_tlb_missed, memory_order_seq_cst) & others;
    uint64_t asked = others & ~missed;
    atomic_store_explicit(&g_tlb_start, start, memory_order_relaxed);
    atomic_store_explicit(&g_tlb_len, len, memory_order_relaxed);
    atomic_store_explicit(&g_tlb_pending, asked, memory_order_seq_cst);
    hal_ipi_broadcast(others, HAL_IPI_TLB_SHOOTDOWN);
    x86_tlb_flush_here(start, len);

    uint64_t begin = hal_timer_read_counter();
    uint64_t limit = hal_timer_read_freq() / 1000000U * TLB_ANSWER_TIMEOUT_US;
    while ((atomic_load_explicit(&g_tlb_pending, memory_order_acquire) & asked) != 0U) {
        if (hal_timer_read_counter() - begin > limit) {
            uint64_t silent =
                atomic_load_explicit(&g_tlb_pending, memory_order_acquire) & asked;
            atomic_fetch_or_explicit(&g_tlb_missed, silent, memory_order_seq_cst);
            missed |= silent;
            break;
        }
        arch_cpu_relax();
    }
    atomic_store_explicit(&g_tlb_lock, 0U, memory_order_release);
    hal_irq_restore(irq_state);
    return missed == 0U ? K_OK : K_ERR_TIMEOUT;
}
