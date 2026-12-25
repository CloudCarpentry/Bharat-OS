#include "arm32_mpu.h"
#include "../cpu_start.h"
#include "bharat/cpu_local.h"
#include "bharat_config.h"
#include "hal/hal.h"
#include "hal/hal_boot.h"
#include "hal/hal_discovery.h"

#include <stddef.h>
#include <stdint.h>

/*
 * Starts CPUs on a board without firmware. All of them enter boot.S at reset, and the
 * others wait there until the boot CPU puts a stack into their mailbox.
 */
typedef struct {
    uint32_t stack_top; /* written last; not zero means go */
    uint32_t cpu_local;
} __attribute__((aligned(64))) bh_arm32_mailbox_t;

_Static_assert(offsetof(bh_arm32_mailbox_t, stack_top) == BH_AP_STACK_TOP &&
               offsetof(bh_arm32_mailbox_t, cpu_local) == BH_AP_CPU_LOCAL &&
               sizeof(bh_arm32_mailbox_t) == (1U << BH_AP_MAILBOX_SHIFT),
               "boot.S reads these fields");

extern uint8_t g_per_core_stacks[MAX_SUPPORTED_CORES][16384];
extern void hal_cpu_init(void);
extern void bh_secondary_cpu_entry(uint64_t context);

/* The Cortex-R52 has up to four cores. Those that the kernel does not support also wait
 * here, so the size does not follow MAX_SUPPORTED_CORES. */
#define MAILBOX_COUNT 4U

/* In .data, because the other CPUs read it while the boot CPU still clears .bss. */
__attribute__((section(".data"))) bh_arm32_mailbox_t g_arm32_mailbox[MAILBOX_COUNT];

static bharat_boot_info_t g_arm32_boot_info;

bharat_boot_info_t *hal_boot_get_info(void) {
    return &g_arm32_boot_info;
}

void secondary_entry_arch_early(void) {
    hal_cpu_init(); /* the exception vectors */
}

void secondary_entry_arch_late(void) {}

/* boot.S calls this on the new CPU. A CPU without protection must not run programs, so
 * it stays out of the online mask. */
void arm32_secondary_start(void) {
    if (arm32_mpu_enable_local() != 0U) {
        bh_secondary_cpu_entry(0U);
    }
}

/* The new CPU reads the mailbox with its data cache off. */
static void publish(const bh_arm32_mailbox_t *mailbox) {
    __asm__ volatile("dsb\n\tmcr p15, 0, %0, c7, c10, 1\n\tdsb" /* DCCMVAC */
                     :: "r"(mailbox) : "memory");
}

int hal_boot_start_cpu(uint32_t cpu_id, uint64_t entry_point) {
    (void)entry_point;
    const system_discovery_t *discovery = hal_get_system_discovery();
    if (cpu_id == 0U || cpu_id >= MAX_SUPPORTED_CORES || cpu_id >= MAILBOX_COUNT ||
        cpu_id >= discovery->topology.cpu_count ||
        discovery->topology.cpus[cpu_id].hw_id != cpu_id) {
        return -1;
    }
    bh_arm32_mailbox_t *mailbox = &g_arm32_mailbox[cpu_id];
    mailbox->cpu_local = (uint32_t)(uintptr_t)&g_cpu_locals[cpu_id];
    publish(mailbox);
    mailbox->stack_top =
        (uint32_t)(uintptr_t)&g_per_core_stacks[cpu_id][sizeof(g_per_core_stacks[0])];
    publish(mailbox);
    __asm__ volatile("sev");
    return 0;
}
