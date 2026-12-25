#include "smp.h"
#include "bharat_config.h"
#include "arch/cpu_relax.h"
#include "bharat/cpu_local.h"
#include "hal/hal.h"
#include "hal/hal_boot.h"
#include "hal/hal_discovery.h"
#include "hal/hal_ipi.h"
#include "hal/hal_timer.h"
#include "mm.h"
#include "panic.h"
#include <stdatomic.h>
#include <stddef.h>

_Static_assert(offsetof(cpu_local_t, cpu_id) == X86_CPU_LOCAL_ID_OFFSET,
               "hal_cpu_get_id() reads this field through %gs");
_Static_assert(HAL_IPI_PANIC_SYNC + 1 == X86_IPI_VECTOR_COUNT,
               "trap_entry.S has one entry for each reason");
_Static_assert(MAX_SUPPORTED_CORES <= 64, "a CPU mask is 64 bits");

#define APIC_COMMAND_INIT 0x4500U
#define APIC_COMMAND_STARTUP(page) (0x4600U | ((page) >> 12))
#define APIC_COMMAND_FIXED(vector) (0x4000U | (vector))
#define MSR_EFER 0xC0000080U
#define EFER_LMA (1U << 10)
#define CR4_PCIDE (1U << 17) /* can only be set once in long mode */
#define TLB_FLUSH_PAGES_MAX 32U
#define TLB_FLUSH_TIMEOUT_US 10000000U

extern uint8_t g_per_core_stacks[MAX_SUPPORTED_CORES][16384];
extern phys_addr_t vmm_get_kernel_root(void);

extern uint8_t _secondary_trampoline[], x86_ap_end[];
extern uint8_t x86_ap_cr0[], x86_ap_cr3[], x86_ap_cr4[], x86_ap_efer[];
extern uint8_t x86_ap_stack[], x86_ap_cpu_local[], x86_ap_taken[];

/* The address of a trampoline field in the copy that the starting CPU runs. */
#define AP_FIELD(type, field) \
    ((volatile type *)(uintptr_t)(X86_AP_PAGE + (uintptr_t)((field) - _secondary_trampoline)))

static bharat_boot_info_t g_x86_64_boot_info;

bharat_boot_info_t *hal_boot_get_info(void) {
    return &g_x86_64_boot_info;
}

/* --- CPU discovery ------------------------------------------------------ */

struct acpi_rsdp {
    char signature[8];
    uint8_t checksum;
    char oem_id[6];
    uint8_t revision;
    uint32_t rsdt_address;
} __attribute__((packed));

struct acpi_table {
    char signature[4];
    uint32_t length;
    uint8_t rest[28];
} __attribute__((packed));

struct acpi_madt {
    struct acpi_table header;
    uint32_t local_apic_address;
    uint32_t flags;
    uint8_t entries[];
} __attribute__((packed));

#define MADT_LOCAL_APIC 0U
#define MADT_LOCAL_APIC_LEN 8U
#define MADT_CPU_ENABLED 1U
#define ACPI_TABLE_MAX_LEN 0x100000U

static bool checksum_ok(const void *data, size_t len) {
    const uint8_t *bytes = data;
    uint8_t sum = 0U;
    for (size_t i = 0; i < len; ++i) {
        sum = (uint8_t)(sum + bytes[i]);
    }
    return sum == 0U;
}

static bool has_signature(const char *found, const char *wanted, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        if (found[i] != wanted[i]) {
            return false;
        }
    }
    return true;
}

static const struct acpi_table *acpi_table_at(uint32_t address) {
    const struct acpi_table *table = (const struct acpi_table *)(uintptr_t)address;
    if (address == 0U || table->length < sizeof(*table) ||
        table->length > ACPI_TABLE_MAX_LEN || !checksum_ok(table, table->length)) {
        return NULL;
    }
    return table;
}

static const struct acpi_madt *find_madt(void) {
    /* The BIOS puts the root pointer in this area, on a 16-byte boundary. */
    for (uintptr_t at = 0xE0000U; at < 0x100000U; at += 16U) {
        const struct acpi_rsdp *rsdp = (const struct acpi_rsdp *)at;
        if (!has_signature(rsdp->signature, "RSD PTR ", 8U) ||
            !checksum_ok(rsdp, sizeof(*rsdp))) {
            continue;
        }
        const struct acpi_table *rsdt = acpi_table_at(rsdp->rsdt_address);
        if (!rsdt) {
            return NULL;
        }
        const uint8_t *entry = (const uint8_t *)rsdt + sizeof(*rsdt);
        for (size_t left = rsdt->length - sizeof(*rsdt); left >= 4U; left -= 4U, entry += 4U) {
            uint32_t address;
            __builtin_memcpy(&address, entry, sizeof(address));
            const struct acpi_table *table = acpi_table_at(address);
            if (table && has_signature(table->signature, "APIC", 4U) &&
                table->length >= sizeof(struct acpi_madt)) {
                return (const struct acpi_madt *)table;
            }
        }
        return NULL;
    }
    return NULL;
}

