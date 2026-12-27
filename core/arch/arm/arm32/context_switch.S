#include "trap_offsets.inc"
.syntax unified
.section .text
.global arch_context_switch
.type arch_context_switch, %function

/* r0 = prev (cpu_context_t*), r1 = next (cpu_context_t*) */
arch_context_switch:
    /* The kernel does not use these registers, so they still are those of prev. */
    push {r0, r1, r4, lr}
    bl arch_ext_state_context_switch_out
    ldr r0, [sp, #4]
    bl arch_ext_state_context_switch_in
    pop {r0, r1, r4, lr}

    cmp r0, #0
    beq .L_restore

    /* Save the native-width state using offsets generated from cpu_context_t. */
    str r0, [r0, #BH_CTX_REG0_OFF]       /* regs[0] = r0 */
    str r1, [r0, #BH_CTX_REG1_OFF]       /* regs[1] = r1 */
    str r4, [r0, #BH_CTX_REG4_OFF]      /* regs[4] = r4 */
    str r5, [r0, #BH_CTX_REG5_OFF]      /* regs[5] = r5 */
    str r6, [r0, #BH_CTX_REG6_OFF]      /* regs[6] = r6 */
    str r7, [r0, #BH_CTX_REG7_OFF]      /* regs[7] = r7 */
    str r8, [r0, #BH_CTX_REG8_OFF]      /* regs[8] = r8 */
    str r9, [r0, #BH_CTX_REG9_OFF]      /* regs[9] = r9 */
    str r10, [r0, #BH_CTX_REG10_OFF]     /* regs[10] = r10 */
    str r11, [r0, #BH_CTX_REG11_OFF]     /* regs[11] = r11 */

    str lr, [r0, #BH_CTX_PC_OFF]     /* pc = lr */
    mov r2, sp
    str r2, [r0, #BH_CTX_SP_OFF]     /* sp */

.L_restore:
    ldr r2, [r1, #BH_CTX_SP_OFF]     /* sp */
    mov sp, r2

    ldr lr, [r1, #BH_CTX_PC_OFF]     /* pc */

    ldr r0, [r1, #BH_CTX_REG0_OFF]
    ldr r4, [r1, #BH_CTX_REG4_OFF]
    ldr r5, [r1, #BH_CTX_REG5_OFF]
    ldr r6, [r1, #BH_CTX_REG6_OFF]
    ldr r7, [r1, #BH_CTX_REG7_OFF]
    ldr r8, [r1, #BH_CTX_REG8_OFF]
    ldr r9, [r1, #BH_CTX_REG9_OFF]
    ldr r10, [r1, #BH_CTX_REG10_OFF]
    ldr r11, [r1, #BH_CTX_REG11_OFF]

    /* Maintain the AAPCS eight-byte stack alignment across the C call. */
    push {r0, r1, r2, lr}
    bl arch_post_switch
    pop {r0, r1, r2, lr}

    bx lr

.global arch_bh_thread_start_trampoline
.type arch_bh_thread_start_trampoline, %function
arch_bh_thread_start_trampoline:
    /* r4 holds the true entry point, r0 holds arg0 */
    blx r4
    b sched_thread_exit_trampoline

/* The floating point and vector registers. d16 to d31 exist on some CPUs only. */
.fpu neon

/* Returns MVFR0. */
.global arm32_fp_state_enable
.type arm32_fp_state_enable, %function
arm32_fp_state_enable:
    mov r0, #0x40000000           /* FPEXC.EN */
    vmsr fpexc, r0
    vmrs r0, mvfr0
    bx lr

/* r0 = arch_ext_state_t*, r1 = number of registers */
.global arm32_fp_state_save
.type arm32_fp_state_save, %function
arm32_fp_state_save:
    vmrs r2, fpscr
    str r2, [r0, #256]
    vstmia r0!, {d0-d15}
    cmp r1, #32
    bxne lr
    vstmia r0, {d16-d31}
    bx lr

.global arm32_fp_state_restore
.type arm32_fp_state_restore, %function
arm32_fp_state_restore:
    ldr r2, [r0, #256]
    vmsr fpscr, r2
    vldmia r0!, {d0-d15}
    cmp r1, #32
    bxne lr
    vldmia r0, {d16-d31}
    bx lr
