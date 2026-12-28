#include "smp.h"
#include "arch/cpu_relax.h"
#include "bharat/cpu_local.h"
#include "hal/hal_timer.h"
#include "sched/ai_sched.h"
#include "hal/hal.h"
#include "console/console_core.h"
#include "secure_boot.h"
#include "arch/x86_segments.h"

#include <stdint.h>
#include "bharat_config.h"
#include "trap.h"
#include "sched/sched.h"
#include "hal/hal_internal.h"

int hal_secure_boot_arch_check(const bharat_boot_policy_t *policy) {
  if (!policy) {
    return -1;
  }

  if (policy->security_level == BHARAT_BOOT_SECURITY_ENFORCED) {
#if !defined(BHARAT_PLATFORM_ACPI)
    return -2;
#endif
  }

  return 0;
}

void hal_core_notify(uint32_t target_core, uint64_t payload_or_reason) {
  hal_send_ipi_payload(target_core, payload_or_reason);
}

void hal_core_wait_event(void) {
  __asm__ volatile("hlt" : : : "memory");
}

void hal_core_poll_event(void) {
  __asm__ volatile("pause" : : : "memory");
}

// x86_64 Specific HAL Implementation

static void hal_cpu_pmc_init(void);

static inline void x86_outb(uint16_t port, uint8_t value) {
  __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline void x86_wrmsr(uint32_t msr, uint64_t value) {
  uint32_t low = (uint32_t)value;
  uint32_t high = (uint32_t)(value >> 32);
  __asm__ volatile("wrmsr" : : "c"(msr), "a"(low), "d"(high));
}

inline uint64_t x86_rdpmc(uint32_t counter) {
  uint32_t low, high;
  __asm__ volatile("rdpmc" : "=a"(low), "=d"(high) : "c"(counter));
  return ((uint64_t)high << 32) | low;
}

void hal_cpu_halt(void) {
  /* Unlike on other architectures, HLT with interrupts off never wakes up. */
  uint64_t flags;
  __asm__ volatile("pushfq; popq %0" : "=r"(flags));
  if ((flags & (1UL << 9)) == 0U) {
    arch_cpu_relax();
    return;
  }
  __asm__ volatile("hlt");
}

void hal_cpu_wait_for_interrupt(void) {
  /* STI takes effect after the next instruction, so nothing can arrive before HLT. */
  __asm__ volatile("sti; hlt" ::: "memory");
}

void hal_cpu_reboot(void) {
  // Attempt a reboot using 8042 keyboard controller
  x86_outb(0x64, 0xFE);
  while (1) {
    __asm__ volatile("hlt");
  }
}



bool hal_cpu_is_syscall(const void *trap_frame) {
    if (!trap_frame) return false;
    const trap_frame_t *tf = (const trap_frame_t *)trap_frame;
    return (tf->cause == 0x80U); // x86_64 uses INT 0x80 for legacy or custom
}

bool hal_cpu_is_page_fault(const void *trap_frame) {
    if (!trap_frame) return false;
    const trap_frame_t *tf = (const trap_frame_t *)trap_frame;
    return (tf->cause == 14); // #PF
}

bool hal_cpu_is_access_fault(const void *trap_frame) {
    (void)trap_frame;
    return false;
}

bool hal_cpu_is_fp_simd_fault(const void *trap_frame) {
    if (!trap_frame) return false;
    const trap_frame_t *tf = (const trap_frame_t *)trap_frame;
    return (tf->cause == 7 || tf->cause == 16 || tf->cause == 19); // #NM, #MF, #XF
}

trap_class_t hal_cpu_program_error(const void *trap_frame) {
    if (!trap_frame) return TRAP_CLASS_GENERAL_FAULT;
    switch (((const trap_frame_t *)trap_frame)->cause) {
    case 0: case 16: case 19: return TRAP_CLASS_ARITHMETIC; // #DE, #MF, #XF
    case 1: case 3: return TRAP_CLASS_BREAKPOINT; // #DB, #BP
    case 6: return TRAP_CLASS_ILLEGAL_INSTR; // #UD
    case 17: return TRAP_CLASS_ALIGNMENT; // #AC
    default: return TRAP_CLASS_GENERAL_FAULT;
    }
}

uint32_t hal_interrupt_get_active_irq(uint64_t hw_cause) {
    return (uint32_t)hw_cause;
}

uint64_t hal_irq_timer_vector(void) {
    return 32U;
}

bh_fault_access_t hal_cpu_get_fault_access(const void *trap_frame) {
    if (!hal_cpu_is_page_fault(trap_frame)) return BH_FAULT_ACCESS_UNKNOWN;
    const uint64_t error = ((const bh_x86_64_raw_trap_frame_t *)trap_frame)->error_code;
    if ((error & (1U << 4)) != 0U) return BH_FAULT_ACCESS_EXECUTE;
    return (error & (1U << 1)) != 0U ? BH_FAULT_ACCESS_WRITE : BH_FAULT_ACCESS_READ;
}

uint64_t hal_cpu_get_fault_address(const void *trap_frame) {
    if (!trap_frame) return 0;
    return ((const bh_x86_64_raw_trap_frame_t *)trap_frame)->fault_addr;
}



__attribute__((weak)) void hal_cpu_dump_trap_frame(const void *trap_frame) {
    if (!trap_frame) {
        return;
    }
    const bh_x86_64_raw_trap_frame_t *xtf =
        (const bh_x86_64_raw_trap_frame_t *)trap_frame;
    const trap_frame_t *tf = &xtf->base;

    bh_thread_t *t = sched_current_thread();

    hal_serial_write("\n--- x86_64 Trap Frame Dump ---\n");

    hal_serial_write("vector: "); hal_serial_write_hex(tf->cause); hal_serial_write("\n");
    hal_serial_write("error_code: "); hal_serial_write_hex(xtf->error_code); hal_serial_write("\n");
    hal_serial_write("rip: "); hal_serial_write_hex(tf->pc); hal_serial_write("\n");

    // In our trap_entry.S, CS and RFLAGS are pushed by hardware, we don't have them in base trap_frame_t directly unless we read them from the stack...
    // Wait, the trap_frame_t struct has them in gpr? No. trap_frame_t has status (RFLAGS).
    // What about CS? We don't have CS in generic trap_frame_t!
    // But let's check trap_entry.S to see where it saves CS and SS.
    // [rsp+336] = CS, [rsp+360] = SS. Wait, are they preserved?
    // trap_entry.S does NOT save CS or SS in trap_frame_t explicitly if there's no field.
    // Let me check trap.h for trap_frame_t.
    // I can just print the fields we have in x86_trap_frame_t.

    hal_serial_write("rflags: "); hal_serial_write_hex(tf->status); hal_serial_write("\n");
    hal_serial_write("rsp: "); hal_serial_write_hex(tf->sp); hal_serial_write("\n");
    hal_serial_write("cr2: "); hal_serial_write_hex(xtf->fault_addr); hal_serial_write("\n");
    hal_serial_write("from_user: "); hal_serial_write_hex(tf->from_user); hal_serial_write("\n");
    hal_serial_write("pid: "); hal_serial_write_hex(t ? t->process_id : 0); hal_serial_write("\n");
    hal_serial_write("tid: "); hal_serial_write_hex(t ? t->thread_id : 0); hal_serial_write("\n");
    hal_serial_write("cpu: "); hal_serial_write_hex(hal_cpu_get_id()); hal_serial_write("\n");

    uint64_t cr3_val;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3_val));
    hal_serial_write("cr3: "); hal_serial_write_hex(cr3_val); hal_serial_write("\n");
    hal_serial_write("active_aspace_id: "); hal_serial_write_hex(t && t->process ? t->process->process_id : 0); hal_serial_write("\n");

    if (tf->cause == 14) {
        hal_serial_write("PAGE FAULT DECODE:\n");
        uint64_t e = xtf->error_code;
        hal_serial_write("  P: "); hal_serial_write_hex(e & 1); hal_serial_write("\n");
        hal_serial_write("  W/R: "); hal_serial_write_hex((e >> 1) & 1); hal_serial_write("\n");
        hal_serial_write("  U/S: "); hal_serial_write_hex((e >> 2) & 1); hal_serial_write("\n");
        hal_serial_write("  RSVD: "); hal_serial_write_hex((e >> 3) & 1); hal_serial_write("\n");
        hal_serial_write("  I/D: "); hal_serial_write_hex((e >> 4) & 1); hal_serial_write("\n");
    }

    hal_serial_write("------------------------------\n");
}


