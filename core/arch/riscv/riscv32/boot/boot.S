/* boot.S — RISC-V 32-bit kernel entry
 *
 * OpenSBI jumps here in Supervisor mode (S-mode) with:
 *   a0 = hart_id      (uint32_t — only 32 bits on RV32)
 *   a1 = dtb_phys_addr (uint32_t physical address)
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
#if defined(BHARAT_RISCV_PRIV_MODE_M)
    beqz t1, 3f
    tail riscv_hart_park
3:
#else
    bnez t1, .halt_loop
#endif

    /* No CPU-local data yet; hal_cpu_get_id() answers 0 */
    mv tp, zero

    /* Setup stack */
    la sp, stack_top

    /* Clear BSS */
    la t0, bss_start
    la t1, bss_end
    beq t0, t1, 2f
1:
    sw zero, 0(t0)
    addi t0, t0, 4
    bltu t0, t1, 1b
2:

    /*
     * Jump to C kernel_main(hart_id, fdt_ptr).
     * a0 = hart_id, a1 = dtb_phys_addr — both 32-bit.
     * The C signature uses uint32_t to match RV32 register width.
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
.balign 16
stack_bottom:
    .skip 16384     /* 16 KiB stack for primary hart */
stack_top:
