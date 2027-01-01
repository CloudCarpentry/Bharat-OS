#ifndef BHARAT_HAL_H
#define BHARAT_HAL_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "hal/hal_cpu.h"
#include "trap_types.h"


/* Hardware Abstraction Layer Base Definitions */

// CPU operations that must be implemented by each target architecture
void hal_cpu_halt(void);

/* Call with interrupts off. Sleeps until one is pending, also if it arrived just before,
 * and returns with interrupts on. */
void hal_cpu_wait_for_interrupt(void);

/* After writing instructions to memory, call the first function for each piece and then the
 * second one once, before any CPU runs them. in_use: a program already runs there, maybe on
 * several CPUs. Otherwise a CPU whose instruction cache cannot be reached from here refreshes
 * it when it loads the program's protection state. */
void hal_cpu_write_back_code(const void *start, size_t size);
void hal_cpu_publish_code(bool in_use);
void hal_cpu_reboot(void);
void hal_cpu_dump_state(void);
void hal_cpu_dump_trap_frame(const void *trap_frame);
void hal_cpu_enable_interrupts(void);
void hal_cpu_disable_interrupts(void);
void hal_init(void);

// Get the fault address for the active synchronous exception
uint64_t hal_cpu_get_fault_address(const void *trap_frame);

/* What the program did when the fault happened. Like the address, it is only valid until
 * the next fault on this CPU. */
bh_fault_access_t hal_cpu_get_fault_access(const void *trap_frame);

// Exception classification
bool hal_cpu_is_syscall(const void *trap_frame);
bool hal_cpu_is_page_fault(const void *trap_frame);
bool hal_cpu_is_access_fault(const void *trap_frame);
bool hal_cpu_is_fp_simd_fault(const void *trap_frame);
/* An error of the program that has nothing to do with the right to use memory:
 * TRAP_CLASS_ILLEGAL_INSTR, _ARITHMETIC, _ALIGNMENT or _BREAKPOINT. Otherwise
 * TRAP_CLASS_GENERAL_FAULT. Like the address, only valid until the next fault. */
trap_class_t hal_cpu_program_error(const void *trap_frame);

// Optional fast-path IPI payload for small URPC messages
void hal_send_ipi_payload(uint32_t target_core, uint64_t payload);

// Early serial console support (for QEMU/OpenSBI bring-up logs)
void hal_serial_init(void);
void hal_serial_write_char(char c);
void hal_serial_write(const char *s);
void hal_serial_write_hex(uint64_t val);
int hal_serial_read_char(void);

// Interrupt and timer controller
int hal_interrupt_controller_init(void);
int hal_interrupt_route(uint32_t irq, uint32_t target_core);
uint32_t hal_interrupt_acknowledge(void);
void hal_interrupt_end_of_interrupt(uint32_t irq);
int hal_timer_source_init(uint32_t tick_hz);

// TLB Coherency
void hal_tlb_flush(unsigned long long vaddr);

// Get logical CPU ID
uint32_t hal_cpu_get_id(void);

// Core notification abstraction
void hal_core_notify(uint32_t target_core, uint64_t payload_or_reason);
void hal_core_wait_event(void);
void hal_core_poll_event(void);

#endif // BHARAT_HAL_H