void hal_cpu_dump_state(void) {
  uint64_t cr2, cr3, rbp, rsp;
  __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
  __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
  __asm__ volatile("mov %%rbp, %0" : "=r"(rbp));
  __asm__ volatile("mov %%rsp, %0" : "=r"(rsp));

  hal_serial_write("\n--- x86_64 CPU State Dump ---\n");
  hal_serial_write("CR2: ");
  hal_serial_write_hex(cr2);
  hal_serial_write("\n");
  hal_serial_write("CR3: ");
  hal_serial_write_hex(cr3);
  hal_serial_write("\n");
  hal_serial_write("RSP: ");
  hal_serial_write_hex(rsp);
  hal_serial_write("\n");
  hal_serial_write("RBP: ");
  hal_serial_write_hex(rbp);
  hal_serial_write("\n");

  hal_serial_write("\nStack Trace (Frame Pointers):\n");
  uint64_t current_rbp = rbp;
  int depth = 0;
  while (current_rbp != 0 && current_rbp >= 0x1000 && depth < 10) {
    uint64_t *frame = (uint64_t *)current_rbp;
    uint64_t next_rbp = frame[0];
    uint64_t ret_addr = frame[1];

    hal_serial_write("  [");
    char depth_str[2] = {(char)('0' + depth), '\0'};
    hal_serial_write(depth_str);
    hal_serial_write("] pc=");
    hal_serial_write_hex(ret_addr);
    hal_serial_write(" fp=");
    hal_serial_write_hex(next_rbp);
    hal_serial_write("\n");

    if (next_rbp <= current_rbp) {
      break; // Stop if frame pointer is not strictly increasing
    }
    current_rbp = next_rbp;
    depth++;
  }
  hal_serial_write("-----------------------------\n");
}

