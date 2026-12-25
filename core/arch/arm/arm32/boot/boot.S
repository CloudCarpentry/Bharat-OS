.section .text.boot
.global _start
_start:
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
