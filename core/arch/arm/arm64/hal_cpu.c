#include "hal/hal.h"
#include "hal/hal_timer.h"
#include "secure_boot.h"

#include <stdint.h>
#include "trap.h"
#include "hal/hal_internal.h"
#include "hal/hal_ipi.h"

// ARM AArch64 Specific HAL Implementation

int hal_secure_boot_arch_check(const bharat_boot_policy_t *policy) {
  if (!policy) {
    return -1;
  }

  if (policy->security_level == BHARAT_BOOT_SECURITY_ENFORCED) {
#if !defined(BHARAT_PLATFORM_FDT)
    return -2;
#endif
  }

  return 0;
}

void hal_cpu_halt(void) {
  // Wait For Interrupt instruction
  __asm__ volatile("wfi");
}

void hal_cpu_reboot(void) {
  // Attempt system reset using PSCI
  __asm__ volatile("ldr x0, =0x84000009\n" // PSCI_SYSTEM_RESET
                   "hvc #0\n");
  while (1) {
    __asm__ volatile("wfi");
  }
}



bool hal_cpu_is_syscall(const void *trap_frame) {
    if (!trap_frame) return false;
    const trap_frame_t *tf = (const trap_frame_t *)trap_frame;
    if (tf->type != TRAP_TYPE_SYNC) return false;
    uint64_t ec = tf->cause >> 26;
    return (ec == 0x15); // SVC instruction in AArch64
}

bool hal_cpu_is_page_fault(const void *trap_frame) {
    if (!trap_frame) return false;
    const trap_frame_t *tf = (const trap_frame_t *)trap_frame;
    if (tf->type != TRAP_TYPE_SYNC) return false;
    uint64_t ec = tf->cause >> 26;
    return (ec == 0x24 || ec == 0x25); // Data/Instruction abort
}

bool hal_cpu_is_access_fault(const void *trap_frame) {
    (void)trap_frame;
    return false;
}

bool hal_cpu_is_fp_simd_fault(const void *trap_frame) {
    if (!trap_frame) return false;
    const trap_frame_t *tf = (const trap_frame_t *)trap_frame;
    if (tf->type != TRAP_TYPE_SYNC) return false;
    uint64_t ec = tf->cause >> 26;
    return (ec == 0x07); // FP/SIMD trap
}

trap_class_t hal_cpu_program_error(const void *trap_frame) {
    const trap_frame_t *tf = (const trap_frame_t *)trap_frame;
    if (!tf || tf->type != TRAP_TYPE_SYNC) return TRAP_CLASS_GENERAL_FAULT;
    switch (tf->cause >> 26) {
    case 0x00: /* unknown reason */
    case 0x0E: /* illegal execution state */
    case 0x18: return TRAP_CLASS_ILLEGAL_INSTR; /* a system register */
    case 0x22: /* PC */
    case 0x26: return TRAP_CLASS_ALIGNMENT; /* SP */
    case 0x24: /* data abort */
        return (tf->cause & 0x3FU) == 0x21U ? TRAP_CLASS_ALIGNMENT : TRAP_CLASS_GENERAL_FAULT;
    case 0x2C: return TRAP_CLASS_ARITHMETIC; /* floating point */
    case 0x30: case 0x32: case 0x34: /* debug, from a program */
    case 0x3C: return TRAP_CLASS_BREAKPOINT; /* BRK */
    default: return TRAP_CLASS_GENERAL_FAULT;
    }
}

uint32_t hal_interrupt_get_active_irq(uint64_t hw_cause) {
    (void)hw_cause;
    return hal_interrupt_acknowledge();
}

uint64_t hal_irq_timer_vector(void) {
    return 30U;
}

bh_fault_access_t hal_cpu_get_fault_access(const void *trap_frame) {
    if (!hal_cpu_is_page_fault(trap_frame)) return BH_FAULT_ACCESS_UNKNOWN;
    const uint64_t esr = ((const trap_frame_t *)trap_frame)->cause;
    /* WnR is also set for cache maintenance (CM), which only needs to read */
    const bool write = (esr & (1U << 6)) != 0U && (esr & (1U << 8)) == 0U;
    return write ? BH_FAULT_ACCESS_WRITE : BH_FAULT_ACCESS_READ;
}

uint64_t hal_cpu_get_fault_address(const void *trap_frame) {
    if (!trap_frame) return 0;
    const bh_arm64_raw_trap_frame_t *raw =
        (const bh_arm64_raw_trap_frame_t *)trap_frame;
    return (uint64_t)raw->fault_addr;
}