void hal_cpu_enable_interrupts(void) { __asm__ volatile("sti"); }

void hal_cpu_disable_interrupts(void) { __asm__ volatile("cli"); }

hal_irq_state_t hal_irq_save_disable(void) {
  hal_irq_state_t state;
  __asm__ volatile("pushfq; popq %0; cli" : "=r"(state) :: "memory");
  return state;
}
void hal_irq_restore(hal_irq_state_t state) {
  if ((state & (1UL << 9)) != 0U) __asm__ volatile("sti" ::: "memory");
  else __asm__ volatile("cli" ::: "memory");
}

// --- IDT / TSS Definitions ---

struct tss_entry_struct {
  uint32_t reserved0;
  uint64_t rsp0;
  uint64_t rsp1;
  uint64_t rsp2;
  uint64_t reserved1;
  uint64_t ist1;
  uint64_t ist2;
  uint64_t ist3;
  uint64_t ist4;
  uint64_t ist5;
  uint64_t ist6;
  uint64_t ist7;
  uint64_t reserved2;
  uint16_t reserved3;
  uint16_t iopb_offset;
} __attribute__((packed));

typedef struct tss_entry_struct tss_entry_t;

static tss_entry_t g_tss[MAX_SUPPORTED_CORES] = {0};
static uint8_t g_emergency_stacks[MAX_SUPPORTED_CORES][4096]
    __attribute__((aligned(16)));

extern uint8_t g_per_core_stacks[][16384];

struct idt_entry {
  uint16_t isr_low;
  uint16_t kernel_cs;
  uint8_t ist;
  uint8_t attributes;
  uint16_t isr_mid;
  uint32_t isr_high;
  uint32_t reserved;
} __attribute__((packed));

struct idtr {
  uint16_t limit;
  uint64_t base;
} __attribute__((packed));

static struct idt_entry idt[256];
static struct idtr idtr;

static void idt_set_descriptor(uint8_t vector, void *isr, uint8_t flags) {
  struct idt_entry *descriptor = &idt[vector];
  descriptor->isr_low = (uint64_t)isr & 0xFFFF;
  descriptor->kernel_cs = X86_KERNEL_CS; // Assuming X86_KERNEL_CS is kernel code segment
  descriptor->ist = 0;
  descriptor->attributes = flags;
  descriptor->isr_mid = ((uint64_t)isr >> 16) & 0xFFFF;
  descriptor->isr_high = ((uint64_t)isr >> 32) & 0xFFFFFFFF;
  descriptor->reserved = 0;
}

