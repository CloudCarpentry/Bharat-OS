#include "cpu_start.h"

.syntax unified
.section .text

#ifndef BHARAT_ARM32_PMSAV8R
/* The first instructions of a secondary CPU. The firmware starts it in supervisor
 * mode with translation and caches off, and with r0 = its boot context. */
.global _secondary_trampoline
.type _secondary_trampoline, %function
_secondary_trampoline:
    cpsid if, #0x13
    mov r9, r0
    bl arm32_invalidate_l1_dcache

    ldr sp, [r9, #BH_AP_STACK_TOP]
    ldr r0, [r9, #BH_AP_CPU_LOCAL]
    mcr p15, 0, r0, c13, c0, 4    /* TPIDRPRW */

    /* Translate exactly as the boot CPU does. */
    ldr r0, [r9, #BH_AP_TTBCR]
    mcr p15, 0, r0, c2, c0, 2
    ldr r0, [r9, #BH_AP_TTBR0]
    mcr p15, 0, r0, c2, c0, 0
    ldr r0, [r9, #BH_AP_DACR]
    mcr p15, 0, r0, c3, c0, 0
    mov r0, #0
    mcr p15, 0, r0, c8, c7, 0     /* TLBIALL */
    mcr p15, 0, r0, c7, c5, 0     /* ICIALLU */
    mcr p15, 0, r0, c7, c5, 6     /* BPIALL */
    dsb
    isb
    ldr r0, [r9, #BH_AP_SCTLR]
    mcr p15, 0, r0, c1, c0, 0
    isb

    mov r0, #0                    /* no 64-bit context argument */
    mov r1, #0
    bl bh_secondary_cpu_entry
1:
    wfi
    b 1b
#endif

/* The L1 data cache holds arbitrary lines after reset. Uses r0-r4, r12; no stack. */
.global arm32_invalidate_l1_dcache
.type arm32_invalidate_l1_dcache, %function
arm32_invalidate_l1_dcache:
    mov r0, #0
    mcr p15, 2, r0, c0, c0, 0     /* CSSELR: L1 data */
    isb
    mrc p15, 1, r0, c0, c0, 0     /* CCSIDR */
    ubfx r1, r0, #13, #15         /* last set */
    ubfx r2, r0, #3, #10          /* last way */
    and r3, r0, #7
    add r3, r3, #4                /* set shift = log2(line size) */
    clz r12, r2                   /* way shift */
1:
    ubfx r2, r0, #3, #10
2:
    lsl r4, r2, r12
    orr r4, r4, r1, lsl r3
    mcr p15, 0, r4, c7, c6, 2     /* DCISW */
    subs r2, r2, #1
    bhs 2b
    subs r1, r1, #1
    bhs 1b
    dsb
    isb
    bx lr
