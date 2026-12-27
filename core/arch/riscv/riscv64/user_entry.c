#include "arch/user_entry.h"
#include "kernel/status.h"
#include "mm/prot_domain.h"
#include "panic.h"
#include "arch/arch_ext_state.h"
#include "sched/sched.h"
#include "bharat/cpu_local.h"


#define SSTATUS_SPP (1ULL << 8)
#define SSTATUS_SPIE (1ULL << 5)
#define SSTATUS_SUM (1ULL << 18)
#define SSTATUS_FS_CLEAN (2ULL << 13)

kstatus_t arch_user_entry_prepare(
    arch_user_entry_t *out,
    address_space_t *aspace,
    uintptr_t entry_pc,
    uintptr_t user_sp,
    uintptr_t arg0)
{
    if (!out || !aspace) return K_ERR_INVALID_ARG;
    if (entry_pc == 0 || user_sp == 0) return K_ERR_INVALID_ARG;
    if ((user_sp & 0xF) != 0) return K_ERR_INVALID_ARG; // RISC-V ABI requires 16-byte aligned stack

    out->entry_pc = entry_pc;
    out->user_sp = user_sp;
    out->arg0 = arg0;
    out->aspace = aspace;
    out->has_registers = false;
    return K_OK;
}

/* x1 to x31, as trap_entry.S numbers them */
#define REGISTER(x) ((x) - 1U)

kstatus_t arch_user_entry_copy(
    arch_user_entry_t *out,
    address_space_t *aspace,
    const trap_frame_t *frame,
    uintptr_t user_sp)
{
    if (!out || !aspace || !frame || !frame->from_user) return K_ERR_INVALID_ARG;
    out->entry_pc = frame->pc;
    out->user_sp = user_sp;
    out->aspace = aspace;
    out->has_registers = true;
    for (uint32_t i = 0; i < ARCH_USER_ENTRY_REGISTERS; ++i) out->registers[i] = frame->gpr[i];
    out->registers[REGISTER(2)] = user_sp;
    out->registers[REGISTER(10)] = 0U; /* a0: what the system call returns here */
    return K_OK;
}

bool arch_user_entry_set_thread_pointer(arch_user_entry_t *entry, const uintptr_t *value) {
    if (value) entry->registers[REGISTER(4)] = *value; /* tp */
    return true;
}

__attribute__((noreturn)) static void enter_with_registers(const arch_user_entry_t *entry,
                                                           uint64_t sstatus) {
    __asm__ volatile (
        "csrw sstatus, %0\n\t"
        "csrw sepc, %1\n\t"
        "mv x31, %2\n\t"
        "ld x1, 0(x31)\n\t"
        "ld x2, 8(x31)\n\t"
        "ld x3, 16(x31)\n\t"
        "ld x4, 24(x31)\n\t"
        "ld x5, 32(x31)\n\t"
        "ld x6, 40(x31)\n\t"
        "ld x7, 48(x31)\n\t"
        "ld x8, 56(x31)\n\t"
        "ld x9, 64(x31)\n\t"
        "ld x10, 72(x31)\n\t"
        "ld x11, 80(x31)\n\t"
        "ld x12, 88(x31)\n\t"
        "ld x13, 96(x31)\n\t"
        "ld x14, 104(x31)\n\t"
        "ld x15, 112(x31)\n\t"
        "ld x16, 120(x31)\n\t"
        "ld x17, 128(x31)\n\t"
        "ld x18, 136(x31)\n\t"
        "ld x19, 144(x31)\n\t"
        "ld x20, 152(x31)\n\t"
        "ld x21, 160(x31)\n\t"
        "ld x22, 168(x31)\n\t"
        "ld x23, 176(x31)\n\t"
        "ld x24, 184(x31)\n\t"
        "ld x25, 192(x31)\n\t"
        "ld x26, 200(x31)\n\t"
        "ld x27, 208(x31)\n\t"
        "ld x28, 216(x31)\n\t"
        "ld x29, 224(x31)\n\t"
        "ld x30, 232(x31)\n\t"
        "ld x31, 240(x31)\n\t"
        "sret\n\t"
        :
        : "r"(sstatus), "r"(entry->entry_pc), "r"(entry->registers)
        : "memory"
    );
    __builtin_unreachable();
}

__attribute__((noreturn))
void arch_enter_user(const arch_user_entry_t *entry) {
    if (!entry || !entry->aspace || !entry->aspace->prot_domain) {
        kernel_panic("arch_enter_user: invalid entry or aspace");
    }

    /* An interrupt after sscratch holds the kernel stack would look like a trap from
     * user mode, so keep them off until the return enables them. */
    uint64_t sstatus;
    __asm__ volatile("csrrci %0, sstatus, 2" : "=r"(sstatus) :: "memory");
    sstatus &= ~2ULL;

    // Clear SPP (User mode), set SPIE (interrupts enabled in user mode), clear SUM
    sstatus &= ~(SSTATUS_SPP | SSTATUS_SUM);
    sstatus |= SSTATUS_SPIE;

    /* Floating point is on, and its registers hold nothing from another program */
    arch_ext_state_restore(sched_current_thread());
    sstatus |= SSTATUS_FS_CLEAN;

    extern uint32_t hal_cpu_get_id(void);
    uint32_t core = hal_cpu_get_id();
    uint64_t kstack = g_cpu_locals[core].kernel_stack;
    /* trap_entry.S finds the CPU-local pointer here */
    *(uintptr_t *)(kstack - 16U) = (uintptr_t)arch_cpu_local_ptr();
    __asm__ volatile("csrw sscratch, %0" :: "r"(kstack));
    if (entry->has_registers) enter_with_registers(entry, sstatus);


    __asm__ volatile (
        "csrw sstatus, %0\n\t"
        "csrw sepc, %1\n\t"
        "mv sp, %2\n\t"
        "mv a0, %3\n\t"
        /* The program must not see what the kernel left in the registers */
        ".irp r,ra,gp,tp,t0,t1,t2,s0,s1,a1,a2,a3,a4,a5,a6,a7,s2,s3,s4,s5,s6,s7,s8,s9,s10,s11,t3,t4,t5,t6\n\t"
        "mv \\r, zero\n\t"
        ".endr\n\t"
        "sret\n\t"
        :
        : "r"(sstatus), "r"(entry->entry_pc), "r"(entry->user_sp), "r"(entry->arg0)
        : "a0", "memory"
    );
    __builtin_unreachable();
}