void isr0(void);
void isr1(void);
void isr2(void);
void isr3(void);
void isr4(void);
void isr5(void);
void isr6(void);
void isr7(void);
void isr8(void);
void isr9(void);
void isr10(void);
void isr11(void);
void isr12(void);
void isr13(void);
void isr14(void);
void isr15(void);
void isr16(void);
void isr17(void);
void isr18(void);
void isr19(void);
void isr20(void);
void isr21(void);
void isr22(void);
void isr23(void);
void isr24(void);
void isr25(void);
void isr26(void);
void isr27(void);
void isr28(void);
void isr29(void);
void isr30(void);
void isr31(void);
void isr32(void);
void isr128(void);

void isr48(void);
void isr49(void);
void isr50(void);
void isr51(void);
void isr52(void);
void isr53(void);
void isr54(void);
void isr55(void);
void isr200(void);
void isr201(void);
void isr202(void);
void isr203(void);
void isr204(void);
void isr205(void);
void isr_ignore(void);

void hal_timer_isr(void) {
  hal_timer_tick();
}

// --- APIC Definitions ---
#define APIC_BASE 0xFEE00000
#define APIC_SIVR 0xFEE000F0

// --- IOAPIC Definitions ---
#define IOAPIC_BASE 0xFEC00000
#define IOAPIC_REG_SEL (IOAPIC_BASE + 0x00)
#define IOAPIC_REG_WIN (IOAPIC_BASE + 0x10)

static inline void ioapic_write(uint8_t offset, uint32_t val) {
  *(volatile uint32_t *)IOAPIC_REG_SEL = offset;
  *(volatile uint32_t *)IOAPIC_REG_WIN = val;
}

// --- GDT Definitions (TSS requires it) ---
#define X86_GDT_KERNEL_CODE_INDEX 1
#define X86_GDT_KERNEL_DATA_INDEX 2
#define X86_GDT_USER_DATA_INDEX 3
#define X86_GDT_USER_CODE_INDEX 4
#define X86_GDT_TSS_INDEX 5

#define X86_GDT_ACCESS_KERNEL_CODE 0x9AU
#define X86_GDT_ACCESS_KERNEL_DATA 0x92U
#define X86_GDT_ACCESS_USER_DATA 0xF2U
#define X86_GDT_ACCESS_USER_CODE 0xFAU
#define X86_GDT_ACCESS_TSS_AVAILABLE 0x89U

#define X86_GDT_GRANULARITY_CODE64 0xAU
#define X86_GDT_GRANULARITY_DATA 0xCU

#define X86_GDT_TSS_SELECTOR (X86_GDT_TSS_INDEX << 3)

/* One table for each CPU, because the TSS descriptor differs. */
static uint64_t g_gdt[MAX_SUPPORTED_CORES][8];
static void gdt_set_descriptor(uint64_t *gdt, int index, uint64_t base, uint32_t limit,
                               uint8_t access, uint8_t gran) {
  if (index < 0 || index >= 8)
    return;
  gdt[index] =
      (limit & 0xFFFFULL) | ((base & 0xFFFFFFULL) << 16) |
      ((uint64_t)access << 40) | (((uint64_t)limit & 0xF0000ULL) << 32) |
      (((uint64_t)gran & 0xFULL) << 52) | ((base & 0xFF000000ULL) << 32);
}

static void gdt_set_system_descriptor(uint64_t *gdt, int index, uint64_t base, uint32_t limit,
                                      uint8_t access) {
  if (index < 0 || index >= 7)
    return; // Takes 2 slots (16 bytes)
  gdt[index] = (limit & 0xFFFFULL) | ((base & 0xFFFFFFULL) << 16) |
                 ((uint64_t)access << 40) |
                 (((uint64_t)limit & 0xF0000ULL) << 32) |
                 ((base & 0xFF000000ULL) << 32);
  gdt[index + 1] = (base >> 32);
}