__attribute__((weak)) void hal_cpu_dump_trap_frame(const void *trap_frame) {
  if (!trap_frame) {
    return;
  }
  const trap_frame_t *tf = (const trap_frame_t *)trap_frame;
  hal_serial_write("\n--- ARM64 Trap Frame Dump ---\n");
  hal_serial_write("CAUSE (ESR): ");
  hal_serial_write_hex(tf->cause);
  hal_serial_write("\n");
  hal_serial_write("PC:          ");
  hal_serial_write_hex(tf->pc);
  hal_serial_write("\n");
  hal_serial_write("SP:          ");
  hal_serial_write_hex(tf->sp);
  hal_serial_write("\n");
  hal_serial_write("X0:          "); hal_serial_write_hex(tf->gpr[0]); hal_serial_write("\n");
  hal_serial_write("X1:          "); hal_serial_write_hex(tf->gpr[1]); hal_serial_write("\n");
  hal_serial_write("X2:          "); hal_serial_write_hex(tf->gpr[2]); hal_serial_write("\n");
  hal_serial_write("X3:          "); hal_serial_write_hex(tf->gpr[3]); hal_serial_write("\n");
  hal_serial_write("X4:          "); hal_serial_write_hex(tf->gpr[4]); hal_serial_write("\n");
  hal_serial_write("X5:          "); hal_serial_write_hex(tf->gpr[5]); hal_serial_write("\n");
  hal_serial_write("X6:          "); hal_serial_write_hex(tf->gpr[6]); hal_serial_write("\n");
  hal_serial_write("X7:          "); hal_serial_write_hex(tf->gpr[7]); hal_serial_write("\n");
  hal_serial_write("-----------------------------\n");
}

void hal_cpu_dump_state(void) {
  uint64_t far_el1, esr_el1, elr_el1, spsr_el1, x29, sp;
  __asm__ volatile("mrs %0, far_el1" : "=r"(far_el1));
  __asm__ volatile("mrs %0, esr_el1" : "=r"(esr_el1));
  __asm__ volatile("mrs %0, elr_el1" : "=r"(elr_el1));
  __asm__ volatile("mrs %0, spsr_el1" : "=r"(spsr_el1));
  __asm__ volatile("mov %0, x29" : "=r"(x29));
  __asm__ volatile("mov %0, sp" : "=r"(sp));

  hal_serial_write("\n--- ARM64 CPU State Dump ---\n");
  hal_serial_write("FAR_EL1: ");
  hal_serial_write_hex(far_el1);
  hal_serial_write("\n");
  hal_serial_write("ESR_EL1: ");
  hal_serial_write_hex(esr_el1);
  hal_serial_write("\n");
  hal_serial_write("ELR_EL1: ");
  hal_serial_write_hex(elr_el1);
  hal_serial_write("\n");
  hal_serial_write("SPSR_EL1: ");
  hal_serial_write_hex(spsr_el1);
  hal_serial_write("\n");
  hal_serial_write("FP (x29): ");
  hal_serial_write_hex(x29);
  hal_serial_write("\n");
  hal_serial_write("SP: ");
  hal_serial_write_hex(sp);
  hal_serial_write("\n");

  hal_serial_write("\nStack Trace (Frame Pointers):\n");
  uint64_t current_fp = x29;
  int depth = 0;
  while (current_fp != 0 && current_fp >= 0x1000 && depth < 10) {
    // Safety check: ARM64 frame pointers MUST be 16-byte or at least 8-byte
    // aligned depending on the compiler, but definitely NOT unaligned.
    if ((current_fp & 0x7) != 0) {
      hal_serial_write("  [!] Unaligned frame pointer: ");
      hal_serial_write_hex(current_fp);
      hal_serial_write("\n");
      break;
    }

    uint64_t *frame = (uint64_t *)current_fp;
    uint64_t next_fp = frame[0];
    uint64_t ret_addr = frame[1];

    hal_serial_write("  [");
    char depth_str[2] = {(char)('0' + depth), '\0'};
    hal_serial_write(depth_str);
    hal_serial_write("] pc=");
    hal_serial_write_hex(ret_addr);
    hal_serial_write(" fp=");
    hal_serial_write_hex(next_fp);
    hal_serial_write("\n");

    if (next_fp <= current_fp) {
      break; // Stop if frame pointer is not strictly increasing (AArch64 stacks
             // grow down, FP points higher)
    }
    current_fp = next_fp;
    depth++;
  }
  hal_serial_write("-----------------------------\n");
}

