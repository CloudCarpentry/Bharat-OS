#ifndef BHARAT_X86_64_SMP_H
#define BHARAT_X86_64_SMP_H

/* The first page of a starting CPU. The architecture requires a page below 1 MiB;
 * boot/entry.c keeps that whole range out of the page allocator. */
#define X86_AP_PAGE 0x8000

/* Interrupts of devices (MSI-X). bh_irq_vector_alloc() gives them away from the first one on. */
#define X86_DEVICE_VECTOR_BASE 48
#define X86_DEVICE_VECTOR_COUNT 8

/* One interrupt vector for each hal_ipi_reason_t, starting here. */
#define X86_IPI_VECTOR_BASE 200
#define X86_IPI_VECTOR_COUNT 6
#define X86_SPURIOUS_VECTOR 255

/* %gs offset of cpu_local_t.cpu_id. The GS base is valid from the first
 * instructions in long mode on every CPU. */
#define X86_CPU_LOCAL_ID_OFFSET 24

#ifndef __ASSEMBLER__
#include <stdbool.h>
#include <stdint.h>
#include "hal/hal_tlb.h"

/* Finds the CPUs in the firmware's ACPI tables and numbers them; the boot CPU is
 * CPU 0. Without tables only the boot CPU is known. */
void x86_discover_cpus(void);

/* Loads this CPU's descriptor tables and control registers. */
void x86_cpu_tables_init(uint32_t cpu_id);

/* Answers a TLB flush that another CPU is waiting for, if there is one. */
void x86_tlb_serve_request(void);

/* Flushes the range from the TLB of every running CPU and returns when done, or an error
 * if a CPU did not answer in time and may still use the old translations. */
kstatus_t x86_tlb_flush_all_cpus(uint64_t start, uint64_t len);

/* The same for this CPU and those in the mask */
kstatus_t x86_tlb_flush_cpus(uint64_t cpus, uint64_t start, uint64_t len);

/* From now on this CPU answers such requests. */
void x86_tlb_join_requests(void);

void x86_tlb_flush_here(uint64_t start, uint64_t len);

/* The local APIC, busy-waiting on the calibrated time stamp counter. */
uint32_t x86_apic_id(void);
void x86_apic_send(uint32_t apic_id, uint32_t command);
void x86_delay_us(uint32_t us);
#endif

#endif