static void gdt_and_tss_init(uint32_t cpu_id) {
  uint64_t *gdt = g_gdt[cpu_id];
  gdt[0] = 0;
  gdt_set_descriptor(gdt, X86_GDT_KERNEL_CODE_INDEX, 0, 0xFFFFFU,
                     X86_GDT_ACCESS_KERNEL_CODE,
                     X86_GDT_GRANULARITY_CODE64);
  gdt_set_descriptor(gdt, X86_GDT_KERNEL_DATA_INDEX, 0, 0xFFFFFU,
                     X86_GDT_ACCESS_KERNEL_DATA, X86_GDT_GRANULARITY_DATA);
  gdt_set_descriptor(gdt, X86_GDT_USER_DATA_INDEX, 0, 0xFFFFFU,
                     X86_GDT_ACCESS_USER_DATA, X86_GDT_GRANULARITY_DATA);
  gdt_set_descriptor(gdt, X86_GDT_USER_CODE_INDEX, 0, 0xFFFFFU,
                     X86_GDT_ACCESS_USER_CODE, X86_GDT_GRANULARITY_CODE64);

  tss_entry_t *tss = &g_tss[cpu_id];
  tss->rsp0 = (uint64_t)g_per_core_stacks[cpu_id] + 16384;
  tss->ist1 = (uint64_t)g_emergency_stacks[cpu_id] + 4096;
  tss->iopb_offset = sizeof(tss_entry_t);
  gdt_set_system_descriptor(gdt, X86_GDT_TSS_INDEX, (uint64_t)tss,
                            sizeof(tss_entry_t) - 1,
                            X86_GDT_ACCESS_TSS_AVAILABLE);

  struct idtr gdtr = {.limit = sizeof(g_gdt[0]) - 1, .base = (uint64_t)gdt};
  __asm__ volatile("lgdt %0" : : "m"(gdtr));
  __asm__ volatile("ltr %w0" : : "r"(X86_GDT_TSS_SELECTOR));
}

/* context_switch.S calls this with interrupts off: an interrupt from user mode
 * must save its state on the stack of the thread it interrupts, or a second one
 * after a thread switch would overwrite it. */
void x86_set_interrupt_stack(void) {
  const cpu_local_t *local = this_cpu();
  g_tss[local->cpu_id].rsp0 = local->kernel_stack;
}

#define CPUID_1_ECX_XSAVE (1U << 26)
#define CPUID_1_ECX_AVX (1U << 28)
#define CR4_OSXSAVE (1ULL << 18)
#define XCR0_X87_SSE_AVX 0x7U

/* Programs may use AVX once the CPU has this set. context_switch.S then saves these
 * registers with XSAVE, which arch_ext_state_boot_init() selects. AVX-512 and the rest
 * stay off: the area of a thread has no room for them. */
static void avx_init(void) {
  uint32_t eax = 1U, ebx, ecx = 0U, edx;
  __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
  if ((ecx & CPUID_1_ECX_XSAVE) == 0U || (ecx & CPUID_1_ECX_AVX) == 0U) return;

  uint64_t cr4;
  __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
  __asm__ volatile("mov %0, %%cr4" : : "r"(cr4 | CR4_OSXSAVE));
  __asm__ volatile("xsetbv" : : "c"(0U), "a"(XCR0_X87_SSE_AVX), "d"(0U));
}

static void control_registers_init(void) {
  uint64_t cr0, cr4;
  __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
  cr0 &= ~(1ULL << 2);
  cr0 |= (1ULL << 1);
  __asm__ volatile("mov %0, %%cr0" : : "r"(cr0));

  __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
  cr4 |= (1ULL << 9);
  cr4 |= (1ULL << 10);
  __asm__ volatile("mov %0, %%cr4" : : "r"(cr4));
  avx_init();
}

void x86_cpu_tables_init(uint32_t cpu_id) {
  gdt_and_tss_init(cpu_id);
  control_registers_init();
  hal_cpu_pmc_init();
  __asm__ volatile("lidt %0" : : "m"(idtr));
}

