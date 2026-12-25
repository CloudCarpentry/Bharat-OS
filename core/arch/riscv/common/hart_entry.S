/*
 * First instructions of a hart other than the boot one. Translation and interrupts
 * are off. a1 points to its bh_riscv_ap_context_t (hart_smp.c).
 */
#include "hart_smp.h"
#include "../include/riscv_priv.h"

#if __riscv_xlen == 64
#define LREG ld
#define REGBYTES 8
#else
#define LREG lw
#define REGBYTES 4
#endif

.section .text
.align 4
.global _secondary_trampoline
_secondary_trampoline:
    csrw RV_IE, zero
    LREG sp, (BH_AP_STACK_TOP * REGBYTES)(a1)
    LREG tp, (BH_AP_CPU_LOCAL * REGBYTES)(a1)
    la t0, trap_entry
    csrw RV_TVEC, t0
    csrw RV_SCRATCH, zero       /* zero: a trap from now on comes from the kernel */
#if !defined(BHARAT_RISCV_PRIV_MODE_M)
    LREG t0, (BH_AP_SATP * REGBYTES)(a1)
    sfence.vma
    csrw satp, t0               /* this code is identity-mapped */
    sfence.vma
#endif
    li a0, 0
    tail bh_secondary_cpu_entry

#if defined(BHARAT_RISCV_PRIV_MODE_M)
/*
 * Without firmware every hart starts at _start. All but the boot hart wait here for
 * sbi_hart_start(), which fills this hart's mailbox and then raises its software
 * interrupt. a0 is the hart number.
 */
.global riscv_hart_park
riscv_hart_park:
    li t0, BH_MMODE_MAX_HARTS
    bgeu a0, t0, .L_never
    csrw RV_IE, zero
    li t0, 0x02000000           /* CLINT software interrupt of this hart */
    slli t1, a0, 2
    add t0, t0, t1
    li t1, (1 << RV_IRQ_SOFT)
    csrw RV_IE, t1
    la t2, g_mmode_hart_mailbox
    slli t1, a0, 3
    add t2, t2, t1
1:
    sw zero, 0(t0)              /* before the look, so a later start wakes us */
    fence
    lw t3, 0(t2)                /* entry; zero until this hart is started */
    bnez t3, 2f
    wfi
    j 1b
2:
    fence
    lw a1, 4(t2)
    jr t3
.L_never:
    wfi
    j .L_never

/* In .data: the boot hart clears .bss while others may already read this. */
.section .data
.align 3
.global g_mmode_hart_mailbox
g_mmode_hart_mailbox:
    .zero 8 * BH_MMODE_MAX_HARTS
#endif