static void add_cpu(system_topology_t *topology, uint32_t apic_id) {
    uint32_t cpu = topology->cpu_count;
    if (cpu >= MAX_SUPPORTED_CORES) {
        return;
    }
    topology->cpus[cpu].cpu_id = cpu;
    topology->cpus[cpu].hw_id = apic_id;
    topology->cpus[cpu].node_id = 0U;
    topology->cpus[cpu].is_bsp = (cpu == 0U);
    topology->cpu_count = cpu + 1U;
}

void x86_discover_cpus(void) {
    system_topology_t *topology = &hal_get_system_discovery()->topology;
    uint32_t boot_apic = x86_apic_id();
    topology->cpu_count = 0U;
    add_cpu(topology, boot_apic);

    const struct acpi_madt *madt = find_madt();
    if (!madt) {
        return;
    }
    const uint8_t *entry = madt->entries;
    const uint8_t *end = (const uint8_t *)madt + madt->header.length;
    while (end - entry >= 2 && entry[1] >= 2U && entry[1] <= end - entry) {
        /* type, length, ACPI processor, APIC ID, 32-bit flags */
        if (entry[0] == MADT_LOCAL_APIC && entry[1] >= MADT_LOCAL_APIC_LEN &&
            (entry[4] & MADT_CPU_ENABLED) != 0U && entry[3] != boot_apic) {
            add_cpu(topology, entry[3]);
        }
        entry += entry[1];
    }
}

static uint32_t cpu_to_apic(uint32_t cpu_id) {
    return (uint32_t)hal_get_system_discovery()->topology.cpus[cpu_id].hw_id;
}

/* --- Starting the other CPUs --------------------------------------------- */

static bool wait_until_taken(void) {
    for (uint32_t i = 0; i < 1000U; ++i) {
        if (*AP_FIELD(uint32_t, x86_ap_taken) != 0U) {
            return true;
        }
        x86_delay_us(100U);
    }
    return false;
}

int hal_boot_start_cpu(uint32_t cpu_id, uint64_t entry_point) {
    (void)entry_point;
    if (cpu_id == 0U || cpu_id >= hal_get_system_discovery()->topology.cpu_count) {
        return -1;
    }
    /* All CPUs share the kernel's own root; it must be reachable from 32 bits. */
    phys_addr_t root = vmm_get_kernel_root();
    if (root == 0U || root > UINT32_MAX) {
        return -1;
    }

    size_t size = (size_t)(x86_ap_end - _secondary_trampoline);
    for (size_t i = 0; i < size; ++i) {
        ((volatile uint8_t *)(uintptr_t)X86_AP_PAGE)[i] = _secondary_trampoline[i];
    }
    uint64_t cr0, cr4;
    uint32_t efer, efer_high;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    __asm__ volatile("rdmsr" : "=a"(efer), "=d"(efer_high) : "c"(MSR_EFER));
    *AP_FIELD(uint32_t, x86_ap_cr0) = (uint32_t)cr0;
    *AP_FIELD(uint32_t, x86_ap_cr3) = (uint32_t)root;
    *AP_FIELD(uint32_t, x86_ap_cr4) = (uint32_t)cr4 & ~CR4_PCIDE;
    *AP_FIELD(uint32_t, x86_ap_efer) = efer & ~EFER_LMA;
    *AP_FIELD(uint64_t, x86_ap_stack) =
        (uintptr_t)&g_per_core_stacks[cpu_id][sizeof(g_per_core_stacks[0])];
    *AP_FIELD(uint64_t, x86_ap_cpu_local) = (uintptr_t)&g_cpu_locals[cpu_id];
    g_cpu_locals[cpu_id].cpu_id = cpu_id;
    atomic_thread_fence(memory_order_seq_cst);

    /* The sequence and delays from Intel's multiprocessor specification. The
     * second startup interrupt is ignored by a CPU that took the first. */
    uint32_t apic = cpu_to_apic(cpu_id);
    x86_apic_send(apic, APIC_COMMAND_INIT);
    x86_delay_us(10000U);
    x86_apic_send(apic, APIC_COMMAND_STARTUP(X86_AP_PAGE));
    x86_delay_us(200U);
    if (*AP_FIELD(uint32_t, x86_ap_taken) == 0U) {
        x86_apic_send(apic, APIC_COMMAND_STARTUP(X86_AP_PAGE));
    }
    if (wait_until_taken()) {
        return 0;
    }
    x86_apic_send(apic, APIC_COMMAND_INIT); /* it must not run the page of the next CPU */
    return -1;
}

void secondary_entry_arch_early(void) {
    x86_cpu_tables_init(hal_cpu_get_id());
}

/* --- Flushing the TLB of other CPUs ---------------------------------------
 * x86 has no instruction for this, so one CPU asks the others and waits. Every
 * loop that waits for another CPU calls arch_cpu_relax(), which answers requests:
 * otherwise a CPU that waits with interrupts off for a lock held by the asking CPU
 * would never answer. */