void hal_cpu_enable_interrupts(void) {
  // Enable IRQ and FIQ
  __asm__ volatile("msr daifclr, #3");
}

void hal_cpu_disable_interrupts(void) {
  // Disable IRQ and FIQ
  __asm__ volatile("msr daifset, #3");
}

hal_irq_state_t hal_irq_save_disable(void) {
  hal_irq_state_t state;
  __asm__ volatile("mrs %0, daif\n\tmsr daifset, #3" : "=r"(state) :: "memory");
  return state;
}
void hal_irq_restore(hal_irq_state_t state) {
  __asm__ volatile("msr daif, %0" :: "r"(state) : "memory");
}

void hal_send_ipi_payload(uint32_t target_core, uint64_t payload) {
  // An SGI carries no data; the receiver drains its scheduler command ring
  (void)payload;
  hal_ipi_send(target_core, HAL_IPI_RESCHEDULE);
}

// --- Trap / Interrupt Handling ---



extern void vector_table_el1(void); // Defined in trap_entry.S

void hal_init(void) {
  // Set Vector Base Address Register (VBAR_EL1)
  __asm__ volatile("msr vbar_el1, %0\n\tisb" : : "r"((uint64_t)&vector_table_el1) : "memory");

  // Configure MMU (TCR_EL1, MAIR_EL1)
  hal_serial_init();
  arch_discover_hw_caps();
}

void hal_tlb_flush(unsigned long long vaddr) {
  __asm__ volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb"
                   ::"r"((vaddr >> 12) & ((1ULL << 44) - 1U))
                   : "memory");
}

static uint64_t g_timer_interval;

int hal_timer_source_init(uint32_t tick_hz) {
  if (tick_hz == 0U)
    return -1;

  uint64_t freq;
  __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));

  if (freq == 0)
    return -1;

  g_timer_interval = freq / tick_hz;

  // Set timer value
  __asm__ volatile("msr cntp_tval_el0, %0" : : "r"(g_timer_interval));

  // Enable timer and unmask interrupt
  // cntp_ctl_el0: bit 0 = ENABLE, bit 1 = IMASK (0 means unmasked)
  uint64_t ctl = 1;
  __asm__ volatile("msr cntp_ctl_el0, %0\n\tisb" : : "r"(ctl));

  return hal_interrupt_route((uint32_t)hal_irq_timer_vector(), 0);
}

int hal_timer_tick_start(uint32_t tick_hz) {
  return hal_timer_source_init(tick_hz);
}

void hal_timer_isr(void) {
  // The countdown goes on below zero, so it tells how late this is. Writing to it re-arms the
  // timer and clears the interrupt condition.
  uint64_t left;
  __asm__ volatile("mrs %0, cntp_tval_el0" : "=r"(left));
  uint32_t late = (int32_t)(uint32_t)left < 0 ? 0U - (uint32_t)left : 0U;
  uint64_t next = hal_timer_next_tick((uint32_t)g_timer_interval, late);
  __asm__ volatile("msr cntp_tval_el0, %0" : : "r"(next));

  hal_timer_tick();
}

uint32_t hal_cpu_get_id(void) {
  uint64_t mpidr;
  __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
  return (uint32_t)(mpidr & 0xFF);
}

void hal_core_notify(uint32_t target_core, uint64_t payload_or_reason) {
  hal_send_ipi_payload(target_core, payload_or_reason);
}

void hal_core_wait_event(void) {
  __asm__ volatile("wfe" : : : "memory");
}

void hal_core_poll_event(void) {
  // Polling check logic can be added here
}

void hal_cpu_write_back_code(const void *start, size_t size) {
  uint64_t ctr;
  __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
  uintptr_t line = (uintptr_t)4U << ((ctr >> 16) & 0xFU);
  uintptr_t end = (uintptr_t)start + size;
  for (uintptr_t addr = (uintptr_t)start & ~(line - 1U); addr < end; addr += line) {
    __asm__ volatile("dc cvau, %0" :: "r"(addr) : "memory");
  }
}

void hal_cpu_publish_code(bool in_use) {
  (void)in_use; /* this reaches the caches of all CPUs */
  __asm__ volatile("dsb ish\n ic ialluis\n dsb ish\n isb" ::: "memory");
}
