#include "bharat_config.h"
#include "capability.h"
#include "hal/hal_ipi.h"
#include "hal/hal_boot.h"
#include "hal/hal_irq.h"
#include "hal/hal_timer.h"
#include "hal/hal_topology.h"
#include "hal/hal_cpu_topology.h"
#include "hal/hal_pt.h"
#include "hal/hal_tlb.h"
#include "hal/hal.h"
#include "hal/hal_irq.h"
#include "hal/hal_discovery.h"
#include "hal/hal_mpa.h"
#include "urpc/urpc_bootstrap.h"
#include "sched/sched.h"
#include "console/console_core.h"
#include "mm.h"
#include "mm/physmap.h"
#include "arch/arch_caps.h"
#include "arch/cpu_relax.h"
#include "profile/profile.h"
#include "panic.h"
#include "bharat/cpu_local.h"
#include <stdatomic.h>
#include "arch/arch_cpu_caps.h"

#define KPRINT(s) console_write_raw(s, string_length(s))

typedef struct {
    _Atomic bh_cpu_boot_state_t state;
    uint32_t logical_cpu_id;
    uint32_t hw_id;
    uint64_t boot_generation;
    uint8_t padding[64 - sizeof(_Atomic bh_cpu_boot_state_t) - sizeof(uint32_t)*2 - sizeof(uint64_t)];
} __attribute__((aligned(64))) bh_cpu_boot_record_t;

static bh_cpu_boot_record_t g_cpu_boot_records[BHARAT_MAX_CPUS];
static uint32_t g_system_core_count = 1U;
static _Atomic uint32_t g_smp_global_ready_mask;

enum {
    BH_SMP_GLOBAL_IRQ_READY = 1U << 0,
    BH_SMP_GLOBAL_TIMER_READY = 1U << 1,
    BH_SMP_GLOBAL_MM_READY = 1U << 2,
    BH_SMP_GLOBAL_SCHED_READY = 1U << 3,
    BH_SMP_GLOBAL_IPC_READY = 1U << 4,
    BH_SMP_GLOBAL_ALL_READY = BH_SMP_GLOBAL_IRQ_READY |
                              BH_SMP_GLOBAL_TIMER_READY |
                              BH_SMP_GLOBAL_MM_READY |
                              BH_SMP_GLOBAL_SCHED_READY |
                              BH_SMP_GLOBAL_IPC_READY
};

// Global array of boot context pointers for secondary cores (mapped to their physical context ID)
#if defined(__aarch64__)
static bh_arm64_ap_boot_context_t g_arm64_ap_contexts[BHARAT_MAX_CPUS];
#endif

// Declare multikernel channels without including multikernel.h
typedef struct {
    uint32_t src_core;
    uint32_t dst_core;
    void *urpc_ring;
    uint32_t ring_size;
} mk_channel_t;
int mk_establish_channel(uint32_t target_core, mk_channel_t *out_channel);

void bh_smp_set_cpu_state(uint32_t cpu_id, bh_cpu_boot_state_t state) {
    if (cpu_id < BHARAT_MAX_CPUS) {
        atomic_store_explicit(&g_cpu_boot_records[cpu_id].state, state, memory_order_release);
    }
}

bh_cpu_boot_state_t bh_smp_get_cpu_state(uint32_t cpu_id) {
    if (cpu_id < BHARAT_MAX_CPUS) {
        return atomic_load_explicit(&g_cpu_boot_records[cpu_id].state, memory_order_acquire);
    }
    return BH_CPU_BOOT_FAILED;
}

uint32_t bh_smp_get_online_core_count(void) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < BHARAT_MAX_CPUS; i++) {
        if (bh_smp_get_cpu_state(i) == BH_CPU_BOOT_ONLINE) {
            count++;
        }
    }
    return count == 0 ? 1 : count; // fallback to 1 if none online (e.g. non-SMP)
}

static atomic_uint g_smp_schedulers_released;

