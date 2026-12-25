#include "../cpu_start.h"

.section .text.boot
.global _start
_start:
#ifdef BHARAT_ARM32_PMSAV8R
    /* An ARMv8-R CPU starts in hypervisor mode, without firmware or a device tree. The
     * kernel runs in supervisor mode; give it the hardware and leave for good. */
    cpsid aif
    mrs r0, cpsr
    and r0, r0, #0x1F
    cmp r0, #0x1A                 /* hypervisor mode */
    bne 1f
.arch_extension virt
    mov r0, #0
    mcr p15, 4, r0, c1, c1, 0     /* HCR: trap nothing */
    mcr p15, 4, r0, c1, c1, 2     /* HCPTR */
    mcr p15, 4, r0, c1, c1, 3     /* HSTR */
    mcr p15, 4, r0, c2, c0, 0     /* VSCTLR: supervisor mode uses an MPU */
    mcrr p15, 4, r0, r0, c14      /* CNTVOFF */
    mrc p15, 0, r0, c0, c0, 0
    mcr p15, 4, r0, c0, c0, 0     /* VPIDR = MIDR */
    mrc p15, 0, r0, c0, c0, 5
    mcr p15, 4, r0, c0, c0, 5     /* VMPIDR = MPIDR */
    mov r0, #3
    mcr p15, 4, r0, c14, c1, 0    /* CNTHCTL: the physical timer */
    mov r0, #0xF
    mcr p15, 4, r0, c12, c9, 5    /* ICC_HSRE: the interrupt registers */
    isb
    ldr r0, =1f
    msr elr_hyp, r0
    mov r0, #0xD3                 /* supervisor mode, interrupts off */
    msr spsr_hyp, r0
    eret
1:
    mov r8, #0
    mrc p15, 0, r1, c0, c0, 5     /* MPIDR */
    ands r1, r1, #0xFF
    beq arm32_boot_cpu

    /* The boot CPU starts the others through their mailbox (see boot_mailbox.c). */
.global _secondary_trampoline
_secondary_trampoline:
    ldr r9, =g_arm32_mailbox
    add r9, r9, r1, lsl #BH_AP_MAILBOX_SHIFT
2:
    wfe
    ldr r0, [r9, #BH_AP_STACK_TOP]
    cmp r0, #0
    beq 2b
    dmb
    ldr r1, [r9, #BH_AP_CPU_LOCAL]
    mcr p15, 0, r1, c13, c0, 4    /* TPIDRPRW */
    mov sp, r0
    bl arm32_invalidate_l1_dcache
    bl arm32_secondary_start
3:
    wfi
    b 3b

arm32_boot_cpu:
#else
    /* Preserve device tree pointer passed in r2 by bootloader/QEMU */
    mov r8, r2

    /*
     * Early PL011 UART init (QEMU virt: base 0x09000000)
     * Enables TX+RX and the UART block (UARTCR = 0x301).
     * Must happen before any C code that calls hal_serial_write so that
     * the "BOOT: kernel_main reached" marker appears on the console.
     */
    ldr r0, =0x09000000
    mov r1, #0x301          /* TXE | RXE | UARTEN */
    str r1, [r0, #0x30]     /* UARTCR */

    /* The boot CPU starts the others through the firmware (see cpu_start.S).
     * Park any CPU that a boot loader sends here as well. */
    mrc p15, 0, r1, c0, c0, 5   /* MPIDR */
    ands r1, r1, #0xFF
1:
    wfine
    bne 1b
#endif

    ldr sp, =stack_top

    /* Clear BSS: loop from bss_start to bss_end writing 0 */
    ldr r2, =bss_start
    ldr r3, =bss_end
    mov r4, #0
2:
    cmp r2, r3
    strlo r4, [r2], #4
    blo 2b

    /* The kernel turns the data cache on together with the MMU. */
    bl arm32_invalidate_l1_dcache

    /* Jump to C kernel_main(fdt_ptr=r8) */
    mov r0, r8
    bl kernel_main
3:
    wfi
    b 3b

.section .bss, "aw", %nobits
.align 8
stack_bottom:
    .space 16384
stack_top:
