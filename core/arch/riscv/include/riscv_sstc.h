#ifndef BHARAT_RISCV_SSTC_H
#define BHARAT_RISCV_SSTC_H

#include <stdint.h>

/*
 * The comparator that the Sstc extension gives to supervisor mode, so that setting it needs no call
 * of the firmware. Only if the device tree names the extension for every CPU: the firmware has to
 * allow the access, and does so for the CPUs that it describes that way.
 */
static inline void riscv_write_stimecmp(uint64_t when) {
#if __riscv_xlen == 32
    /* Out of reach meanwhile, so that no half-written value can fire */
    __asm__ volatile("csrw 0x14D, %0\n\tcsrw 0x15D, %2\n\tcsrw 0x14D, %1"
                     : : "r"(UINT32_MAX), "r"((uint32_t)when), "r"((uint32_t)(when >> 32)));
#else
    __asm__ volatile("csrw 0x14D, %0" : : "r"(when));
#endif
}

#endif
