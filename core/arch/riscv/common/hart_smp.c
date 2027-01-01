#include "hart_smp.h"
#include "../include/riscv_priv.h"
#include "../boot/sbi.h"
#include "bharat_config.h"
#include "bharat/cpu_local.h"
#include "hal/hal.h"
#include "hal/hal_boot.h"
#include "hal/hal_discovery.h"
#include "hal/hal_ipi.h"
#include "hal/hal_mpa.h"
#include "hal/hal_timer.h"
#include "mm.h"
#include "panic.h"
#include <stdatomic.h>
#include <stddef.h>

/* What a hart needs before it can run C code; hart_entry.S reads it with
 * translation off. */
typedef struct {
    uintptr_t stack_top;
    uintptr_t cpu_local;
    uintptr_t satp;
} bh_riscv_ap_context_t;

_Static_assert(offsetof(bh_riscv_ap_context_t, stack_top) == BH_AP_STACK_TOP * sizeof(uintptr_t) &&
               offsetof(bh_riscv_ap_context_t, cpu_local) == BH_AP_CPU_LOCAL * sizeof(uintptr_t) &&
               offsetof(bh_riscv_ap_context_t, satp) == BH_AP_SATP * sizeof(uintptr_t),
               "hart_entry.S reads these fields");

extern uint8_t g_per_core_stacks[MAX_SUPPORTED_CORES][16384];
extern void _secondary_trampoline(void);
extern phys_addr_t vmm_get_kernel_root(void);

static uintptr_t g_cpu_hart[MAX_SUPPORTED_CORES]; /* written before other harts run */
static bh_riscv_ap_context_t g_ap_context[MAX_SUPPORTED_CORES];

/* RISC-V has one software interrupt per hart, so the reasons wait here, one bit
 * each. Any CPU sets a bit; only the owner clears it. */
static _Atomic uint32_t g_ipi_reasons[MAX_SUPPORTED_CORES];

uintptr_t riscv_cpu_to_hart(uint32_t cpu_id) {
    return cpu_id < MAX_SUPPORTED_CORES ? g_cpu_hart[cpu_id] : 0U;
}

void riscv_hart_map_init(uint64_t boot_hart) {
    system_topology_t *topology = &hal_get_system_discovery()->topology;
    for (uint32_t i = 1U; i < topology->cpu_count; ++i) {
        if (topology->cpus[i].hw_id == boot_hart) {
            topology->cpus[i].hw_id = topology->cpus[0].hw_id;
            topology->cpus[0].hw_id = boot_hart;
        }
    }
    g_cpu_hart[0] = (uintptr_t)boot_hart;
    for (uint32_t i = 1U; i < topology->cpu_count && i < MAX_SUPPORTED_CORES; ++i) {
        g_cpu_hart[i] = (uintptr_t)topology->cpus[i].hw_id;
    }
}

uint32_t hal_cpu_get_id(void) {
    /* The thread pointer is zero until the boot CPU has set up its CPU-local data. */
    const cpu_local_t *local = (const cpu_local_t *)arch_cpu_local_ptr();
    return local ? local->cpu_id : 0U;
}

/* The other harts must translate exactly as the boot CPU does, because pointers to
 * physical memory depend on whether translation is on. */
static bool activate_kernel_root(uintptr_t *satp) {
    *satp = 0U;
#if !defined(BHARAT_RISCV_PRIV_MODE_M)
    if (active_mem_protect->cpu_ops.get_root() == 0U) {
        phys_addr_t root = vmm_get_kernel_root();
        if (root == 0U) {
            return false;
        }
        active_mem_protect->cpu_ops.set_root(root);
    }
    __asm__ volatile("csrr %0, satp" : "=r"(*satp));
#endif
    return true;
}

int hal_boot_start_cpu(uint32_t cpu_id, uint64_t entry_point) {
    (void)entry_point;
    if (cpu_id == 0U || cpu_id >= MAX_SUPPORTED_CORES ||
        cpu_id >= hal_get_system_discovery()->topology.cpu_count) {
        return -1;
    }

    bh_riscv_ap_context_t *context = &g_ap_context[cpu_id];
    if (!activate_kernel_root(&context->satp)) {
        return -1;
    }
    context->stack_top = (uintptr_t)&g_per_core_stacks[cpu_id][sizeof(g_per_core_stacks[0])];
    context->cpu_local = (uintptr_t)&g_cpu_locals[cpu_id];
    g_cpu_locals[cpu_id].cpu_id = cpu_id;
    atomic_thread_fence(memory_order_seq_cst);

    return sbi_hart_start(g_cpu_hart[cpu_id], (uintptr_t)_secondary_trampoline, (uintptr_t)context);
}

