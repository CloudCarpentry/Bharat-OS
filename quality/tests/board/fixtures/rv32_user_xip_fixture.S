.section .text.init, "ax"
.globl _start
.globl enter_umode
.globl trap_vector

_start:
    /* Initialize M-mode stack in kernel DTIM SRAM (0x80000000..0x80001000) */
    li      sp, 0x80001000

    /* Copy M-mode .data from Flash LMA to SRAM VMA */
    la      t0, __data_load
    la      t1, __data_start
    la      t2, __data_end
    beq     t0, t1, .Ldata_done
.Ldata_loop:
    bgeu    t1, t2, .Ldata_done
    lw      t3, 0(t0)
    sw      t3, 0(t1)
    addi    t0, t0, 4
    addi    t1, t1, 4
    j       .Ldata_loop
.Ldata_done:

    /* Clear M-mode .bss */
    la      t0, bss_start
    la      t1, bss_end
.Lbss_loop:
    bgeu    t0, t1, .Lbss_done
    sw      zero, 0(t0)
    addi    t0, t0, 4
    j       .Lbss_loop
.Lbss_done:

    /* Set M-mode trap vector */
    la      t0, trap_vector
    csrw    mtvec, t0

    j       xip_supervisor_main

.align 4
trap_vector:
    /* Save all caller-saved registers on M-mode trap stack (0x80000F00) */
    csrw    mscratch, sp
    li      sp, 0x80000EC0
    sw      ra,  0(sp)
    sw      t0,  4(sp)
    sw      t1,  8(sp)
    sw      t2, 12(sp)
    sw      t3, 16(sp)
    sw      t4, 20(sp)
    sw      t5, 24(sp)
    sw      t6, 28(sp)
    sw      a0, 32(sp)
    sw      a1, 36(sp)
    sw      a2, 40(sp)
    sw      a3, 44(sp)
    sw      a4, 48(sp)
    sw      a5, 52(sp)
    sw      a6, 56(sp)
    sw      a7, 60(sp)

    csrr    t0, mcause
    li      t1, 8               /* U-mode ecall */
    beq     t0, t1, .Lhandle_ecall

    /* Access fault (1=inst, 5=load, 7=store): record mcause and resume safely */
    la      t1, g_last_fault_mcause
    sw      t0, 0(t1)
    li      t1, 1
    beq     t0, t1, .Linst_fault
    /* Load/store fault: skip 4-byte instruction (or 2-byte compressed) */
    csrr    t0, mepc
    lhu     t1, 0(t0)
    andi    t1, t1, 3
    li      a0, 3
    beq     t1, a0, .Lskip4
    addi    t0, t0, 2
    j       .Lset_mepc
.Lskip4:
    addi    t0, t0, 4
.Lset_mepc:
    csrw    mepc, t0
    j       .Ltrap_ret

.Linst_fault:
    /* Instruction fault (e.g. W^X jump to SRAM): return to ra */
    lw      t0, 0(sp)
    csrw    mepc, t0
    j       .Ltrap_ret

.Lhandle_ecall:
    lw      a7, 60(sp)
    lw      a0, 32(sp)
    li      t1, 1               /* SYS_PUTC */
    beq     a7, t1, .Lecall_putc
    li      t1, 93              /* SYS_EXIT */
    beq     a7, t1, .Lecall_exit
    j       .Lecall_advance

.Lecall_putc:
    call    m_uart_putc
    j       .Lecall_advance

.Lecall_exit:
    la      t0, g_umode_return_pc
    lw      t0, 0(t0)
    csrw    mepc, t0
    /* Switch MPP back to M-mode (3 << 11) so we resume supervisor */
    li      t0, 0x1800
    csrs    mstatus, t0
    j       .Ltrap_ret

.Lecall_advance:
    csrr    t0, mepc
    addi    t0, t0, 4
    csrw    mepc, t0

.Ltrap_ret:
    lw      ra,  0(sp)
    lw      t0,  4(sp)
    lw      t1,  8(sp)
    lw      t2, 12(sp)
    lw      t3, 16(sp)
    lw      t4, 20(sp)
    lw      t5, 24(sp)
    lw      t6, 28(sp)
    lw      a0, 32(sp)
    lw      a1, 36(sp)
    lw      a2, 40(sp)
    lw      a3, 44(sp)
    lw      a4, 48(sp)
    lw      a5, 52(sp)
    lw      a6, 56(sp)
    lw      a7, 60(sp)
    csrr    sp, mscratch
    mret

/* void enter_umode(uint32_t entry_pc, uint32_t user_sp, uint32_t arg0) */
enter_umode:
    la      t0, g_umode_return_pc
    sw      ra, 0(t0)
    csrw    mepc, a0
    mv      sp, a1
    mv      a0, a2
    /* Clear MPP (bits 12:11) -> 0 (U-mode), set MPIE (bit 7) */
    li      t0, 0x1800
    csrc    mstatus, t0
    li      t0, 0x80
    csrs    mstatus, t0
    mret
