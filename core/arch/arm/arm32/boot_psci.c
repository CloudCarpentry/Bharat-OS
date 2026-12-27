#include "cpu_start.h"
#include "bharat_config.h"
#include "bharat/cpu_local.h"
#include "hal/hal.h"
#include "hal/hal_boot.h"
#include "hal/hal_discovery.h"
#include "hal/hal_mpa.h"
#include "mm.h"
#include <stddef.h>
#include <stdint.h>

#define PSCI_CPU_ON 0x84000003U
#define PSCI_SYSTEM_RESET 0x84000009U

/* What a CPU needs before it can run C code; cpu_start.S reads it with translation
 * and caches off. */
typedef struct {
    uint32_t stack_top;
    uint32_t cpu_local;
    uint32_t ttbr0;
    uint32_t ttbcr;
    uint32_t dacr;
    uint32_t sctlr;
} __attribute__((aligned(64))) bh_arm32_ap_context_t;

_Static_assert(offsetof(bh_arm32_ap_context_t, stack_top) == BH_AP_STACK_TOP &&
               offsetof(bh_arm32_ap_context_t, cpu_local) == BH_AP_CPU_LOCAL &&
               offsetof(bh_arm32_ap_context_t, ttbr0) == BH_AP_TTBR0 &&
               offsetof(bh_arm32_ap_context_t, ttbcr) == BH_AP_TTBCR &&
               offsetof(bh_arm32_ap_context_t, dacr) == BH_AP_DACR &&
               offsetof(bh_arm32_ap_context_t, sctlr) == BH_AP_SCTLR,
               "cpu_start.S reads these fields");

extern uint8_t g_per_core_stacks[MAX_SUPPORTED_CORES][16384];
extern void _secondary_trampoline(void);
extern void hal_cpu_init(void);
extern phys_addr_t vmm_get_kernel_root(void);

static bh_arm32_ap_context_t g_ap_context[MAX_SUPPORTED_CORES];
static bharat_boot_info_t g_arm32_boot_info;

bharat_boot_info_t *hal_boot_get_info(void) {
    return &g_arm32_boot_info;
}

void secondary_entry_arch_early(void) {
    hal_cpu_init(); /* the exception vectors */
}

void secondary_entry_arch_late(void) {}

static int32_t psci_call(uint32_t method, uint32_t function, uint32_t arg0, uint32_t arg1, uint32_t arg2) {
    register uint32_t r0 __asm__("r0") = function;
    register uint32_t r1 __asm__("r1") = arg0;
    register uint32_t r2 __asm__("r2") = arg1;
    register uint32_t r3 __asm__("r3") = arg2;
    if (method == 1U) {
        __asm__ volatile(".arch_extension sec\n\tsmc #0"
                         : "+r"(r0), "+r"(r1), "+r"(r2), "+r"(r3) :: "r12", "memory");
    } else {
        __asm__ volatile(".arch_extension virt\n\thvc #0"
                         : "+r"(r0), "+r"(r1), "+r"(r2), "+r"(r3) :: "r12", "memory");
    }
    return (int32_t)r0;
}

void hal_cpu_reboot(void) {
    const system_discovery_t *discovery = hal_get_system_discovery();
    if (discovery && (discovery->psci_method == 1U || discovery->psci_method == 2U)) {
        (void)psci_call(discovery->psci_method, PSCI_SYSTEM_RESET, 0U, 0U, 0U);
    }
    for (;;) hal_cpu_halt(); /* no firmware that restarts this machine */
}

/* The other CPUs must translate exactly as the boot CPU does, and memory is only
 * coherent between CPUs that have the MMU and caches on. */
static bool activate_kernel_root(void) {
    if (active_mem_protect->cpu_ops.get_root() == 0U) {
        phys_addr_t root = vmm_get_kernel_root();
        if (root == 0U) {
            return false;
        }
        active_mem_protect->cpu_ops.set_root(root);
    }
    return true;
}

int hal_boot_start_cpu(uint32_t cpu_id, uint64_t entry_point) {
    (void)entry_point;
    const system_discovery_t *discovery = hal_get_system_discovery();
    if (cpu_id == 0U || cpu_id >= MAX_SUPPORTED_CORES || cpu_id >= discovery->topology.cpu_count) {
        return -1;
    }
    /* hal_cpu_get_id() takes the CPU number from the hardware id. */
    uint32_t hw_id = (uint32_t)discovery->topology.cpus[cpu_id].hw_id;
    if (hw_id != cpu_id) {
        hal_serial_write("  [PSCI] CPU numbers with gaps or clusters are not supported\n");
        return -1;
    }
    if (discovery->psci_method != 1U && discovery->psci_method != 2U) {
        hal_serial_write("  [PSCI] No calling method discovered; refusing to guess one\n");
        return -1;
    }
    if (!activate_kernel_root()) {
        return -1;
    }

    bh_arm32_ap_context_t *context = &g_ap_context[cpu_id];
    context->stack_top = (uint32_t)(uintptr_t)&g_per_core_stacks[cpu_id][sizeof(g_per_core_stacks[0])];
    context->cpu_local = (uint32_t)(uintptr_t)&g_cpu_locals[cpu_id];
    __asm__ volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(context->ttbr0));
    __asm__ volatile("mrc p15, 0, %0, c2, c0, 2" : "=r"(context->ttbcr));
    __asm__ volatile("mrc p15, 0, %0, c3, c0, 0" : "=r"(context->dacr));
    __asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(context->sctlr));

    /* The new CPU reads this, and the page tables the walker reads are shareable. */
    __asm__ volatile("dsb\n\tmcr p15, 0, %0, c7, c10, 1\n\tdsb" /* DCCMVAC */
                     :: "r"(context) : "memory");

    return psci_call(discovery->psci_method, PSCI_CPU_ON, hw_id,
                     (uint32_t)(uintptr_t)_secondary_trampoline, (uint32_t)(uintptr_t)context) == 0 ? 0 : -1;
}
