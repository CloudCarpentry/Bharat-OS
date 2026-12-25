/* boot.S — RISC-V 64-bit kernel entry
 * OpenSBI jumps here in Supervisor mode (S-mode) with:
 *   a0 = hartid
 *   a1 = dtb_phys_addr
 */

.section .text
.global kernel_main

.section .text.init
.global _start
_start:
    /*
     * The first hart to arrive boots, whatever its number is. OpenSBI starts only
     * one; without firmware all harts arrive here.
     */
    la t0, boot_hart_taken
    li t1, 1
    amoswap.w.aqrl t1, t1, (t0)
    bnez t1, .halt_loop

    /* No CPU-local data yet; hal_cpu_get_id() answers 0 */
    mv tp, zero

    /* Setup stack */
    la sp, stack_top

    /* Clear BSS */
    la t0, bss_start
    la t1, bss_end
    beq t0, t1, 2f
1:
    sd zero, (t0)
    addi t0, t0, 8
    bltu t0, t1, 1b
2:

    /*
     * Jump to C kernel_main(hart_id, fdt_ptr).
     * a0 = hart_id, a1 = dtb_phys_addr — both preserved from
     * OpenSBI handoff and passed directly as the first two arguments.
     */
    call kernel_main

.halt_loop:
    wfi
    j .halt_loop

/* Not in .bss, which the boot hart clears. */
.section .data
.align 2
boot_hart_taken:
    .word 0

.section .bss, "aw", @nobits
.align 16
stack_bottom:
    .skip 32768 /* 32 KiB: starting up uses 14.2 KiB of it */
stack_top:
