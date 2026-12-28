#ifndef BHARAT_RISCV_HART_SMP_H
#define BHARAT_RISCV_HART_SMP_H

/* Byte offsets of bh_riscv_ap_context_t for hart_entry.S, in registers. */
#define BH_AP_STACK_TOP 0
#define BH_AP_CPU_LOCAL 1
#define BH_AP_SATP 2

#ifndef __ASSEMBLER__
#include <stddef.h>
#include <stdint.h>
#include "mm.h"

/* The hart that a logical CPU runs on. Firmware can boot any hart, and the one it
 * boots is always CPU 0. */
uintptr_t riscv_cpu_to_hart(uint32_t cpu_id);

/* Call once after firmware discovery: puts the boot hart first in the topology. */
void riscv_hart_map_init(uint64_t boot_hart);

/* Flush the TLB of every running hart and wait for it. The ASID is not used: the
 * kernel's mappings are global. */
kstatus_t riscv_tlb_flush_page_broadcast(uint16_t asid, virt_addr_t vaddr);
kstatus_t riscv_tlb_flush_range_broadcast(uint16_t asid, virt_addr_t start, size_t len);
kstatus_t riscv_tlb_flush_all_broadcast(uint16_t asid);
/* The same for this CPU and those in the mask */
kstatus_t riscv_tlb_flush_cpus(uint64_t cpus, virt_addr_t start, size_t len);
#endif

#endif /* BHARAT_RISCV_HART_SMP_H */