#if !defined(BHARAT_RISCV_PRIV_MODE_M)
/* The firmware interrupts the other CPUs itself, also while their kernel has interrupts off. */
static kstatus_t flush_all_harts(uintptr_t start, uintptr_t size) {
    atomic_thread_fence(memory_order_seq_cst); /* the page table change comes first */
    if (sbi_remote_sfence_vma_all_harts(start, size) != 0) {
        return K_ERR_TIMEOUT;
    }
    __asm__ volatile("sfence.vma" ::: "memory");
    return K_OK;
}

kstatus_t riscv_tlb_flush_cpus(uint64_t cpus, virt_addr_t start, size_t len) {
    const uint32_t self = hal_cpu_get_id();
    unsigned long harts = 0U;
    for (uint32_t cpu = 0U; cpu < MAX_SUPPORTED_CORES; ++cpu) {
        if (cpu == self || (cpus & (1ULL << cpu)) == 0U) continue;
        if (g_cpu_hart[cpu] >= sizeof(harts) * 8U) return flush_all_harts((uintptr_t)start, len);
        harts |= 1UL << g_cpu_hart[cpu];
    }
    atomic_thread_fence(memory_order_seq_cst); /* the page table change comes first */
    if (harts != 0U && sbi_remote_sfence_vma(harts, (uintptr_t)start, len) != 0) {
        return K_ERR_TIMEOUT;
    }
    __asm__ volatile("sfence.vma" ::: "memory");
    return K_OK;
}

kstatus_t riscv_tlb_flush_page_broadcast(uint16_t asid, virt_addr_t vaddr) {
    (void)asid;
    return flush_all_harts((uintptr_t)vaddr, PAGE_SIZE);
}

kstatus_t riscv_tlb_flush_range_broadcast(uint16_t asid, virt_addr_t start, size_t len) {
    (void)asid;
    return flush_all_harts((uintptr_t)start, len);
}

kstatus_t riscv_tlb_flush_all_broadcast(uint16_t asid) {
    (void)asid;
    return flush_all_harts(0U, UINTPTR_MAX);
}
#endif

/* hart_entry.S has set the trap registers already. */
void secondary_entry_arch_early(void) {}
void secondary_entry_arch_late(void) {}

void hal_ipi_init_cpu_local(uint32_t cpu_id) {
    (void)cpu_id;
    __asm__ volatile("csrs " RV_IE ", %0" ::"r"(1UL << RV_IRQ_SOFT));
}

void hal_ipi_send(uint32_t target_cpu, hal_ipi_reason_t reason) {
    if (target_cpu >= MAX_SUPPORTED_CORES) {
        return;
    }
    atomic_fetch_or_explicit(&g_ipi_reasons[target_cpu], 1U << (uint32_t)reason, memory_order_seq_cst);
    sbi_send_ipi(1UL, g_cpu_hart[target_cpu]);
}

void hal_ipi_broadcast(uint64_t mask, hal_ipi_reason_t reason) {
    for (uint32_t cpu = 0U; cpu < MAX_SUPPORTED_CORES && cpu < 64U; ++cpu) {
        if ((mask & (1ULL << cpu)) != 0U) {
            hal_ipi_send(cpu, reason);
        }
    }
}

static void set_own_soft_irq(bool pending) {
#if defined(BHARAT_RISCV_PRIV_MODE_M)
    *BH_CLINT_MSIP(g_cpu_hart[hal_cpu_get_id()]) = pending ? 1U : 0U;
#else
    if (pending) {
        __asm__ volatile("csrs sip, %0" ::"r"(1UL << RV_IRQ_SOFT) : "memory");
    } else {
        __asm__ volatile("csrc sip, %0" ::"r"(1UL << RV_IRQ_SOFT) : "memory");
    }
#endif
}

bool hal_irq_is_ipi(uint32_t hwirq, hal_ipi_reason_t *reason) {
    if (hwirq != RV_IRQ_SOFT) {
        return false;
    }
    /* Clear the interrupt before reading, so a reason that arrives now raises it
     * again. The caller handles one reason and may switch threads while doing so:
     * keep the interrupt raised for the rest. */
    _Atomic uint32_t *reasons = &g_ipi_reasons[hal_cpu_get_id()];
    set_own_soft_irq(false);
    atomic_thread_fence(memory_order_seq_cst);
    uint32_t pending = atomic_load_explicit(reasons, memory_order_seq_cst);
    if (pending == 0U) {
        *reason = HAL_IPI_TLB_SHOOTDOWN; /* already handled; trap entry polls its queue */
        return true;
    }
    uint32_t bit = (uint32_t)__builtin_ctz(pending);
    atomic_fetch_and_explicit(reasons, ~(1U << bit), memory_order_seq_cst);
    if ((pending & (pending - 1U)) != 0U) {
        set_own_soft_irq(true);
    }
    *reason = (hal_ipi_reason_t)bit;
    return true;
}

void hal_send_ipi_payload(uint32_t target_core, uint64_t payload) {
    (void)payload; /* the command itself waits in the target's queue */
    hal_ipi_send(target_core, HAL_IPI_RESCHEDULE);
}
