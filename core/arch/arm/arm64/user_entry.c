#include "arch/user_entry.h"
#include "kernel/status.h"
#include "mm/prot_domain.h"
#include "panic.h"
#include "console/console_core.h"
#include "arch/thread_pointer.h"

kstatus_t arch_user_entry_prepare(
    arch_user_entry_t *out,
    address_space_t *aspace,
    uintptr_t entry_pc,
    uintptr_t user_sp,
    uintptr_t arg0)
{
    if (!out || !aspace) return K_ERR_INVALID_ARG;
    if (entry_pc == 0 || user_sp == 0) return K_ERR_INVALID_ARG;
    if ((user_sp & 0xF) != 0) return K_ERR_INVALID_ARG; // ARM64 ABI requires 16-byte aligned stack
    if ((entry_pc & 0x3) != 0) return K_ERR_INVALID_ARG; // ARM64 instructions are 4-byte aligned

    out->entry_pc = entry_pc;
    out->user_sp = user_sp;
    out->arg0 = arg0;
    out->aspace = aspace;
    out->has_registers = false;
    return K_OK;
}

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
    out->flags = frame->status; /* PSTATE of a program, which holds its condition flags */
    out->has_registers = true;
    for (uint32_t i = 0; i < ARCH_USER_ENTRY_REGISTERS; ++i) out->registers[i] = frame->gpr[i];
    out->registers[0] = 0U; /* what the system call returns here */
    return K_OK;
}

__attribute__((noreturn)) static void enter_with_registers(const arch_user_entry_t *entry) {
    __asm__ volatile (
        "msr daifset, #0xf\n\t" /* no nested IRQ may overwrite ELR/SPSR */
        "msr elr_el1, %1\n\t"
        "msr sp_el0, %2\n\t"
        "msr spsr_el1, %3\n\t"
        "mov x30, %0\n\t"
        "ldp x0, x1, [x30]\n\t"
        "ldp x2, x3, [x30, #16]\n\t"
        "ldp x4, x5, [x30, #32]\n\t"
        "ldp x6, x7, [x30, #48]\n\t"
        "ldp x8, x9, [x30, #64]\n\t"
        "ldp x10, x11, [x30, #80]\n\t"
        "ldp x12, x13, [x30, #96]\n\t"
        "ldp x14, x15, [x30, #112]\n\t"
        "ldp x16, x17, [x30, #128]\n\t"
        "ldp x18, x19, [x30, #144]\n\t"
        "ldp x20, x21, [x30, #160]\n\t"
        "ldp x22, x23, [x30, #176]\n\t"
        "ldp x24, x25, [x30, #192]\n\t"
        "ldp x26, x27, [x30, #208]\n\t"
        "ldp x28, x29, [x30, #224]\n\t"
        "ldr x30, [x30, #240]\n\t"
        "eret\n\t"
        :
        : "r"(entry->registers), "r"(entry->entry_pc), "r"(entry->user_sp), "r"(entry->flags)
        : "memory"
    );
    __builtin_unreachable();
}

static void print_hex(uint64_t val) {
    char buf[17];
    for (int i = 15; i >= 0; --i) {
        int nibble = (val >> (i * 4)) & 0xF;
        buf[15 - i] = nibble < 10 ? '0' + nibble : 'a' + (nibble - 10);
    }
    buf[16] = '\0';
    console_write_raw(buf, 16);
}

__attribute__((noreturn))
void arch_enter_user(const arch_user_entry_t *entry) {
    if (!entry || !entry->aspace || !entry->aspace->prot_domain) {
        kernel_panic("arch_enter_user: invalid entry or aspace");
    }
    if (entry->has_registers) {
        if (prot_domain_activate(entry->aspace->prot_domain) != K_OK)
            kernel_panic("arch_enter_user: prot_domain_activate failed");
        enter_with_registers(entry);
    }

    console_write_raw("[ARCH_ENTER_USER_ARM64]\n", 25);
    uint64_t cur_el;
    __asm__ volatile("mrs %0, CurrentEL" : "=r"(cur_el));
    cur_el >>= 2;
    console_write_raw("  CurrentEL=", 12);
    print_hex(cur_el);
    console_write_raw(" pc=", 5);
    print_hex(entry->entry_pc);
    console_write_raw(" sp=", 4);
    print_hex(entry->user_sp);
    console_write_raw(" arg0=", 6);
    print_hex(entry->arg0);
    console_write_raw("\n", 1);

    int act_rc = prot_domain_activate(entry->aspace->prot_domain);
    if (act_rc != K_OK) {
        console_write_raw("  prot_domain_activate failed rc=", 33);
        print_hex((uint64_t)act_rc);
        console_write_raw("\n", 1);
        kernel_panic("arch_enter_user: prot_domain_activate failed");
    }

    // SPSR_EL1 configuration for EL0t:
    // M[4:0] = 0b00000 (EL0t)
    // DAIF = 0b0000 (interrupts enabled)
    // NZCV = 0 (flags cleared)
    uint64_t spsr = 0x0;

    __asm__ volatile (
        "msr daifset, #0xf\n\t" /* no nested IRQ may overwrite ELR/SPSR */
        "msr elr_el1, %1\n\t"
        "msr sp_el0, %2\n\t"
        "msr spsr_el1, %3\n\t"
        "mov x0, %0\n\t"
        /* The program must not see what the kernel left in the registers */
        ".irp n,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30\n\t"
        "mov x\\n, xzr\n\t"
        ".endr\n\t"
        "eret\n\t"
        :
        : "r"(entry->arg0), "r"(entry->entry_pc), "r"(entry->user_sp), "r"(spsr)
        : "x0", "memory"
    );
    __builtin_unreachable();
}

bool arch_thread_pointer_load(uintptr_t value) {
    __asm__ volatile("msr tpidr_el0, %0" : : "r"(value));
    return true;
}

/* A program can write it without the kernel */
uintptr_t arch_thread_pointer_save(uintptr_t loaded) {
    (void)loaded;
    uintptr_t value;
    __asm__ volatile("mrs %0, tpidr_el0" : "=r"(value));
    return value;
}
