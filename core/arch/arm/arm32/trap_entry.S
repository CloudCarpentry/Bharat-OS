#include "trap_offsets.inc"

.section .text
.global trap_entry
.global vector_table_arm32

/* ARM exception classes have different LR adjustments and must never share an
 * SVC classification path.  Each vector supplies its semantic class/cause to
 * the common, bounded frame builder.
 *
 * Every exception moves to supervisor mode and the current thread's kernel stack
 * at once. The other modes have no stack, and a handler that switches threads must
 * leave its whole state on the stack of the thread it leaves. */
.macro ARM32_VECTOR name, type, cause, lr_adjust
\name:
.if \lr_adjust
    sub lr, lr, #\lr_adjust
.endif
    srsdb sp!, #0x13              /* return address and SPSR */
    cpsid if, #0x13
    sub sp, sp, #BH_TF_STACK_SIZE
    stmia sp, {r0-r12}
    mov r1, #\type
    mov r2, #\cause
    b exception_common
.endm

.align 5
vector_table_arm32:
    b reset_handler
    b undef_handler
    b svc_handler
    b prefetch_abort_handler
    b data_abort_handler
    b reserved_handler
    b irq_handler
    b fiq_handler

reset_handler: b .
reserved_handler: b .

/* cause uses the architectural vector offset, not an SVC pseudo-cause. */
ARM32_VECTOR undef_handler,          0,  4, 4
ARM32_VECTOR svc_handler,            0,  8, 0
ARM32_VECTOR prefetch_abort_handler, 0, 12, 4
ARM32_VECTOR data_abort_handler,     0, 16, 8
ARM32_VECTOR irq_handler,            1, 24, 4
ARM32_VECTOR fiq_handler,            2, 28, 4

trap_entry:
    b svc_handler

/* r1 = type, r2 = cause; the frame starts at sp and the SRS pair follows it. */
exception_common:
    str r1, [sp, #BH_TF_TYPE_OFF]
    str r2, [sp, #BH_TF_CAUSE_OFF]
    ldr r2, [sp, #BH_TF_STACK_SIZE]
    ldr r3, [sp, #BH_TF_STACK_SIZE + 4]
    str r2, [sp, #BH_TF_PC_OFF]
    str r3, [sp, #BH_TF_STATUS_OFF]

    and r2, r3, #0x1f
    cmp r2, #0x10                 /* CPSR user mode */
    moveq r1, #1
    movne r1, #0
    str r1, [sp, #BH_TF_FROM_USER_OFF]
    bne 1f

    /* User SP/LR are banked and can only be copied with the ^ form. */
    add r2, sp, #BH_TF_GPR13_OFF
    stm r2, {sp, lr}^
    ldr r2, [sp, #BH_TF_GPR13_OFF]
    b 2f
1:
    add r2, sp, #BH_TF_STACK_SIZE + 8
    str r2, [sp, #BH_TF_GPR13_OFF]
    str lr, [sp, #BH_TF_GPR14_OFF]
2:
    str r2, [sp, #BH_TF_SP_OFF]

    mov r0, sp
    mov r4, sp
    bic sp, sp, #7                /* an interrupt can hit a half-pushed stack */
    bl trap_handle
    mov sp, r4

    /* A thread switch in the handler turned interrupts on again. */
    cpsid if
    clrex                         /* the interrupted code must retry its strex */

    ldr r2, [sp, #BH_TF_PC_OFF]
    ldr r3, [sp, #BH_TF_STATUS_OFF]
    str r2, [sp, #BH_TF_STACK_SIZE]
    str r3, [sp, #BH_TF_STACK_SIZE + 4]

    /* Scheduling inside a syscall may run another user thread, replacing the
     * banked user SP/LR. Restore this frame's pair before returning to it. */
    ldr r2, [sp, #BH_TF_FROM_USER_OFF]
    cmp r2, #0
    beq 3f
    add r2, sp, #BH_TF_GPR13_OFF
    ldm r2, {sp, lr}^
    nop
    b 4f
3:
    ldr lr, [sp, #BH_TF_GPR14_OFF]
4:
    ldmia sp, {r0-r12}
    add sp, sp, #BH_TF_STACK_SIZE
    rfeia sp!