void hal_init(void) {
  hal_serial_init();
  arch_discover_hw_caps();
  console_write_raw("H0\n", 3);
  // g_x86_64_serial_backend removed. Boot UART is used via early_console abstraction.

  // Mask legacy PIC to avoid conflicts with exceptions (especially INT 8/Double Fault)
  hal_interrupt_controller_init();

  console_write_raw("H3\n", 3);

  for (int i = 0; i < 256; i++) {
    idt_set_descriptor(i, isr_ignore, 0x8E);
  }

  idt_set_descriptor(0, isr0, 0x8E);
  idt_set_descriptor(1, isr1, 0x8E);
  idt_set_descriptor(2, isr2, 0x8E);
  idt_set_descriptor(3, isr3, 0x8E);
  idt_set_descriptor(4, isr4, 0x8E);
  idt_set_descriptor(5, isr5, 0x8E);
  idt_set_descriptor(6, isr6, 0x8E);
  idt_set_descriptor(7, isr7, 0x8E);
  idt_set_descriptor(8, isr8, 0x8E);
  idt[8].ist = 1;

  idt_set_descriptor(9, isr9, 0x8E);
  idt_set_descriptor(10, isr10, 0x8E);
  idt_set_descriptor(11, isr11, 0x8E);
  idt_set_descriptor(12, isr12, 0x8E);
  idt_set_descriptor(13, isr13, 0x8E);
  idt_set_descriptor(14, isr14, 0x8E);
  /* A page fault stays on the thread's own stack, because its handler may switch
   * threads. One on a bad stack becomes a double fault, which has a safe stack. */
  idt_set_descriptor(15, isr15, 0x8E);
  idt_set_descriptor(16, isr16, 0x8E);
  idt_set_descriptor(17, isr17, 0x8E);
  idt_set_descriptor(18, isr18, 0x8E);
  idt_set_descriptor(19, isr19, 0x8E);
  idt_set_descriptor(20, isr20, 0x8E);
  idt_set_descriptor(21, isr21, 0x8E);
  idt_set_descriptor(22, isr22, 0x8E);
  idt_set_descriptor(23, isr23, 0x8E);
  idt_set_descriptor(24, isr24, 0x8E);
  idt_set_descriptor(25, isr25, 0x8E);
  idt_set_descriptor(26, isr26, 0x8E);
  idt_set_descriptor(27, isr27, 0x8E);
  idt_set_descriptor(28, isr28, 0x8E);
  idt_set_descriptor(29, isr29, 0x8E);
  idt_set_descriptor(30, isr30, 0x8E);
  idt_set_descriptor(31, isr31, 0x8E);
  idt_set_descriptor(32, isr32, 0x8E);

  console_write_raw("H4\n", 3);

  idt_set_descriptor(128, isr128, 0xEE);

  void (*const ipi_entry[X86_IPI_VECTOR_COUNT])(void) = {isr200, isr201, isr202,
                                                         isr203, isr204, isr205};
  for (uint32_t i = 0; i < X86_IPI_VECTOR_COUNT; i++) {
    idt_set_descriptor((uint8_t)(X86_IPI_VECTOR_BASE + i), ipi_entry[i], 0x8E);
  }

  void (*const device_entry[X86_DEVICE_VECTOR_COUNT])(void) = {isr48, isr49, isr50, isr51,
                                                               isr52, isr53, isr54, isr55};
  for (uint32_t i = 0; i < X86_DEVICE_VECTOR_COUNT; i++) {
    idt_set_descriptor((uint8_t)(X86_DEVICE_VECTOR_BASE + i), device_entry[i], 0x8E);
  }

  idtr.base = (uint64_t)&idt[0];
  idtr.limit = (uint16_t)sizeof(struct idt_entry) * 256 - 1;

  console_write_raw("H6\n", 3);
  x86_cpu_tables_init(0U);
  console_write_raw("H7\n", 3);
}

void hal_tlb_flush(unsigned long long vaddr) {
  __asm__ volatile("invlpg (%0)" ::"r"(vaddr) : "memory");
}

int hal_interrupt_controller_init(void) {
  // Enable local APIC (set Spurious Interrupt Vector Register)
  volatile uint32_t *apic_sivr = (volatile uint32_t *)APIC_SIVR;
  *apic_sivr = 0x1FF; // Enable APIC and set spurious vector to 0xFF

  // Disable 8259 PICs to ensure only APIC is used
  x86_outb(0xA1, 0xFF);
  x86_outb(0x21, 0xFF);

  return 0;
}