void bh_smp_release_secondary_cpus(void) {
    atomic_store_explicit(&g_smp_schedulers_released, 1U, memory_order_release);
    for (uint32_t cpu_id = 1; cpu_id < BHARAT_MAX_CPUS; ++cpu_id) {
        if (bh_smp_get_cpu_state(cpu_id) == BH_CPU_BOOT_ONLINE) {
            hal_ipi_send(cpu_id, HAL_IPI_RESCHEDULE);
        }
    }
}

int bh_smp_boot_primary_init(void) {
    for (uint32_t i = 0; i < BHARAT_MAX_CPUS; i++) {
        atomic_init(&g_cpu_boot_records[i].state, BH_CPU_BOOT_OFFLINE);
        g_cpu_boot_records[i].logical_cpu_id = i;
        g_cpu_boot_records[i].hw_id = 0;
        g_cpu_boot_records[i].boot_generation = 0;
    }

    g_system_core_count = 1U;
    atomic_store_explicit(&g_smp_global_ready_mask, 0U, memory_order_release);
    bh_smp_set_cpu_state(0, BH_CPU_BOOT_ONLINE);
    return 0;
}

void bh_smp_publish_global_readiness(void) {
    /*
     * Ownership: BSP publishes this immutable boot barrier after it has
     * initialized global IRQ, timer, MM, scheduler, and IPC resources.
     * Secondary CPUs only consume the by-value mask; no AP may initialize or
     * reset a foreign core's global scheduler/MM state.
     */
    atomic_store_explicit(&g_smp_global_ready_mask, BH_SMP_GLOBAL_ALL_READY,
                          memory_order_release);
}

static bool bh_smp_global_readiness_available(void) {
    return atomic_load_explicit(&g_smp_global_ready_mask,
                                memory_order_acquire) == BH_SMP_GLOBAL_ALL_READY;
}

static void print_hex64(uint64_t value) {
    char buf[17];
    static const char hex[] = "0123456789ABCDEF";
    for (uint32_t i = 0; i < 16U; ++i) {
        uint32_t shift = (15U - i) * 4U;
        buf[i] = hex[(value >> shift) & 0xFU];
    }
    buf[16] = '\0';
    console_write_raw(buf, 16);
}

static uint64_t cpu_mask_for_count(uint32_t count) {
    if (count >= 64U) {
        return UINT64_MAX;
    }
    return (count == 0U) ? 0U : ((1ULL << count) - 1ULL);
}

static uint64_t smp_online_mask(uint32_t requested_cpus) {
    uint64_t mask = 0U;
    uint32_t limit = requested_cpus < 64U ? requested_cpus : 64U;
    for (uint32_t cpu_id = 0; cpu_id < limit; ++cpu_id) {
        if (bh_smp_get_cpu_state(cpu_id) == BH_CPU_BOOT_ONLINE) {
            mask |= (1ULL << cpu_id);
        }
    }
    return mask;
}

static void smp_print_masks(uint32_t requested_cpus) {
    uint64_t requested_mask = cpu_mask_for_count(requested_cpus);
    uint64_t online_mask = smp_online_mask(requested_cpus);
    KPRINT("SMP_REQUESTED_MASK: ");
    print_hex64(requested_mask);
    KPRINT("\nSMP_ONLINE_MASK:    ");
    print_hex64(online_mask);
    KPRINT("\nSMP_FAILED_MASK:    ");
    print_hex64(requested_mask & ~online_mask);
    KPRINT("\nSMP_BOOT_EPOCH:     1\n");
}

// Bounded monotonic timer ticks to ms conversion helpers
static uint64_t ms_to_ticks(uint64_t ms) {
    uint64_t freq = hal_timer_read_freq();
    if (freq == 0) {
        // Fallback for mock timers or uninitialized state (use 1MHz)
        freq = 1000000ULL;
    }
    return (ms * freq) / 1000ULL;
}