static _Atomic uint64_t g_tlb_cpus;    /* CPUs that answer requests */
static _Atomic uint64_t g_tlb_pending; /* CPUs that still have to flush */
static _Atomic uint32_t g_tlb_lock;    /* protects the request below */
static uint64_t g_tlb_start;
static uint64_t g_tlb_len;

static void tlb_flush_local(uint64_t start, uint64_t len) {
    if (len > (uint64_t)TLB_FLUSH_PAGES_MAX * PAGE_SIZE) {
        uint64_t cr3;
        __asm__ volatile("mov %%cr3, %0; mov %0, %%cr3" : "=r"(cr3)::"memory");
        return;
    }
    uint64_t end = start + len;
    for (uint64_t page = start & ~(uint64_t)(PAGE_SIZE - 1U); page < end; page += PAGE_SIZE) {
        __asm__ volatile("invlpg (%0)" ::"r"(page) : "memory");
    }
}

void x86_tlb_serve_request(void) {
    /* Interrupts stay off, or the handler for the same request could answer it and
     * a new one could take its place halfway. */
    hal_irq_state_t irq_state = hal_irq_save_disable();
    uint64_t self = 1ULL << hal_cpu_get_id();
    if ((atomic_load_explicit(&g_tlb_pending, memory_order_acquire) & self) != 0U) {
        tlb_flush_local(g_tlb_start, g_tlb_len);
        atomic_fetch_and_explicit(&g_tlb_pending, ~self, memory_order_release);
    }
    hal_irq_restore(irq_state);
}

void x86_tlb_flush_all_cpus(uint64_t start, uint64_t len) {
    hal_irq_state_t irq_state = hal_irq_save_disable();
    while (atomic_exchange_explicit(&g_tlb_lock, 1U, memory_order_seq_cst) != 0U) {
        arch_cpu_relax();
    }
    uint64_t others = atomic_load_explicit(&g_tlb_cpus, memory_order_seq_cst) &
                      ~(1ULL << hal_cpu_get_id());
    g_tlb_start = start;
    g_tlb_len = len;
    atomic_store_explicit(&g_tlb_pending, others, memory_order_seq_cst);
    hal_ipi_broadcast(others, HAL_IPI_TLB_SHOOTDOWN);
    tlb_flush_local(start, len);

    uint64_t begin = hal_timer_read_counter();
    uint64_t limit = hal_timer_read_freq() / 1000000U * TLB_FLUSH_TIMEOUT_US;
    while (atomic_load_explicit(&g_tlb_pending, memory_order_acquire) != 0U) {
        if (hal_timer_read_counter() - begin > limit) {
            kernel_panic("a CPU did not flush its TLB; it may still use freed memory");
        }
        arch_cpu_relax();
    }
    atomic_store_explicit(&g_tlb_lock, 0U, memory_order_release);
    hal_irq_restore(irq_state);
}

static void tlb_join(void) {
    atomic_fetch_or_explicit(&g_tlb_cpus, 1ULL << hal_cpu_get_id(), memory_order_seq_cst);
    tlb_flush_local(0U, UINT64_MAX); /* changes made before this CPU was asked */
}

void secondary_entry_arch_late(void) {
    tlb_join();
}

/* --- Interrupts between CPUs --------------------------------------------- */

void hal_ipi_init_cpu_local(uint32_t cpu_id) {
    if (cpu_id == 0U) {
        tlb_join(); /* the others join when the boot CPU releases them */
    }
}

void hal_ipi_send(uint32_t target_cpu, hal_ipi_reason_t reason) {
    if (target_cpu >= hal_get_system_discovery()->topology.cpu_count) {
        return;
    }
    x86_apic_send(cpu_to_apic(target_cpu),
                  APIC_COMMAND_FIXED(X86_IPI_VECTOR_BASE + (uint32_t)reason));
}

void hal_ipi_broadcast(uint64_t mask, hal_ipi_reason_t reason) {
    for (uint32_t cpu = 0U; cpu < 64U; ++cpu) {
        if ((mask & (1ULL << cpu)) != 0U) {
            hal_ipi_send(cpu, reason);
        }
    }
}

bool hal_irq_is_ipi(uint32_t hwirq, hal_ipi_reason_t *reason) {
    if (hwirq < X86_IPI_VECTOR_BASE || hwirq >= X86_IPI_VECTOR_BASE + X86_IPI_VECTOR_COUNT) {
        return false;
    }
    *reason = (hal_ipi_reason_t)(hwirq - X86_IPI_VECTOR_BASE);
    if (*reason == HAL_IPI_TLB_SHOOTDOWN) {
        x86_tlb_serve_request();
    }
    return true;
}

void hal_send_ipi_payload(uint32_t target_core, uint64_t payload) {
    (void)payload; /* the command itself waits in the target's queue */
    hal_ipi_send(target_core, HAL_IPI_RESCHEDULE);
}
