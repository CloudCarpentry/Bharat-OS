#ifndef BHARAT_MM_TLB_SMP_CHECK_H
#define BHARAT_MM_TLB_SMP_CHECK_H

#include <stdbool.h>
#include <stdint.h>

/* Runs on every online CPU at the same time, from a thread that may sleep. True
 * if this CPU never used a translation that another CPU had removed. */
bool tlb_smp_check_run(uint32_t core, uint32_t online);

#endif