#if defined(__aarch64__)
static void flush_cache_range(void *addr, size_t size) {
    uintptr_t start = (uintptr_t)addr;
    uintptr_t end = start + size;
    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    uint32_t line_size = 4 << ((ctr >> 16) & 0xF);

    start &= ~(line_size - 1);
    while (start < end) {
        __asm__ volatile("dc cvac, %0" :: "r"(start) : "memory");
        start += line_size;
    }
    __asm__ volatile("dsb sy; isb" ::: "memory");
}
#endif

extern uint8_t g_per_core_stacks[MAX_SUPPORTED_CORES][16384];

int bh_smp_start_secondary_cpus(uint32_t requested_cpus) {
    if (!arch_has_cap(ARCH_CAP_SMP)) {
        g_system_core_count = 1U;
        return 0;
    }

    /* Use the same normalized topology authority as scheduler partitioning.
     * An empty firmware inventory confirms only the BSP, not phantom APs. */
    hal_cpu_topology_info_t topology;
    if (!hal_cpu_topology_query(&topology) || topology.discovered_cpu_count == 0U) {
        return -1;
    }
    if (requested_cpus > topology.discovered_cpu_count) {
        requested_cpus = topology.discovered_cpu_count;
    }

    if (requested_cpus > MAX_SUPPORTED_CORES) {
        requested_cpus = MAX_SUPPORTED_CORES;
    }
    g_system_core_count = requested_cpus;

    if (requested_cpus <= 1) {
        smp_print_masks(1U);
        return 0;
    }

    KPRINT("  [SMP] Starting secondary CPUs...\n");
    hal_ipi_init_cpu_local(0U); /* the others call it on their way up */

#if defined(__aarch64__)
    /* The boot CPU can still be running with its MMU off here, so TTBR is not a
     * usable root. Activate the prepared kernel root on the boot CPU first: the
     * secondary CPUs then share its translation regime and memory attributes. */
    phys_addr_t kernel_root = arm64_activate_kernel_root();
    if (kernel_root == 0U) {
        KPRINT("  [SMP] Error: no kernel translation root; secondary CPUs not started\n");
        return -1;
    }
    uint64_t bsp_tcr, bsp_mair, bsp_sctlr;
    __asm__ volatile("mrs %0, tcr_el1" : "=r"(bsp_tcr));
    __asm__ volatile("mrs %0, mair_el1" : "=r"(bsp_mair));
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(bsp_sctlr));
#endif

    // Clean structures to point of coherency and setup context for secondary cores
    for (uint32_t cpu_id = 1; cpu_id < requested_cpus; cpu_id++) {
        bh_smp_set_cpu_state(cpu_id, BH_CPU_BOOT_STARTING);

        // Prepare physical boot context for ARM64 if needed
#if defined(__aarch64__)
        bh_arm64_ap_boot_context_t *ctx = &g_arm64_ap_contexts[cpu_id];
        ctx->logical_cpu_id = cpu_id;

        // Setup per-core physical stack top
        uint64_t stack_top_phys = (uintptr_t)&g_per_core_stacks[cpu_id][16384];
        ctx->stack_top_phys = stack_top_phys;

        // The trampoline installs kernel_root_phys in both TTBRs; the kernel
        // executes from the identity mapping it contains.
        ctx->kernel_root_phys = kernel_root;
        ctx->ttbr0_root_phys = kernel_root;

        // Same translation control, attributes and cache state as the boot CPU
        ctx->tcr_el1 = bsp_tcr;
        ctx->mair_el1 = bsp_mair;
        ctx->sctlr_el1 = bsp_sctlr;

        // VBAR_EL1
        uint64_t vbar_val;
        __asm__ volatile("mrs %0, vbar_el1" : "=r"(vbar_val));
        ctx->vbar_el1 = vbar_val;

        ctx->boot_generation = 1;

        // Clean boot context, stack metadata and page table updates to Point of Coherency (PoC)
        flush_cache_range(ctx, sizeof(*ctx));
#endif

        // Assembly trampoline entry point
        extern void _secondary_trampoline(void);
        uint64_t entry_point = (uint64_t)(uintptr_t)_secondary_trampoline;

#if defined(__aarch64__)
        uint64_t context_arg = (uint64_t)(uintptr_t)ctx;
        (void)entry_point;
#else
        uint64_t context_arg = entry_point;
#endif

        KPRINT("  [SMP] Launching CPU ");
        char id_buf[4];
        id_buf[0] = '0' + (cpu_id % 10);
        id_buf[1] = '\n';
        id_buf[2] = '\0';
        console_write_raw(id_buf, 2);

        int rc = hal_boot_start_cpu(cpu_id, context_arg);
        if (rc != 0) {
            KPRINT("  [SMP] Error: hal_boot_start_cpu failed\n");
            bh_smp_set_cpu_state(cpu_id, BH_CPU_BOOT_FAILED);
        }
    }

    // Concurrent waiting with bounded monotonic ticks deadline
    // Use standard 2,000 ms global AP-online deadline (5,000 ms for QEMU CI/tests)
    uint64_t wait_ms = 5000;
    uint64_t start_tick = hal_timer_read_counter();
    uint64_t timeout_ticks = ms_to_ticks(wait_ms);

    bool all_online = false;
    uint32_t cpus_printed = 0;
    while (hal_timer_read_counter() - start_tick < timeout_ticks) {
        all_online = true;
        for (uint32_t cpu_id = 1; cpu_id < requested_cpus; cpu_id++) {
            bh_cpu_boot_state_t state = bh_smp_get_cpu_state(cpu_id);
            if (state == BH_CPU_BOOT_ONLINE) {
                if (!(cpus_printed & (1 << cpu_id))) {
                    cpus_printed |= (1 << cpu_id);
                    KPRINT("SMP: CPU");
                    char c = '0' + cpu_id;
                    console_write_raw(&c, 1);
                    KPRINT(" ONLINE\n");
                }
            } else {
                all_online = false;
            }
        }
        if (all_online) {
            break;
        }
        arch_cpu_relax();
    }

    if (all_online) {
        KPRINT("  [SMP] All requested harts are ONLINE!\n");
        smp_print_masks(requested_cpus);
        return 0;
    }

    // Handle failures per CPU
    for (uint32_t cpu_id = 1; cpu_id < requested_cpus; cpu_id++) {
        bh_cpu_boot_state_t state = bh_smp_get_cpu_state(cpu_id);
        if (state != BH_CPU_BOOT_ONLINE) {
            bh_smp_set_cpu_state(cpu_id, BH_CPU_BOOT_FAILED);
            KPRINT("  [SMP] Core ");
            char id_c = '0' + (cpu_id % 10);
            console_write_raw(&id_c, 1);
            KPRINT(" failed to boot! State: ");
            char st_c = '0' + (state % 10);
            console_write_raw(&st_c, 1);
            KPRINT("\n");
        }
    }

    smp_print_masks(requested_cpus);

    // Failure policy enforcement: Fail closed for diagnostic/hardened/SMP required profiles, quarantine for GP.
    KernelExecutionProfile exec_profile = get_kernel_execution_profile();
    if (exec_profile == PROFILE_KERNEL_GP) {
        KPRINT("  [SMP] GP profile: continuing in degraded/quarantined mode.\n");
        return 0; // Allow continuation with fewer cores
    } else {
        kernel_panic("SMP: required CPU count not online - fail closed!");
    }

    return -1;
}

