/* Explicitly labelled minimal Flash/XIP startup fixture for hifive1_rev_b (SiFive FE310).
 * NOT a full Bharat-OS kernel; verifies Flash XIP execution, Flash-to-SRAM .data copy,
 * SRAM .bss zeroing, and .pstore placement on qemu-system-riscv32 -machine sifive_e.
 */
.section .text.init
.global _start
_start:
    .option push
    .option norelax
    la gp, __global_pointer$
    .option pop

    la sp, __stack_top

    /* Copy .data from Flash LMA (__data_load) to DTIM SRAM VMA (__data_start..__data_end) */
    la t0, __data_load
    la t1, __data_start
    la t2, __data_end
    beq t0, t1, 2f
    bgeu t1, t2, 2f
1:
    lw t3, 0(t0)
    sw t3, 0(t1)
    addi t0, t0, 4
    addi t1, t1, 4
    bltu t1, t2, 1b
2:

    /* Clear .bss in DTIM SRAM */
    la t0, bss_start
    la t1, bss_end
    beq t0, t1, 4f
3:
    sw zero, 0(t0)
    addi t0, t0, 4
    bltu t0, t1, 3b
4:

    call fixture_main

5:
    wfi
    j 5b