int hal_interrupt_route(uint32_t irq, uint32_t target_core) {
  if (irq > 23)
    return -1; // Assuming standard 24-pin IOAPIC

  // Route IRQ to vector (irq + 32) on target core
  uint8_t vector = (uint8_t)(irq + 32);

  // REDTBL offset starts at 0x10. Each entry is 64 bits (2 * 32-bit registers)
  uint8_t ioapic_reg = 0x10 + (uint8_t)(irq * 2);

  // Lower 32 bits: vector, fixed delivery, unmasked
  uint32_t low = vector;
  // Upper 32 bits: target APIC ID
  uint32_t high = target_core << 24;

  ioapic_write(ioapic_reg, low);
  ioapic_write(ioapic_reg + 1, high);

  return 0;
}

uint32_t hal_interrupt_acknowledge(void) {
  // x86_64 uses IDT vectors; ack is usually handled by the ISR reading APIC.
  return 0;
}

void hal_interrupt_end_of_interrupt(uint32_t irq) {
  (void)irq;
  // APIC EOI is usually handled in the ISR directly.
}

uint32_t hal_cpu_get_id(void) {
  uint32_t cpu_id;
  __asm__ volatile("movl %%gs:%c1, %0"
                   : "=r"(cpu_id)
                   : "i"(X86_CPU_LOCAL_ID_OFFSET));
  return cpu_id;
}

uint32_t x86_apic_id(void) {
  uint32_t eax = 1U, ebx, ecx, edx;
  __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx));
  return ebx >> 24;
}

#define SCHED_MAX_THREADS 64U

#define MSR_IA32_PERFEVTSEL1 0x187
#define MSR_IA32_PERF_GLOBAL_CTRL 0x38F
#define ARCH_EVENT_INST_RETIRED 0xC0

static void hal_cpu_pmc_init(void) {
  uint32_t eax, ebx, ecx, edx;
  // CPUID leaf 0xA: Architectural Performance Monitoring
  __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0xA));
  uint8_t version_id = eax & 0xFF;

  if (version_id == 0) {
      return; // PMU not supported (e.g., QEMU TCG)
  }

  // Program PMC1 to count Instructions Retired (Event 0xC0, Umask 0x00)
  // Bit 16: USR, Bit 17: OS, Bit 22: EN
  uint64_t evtsel =
      ARCH_EVENT_INST_RETIRED | (1ULL << 16) | (1ULL << 17) | (1ULL << 22);
  x86_wrmsr(MSR_IA32_PERFEVTSEL1, evtsel);

  // Enable PMC1 in GLOBAL_CTRL (Bit 1)
  x86_wrmsr(MSR_IA32_PERF_GLOBAL_CTRL, (1ULL << 1));
}

typedef struct {
  uint64_t last_cycles;
  uint64_t last_instr;
} pmc_state_t;

static pmc_state_t g_pmc_state[SCHED_MAX_THREADS] = {0};

int ai_sched_arch_sample_pmc(uint32_t thread_id, ai_pmc_sample_t *out_sample) {
  if (!out_sample) {
    return -1;
  }

  if (thread_id >= SCHED_MAX_THREADS) {
    return -1;
  }

  uint64_t cycles = 0;

  // Read rdtsc
  uint32_t low, high;
  __asm__ volatile("rdtsc" : "=a"(low), "=d"(high));
  cycles = ((uint64_t)high << 32) | low;

  // uint64_t instr = x86_rdpmc(1);
  uint64_t instr = 0; // Temporarily disable to avoid QEMU #GP

  uint64_t cycles_delta = cycles - g_pmc_state[thread_id].last_cycles;
  uint64_t instr_delta = 0;

  out_sample->available = 1U;
  out_sample->cycles_delta = cycles_delta;
  out_sample->instructions_delta = instr_delta;

  g_pmc_state[thread_id].last_cycles = cycles;
  g_pmc_state[thread_id].last_instr = instr;

  return 0;
}

/* The hardware keeps instruction caches coherent */
void hal_cpu_write_back_code(const void *start, size_t size) {
  (void)start;
  (void)size;
}

void hal_cpu_publish_code(bool in_use) { (void)in_use; }