// Canonical C secondary-core entry point
void bh_secondary_cpu_entry(uint64_t context_phys) {
    uint32_t core_id = hal_cpu_get_id();

    // If context_phys is present (ARM64), use it to obtain logical ID
    if (context_phys != 0) {
#if defined(__aarch64__)
        bh_arm64_ap_boot_context_t *ctx = (bh_arm64_ap_boot_context_t *)physmap_phys_to_virt(context_phys);
        core_id = ctx->logical_cpu_id;
#endif
    }

    bh_smp_set_cpu_state(core_id, BH_CPU_BOOT_STARTING);

    if (!bh_smp_global_readiness_available()) {
        bh_smp_set_cpu_state(core_id, BH_CPU_BOOT_FAILED);
        goto halt_loop;
    }

    // Step 3: Setup initial exceptions/CSRs
    secondary_entry_arch_early();
    bh_smp_set_cpu_state(core_id, BH_CPU_BOOT_ARCH_READY);

    // Step 4: CPU-local identity initialization
    cpu_local_init(core_id);
    arch_cpu_caps_init_ap(); // what this CPU can do, and with it the fast memory copy

    // Step 5: Local GIC/IRQ initialization
    hal_irq_init_cpu_local(core_id);
    hal_ipi_init_cpu_local(core_id);
    bh_smp_set_cpu_state(core_id, BH_CPU_BOOT_IRQ_READY);

    // Step 6: Local timer initialization
    hal_timer_init_cpu_local(core_id);
    bh_smp_set_cpu_state(core_id, BH_CPU_BOOT_TIMER_READY);

    // Step 7: Per-core MM/TLB publication; global VMM state is BSP-owned.
    if (mm_cpu_online(core_id) != 0) {
        bh_smp_set_cpu_state(core_id, BH_CPU_BOOT_FAILED);
        goto halt_loop;
    }
    bh_smp_set_cpu_state(core_id, BH_CPU_BOOT_MEMORY_READY);

    // Step 8: uRPC endpoint binding
    if (urpc_bootstrap_core(core_id) != 0) {
        bh_smp_set_cpu_state(core_id, BH_CPU_BOOT_FAILED);
        goto halt_loop;
    }
    bh_smp_set_cpu_state(core_id, BH_CPU_BOOT_URPC_READY);
    urpc_mark_ready(core_id);

    // Establish specific multi-kernel channels
    for (uint32_t i = 0U; i < g_system_core_count; ++i) {
        if (i != core_id) {
            mk_channel_t chan;
            mk_establish_channel(i, &chan);
        }
    }

    // Step 9: Publish this CPU's scheduler readiness without resetting foreign runqueues.
    if (sched_cpu_online(core_id) != 0) {
        bh_smp_set_cpu_state(core_id, BH_CPU_BOOT_FAILED);
        goto halt_loop;
    }
    bh_smp_set_cpu_state(core_id, BH_CPU_BOOT_SCHED_READY);

    // Step 10: Atomic publication of ONLINE
    bh_smp_set_cpu_state(core_id, BH_CPU_BOOT_ONLINE);

    // Step 11: Wait for the boot CPU to finish single-CPU initialization. Interrupts
    // stay masked: hal_cpu_halt() returns all the same, so the release is not missed.
    while (atomic_load_explicit(&g_smp_schedulers_released, memory_order_acquire) == 0U) {
        hal_cpu_halt();
    }

    // From here on this CPU takes part in what the others do, such as TLB flushes
    secondary_entry_arch_late();

    // Step 12: This context is the CPU's idle thread from here on
    if (sched_start_local(bharat_boot_active_policy()->timer_tick_hz) != 0) {
        KPRINT("  [SMP] No scheduler tick on a secondary CPU\n");
    } else if (cap_remote_cpu_online() != K_OK) {
        KPRINT("  [SMP] A secondary CPU cannot share capabilities\n");
    }
    hal_cpu_enable_interrupts();
    sched_reschedule();
    sched_idle_loop();

halt_loop:
    while (1) {
        hal_cpu_halt();
    }
}

// Common secondary entry point wrapper (deprecated, kept for legacy/compatibility)
void secondary_entry_common(void) {
    bh_secondary_cpu_entry(0);
}
