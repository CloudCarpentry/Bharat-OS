#include "arch/user_entry.h"
#include "console/console_core.h"
#include "hal/hal.h"
#include "panic.h"
#include "sched/sched.h"
#include "mm/physmap.h"
#include "arch/x86_segments.h"
#include "arch/thread_pointer.h"

#define X86_STRINGIFY_INNER(value) #value
#define X86_STRINGIFY(value) X86_STRINGIFY_INNER(value)

kstatus_t arch_user_entry_prepare(
    arch_user_entry_t *out,
    address_space_t *aspace,
    uintptr_t entry_pc,
    uintptr_t user_sp,
    uintptr_t arg0)
{
    if (!out || !aspace) return K_ERR_INVALID_ARG;

    // Canonical address check (simplified)
    if ((entry_pc >> 47) != 0 && (entry_pc >> 47) != 0x1FFFF) {
        return K_ERR_INVALID_ARG;
    }
    if ((user_sp >> 47) != 0 && (user_sp >> 47) != 0x1FFFF) {
        return K_ERR_INVALID_ARG;
    }

    /* A directly entered SysV function observes RSP == 8 (mod 16), as if
     * reached by CALL. Keep the synthetic return slot inside the mapped stack.
     */
    uintptr_t aligned_sp = user_sp & ~(uintptr_t)0xFU;
    if (aligned_sp < sizeof(uintptr_t)) return K_ERR_INVALID_ARG;

    out->entry_pc = entry_pc;
    out->user_sp = aligned_sp - sizeof(uintptr_t);
    out->arg0 = arg0;
    out->aspace = aspace;
    out->has_registers = false;
    // out->flags preserved
    return K_OK;
}

kstatus_t arch_user_entry_copy(
    arch_user_entry_t *out,
    address_space_t *aspace,
    const trap_frame_t *frame,
    uintptr_t user_sp)
{
    if (!out || !aspace || !frame) return K_ERR_INVALID_ARG;
    /* IRETQ would fault in the kernel on an address that is not canonical */
    if ((frame->pc >> 47) != 0U || (user_sp >> 47) != 0U) return K_ERR_INVALID_ARG;

    out->entry_pc = frame->pc;
    out->user_sp = user_sp;
    out->aspace = aspace;
    out->has_registers = true;
    for (uint32_t i = 0; i < sizeof(out->registers) / sizeof(out->registers[0]); ++i)
        out->registers[i] = frame->gpr[i];
    return K_OK;
}

/* The registers are numbered as in syscall_entry.S */
__attribute__((noreturn)) static void enter_with_registers(const arch_user_entry_t *entry) {
    __asm__ volatile (
        "cli\n\t"
        "swapgs\n\t"
        "pushq $" X86_STRINGIFY(X86_USER_DS) "\n\t"
        "pushq %1\n\t"
        "pushq $0x202\n\t"
        "pushq $" X86_STRINGIFY(X86_USER_CS) "\n\t"
        "pushq %2\n\t"
        "movw $" X86_STRINGIFY(X86_USER_DS) ", %%cx\n\t"
        "movw %%cx, %%ds\n\t"
        "movw %%cx, %%es\n\t"
        "movq 8(%%rax), %%rdi\n\t"
        "movq 16(%%rax), %%rsi\n\t"
        "movq 24(%%rax), %%rdx\n\t"
        "movq 32(%%rax), %%r10\n\t"
        "movq 40(%%rax), %%r8\n\t"
        "movq 48(%%rax), %%r9\n\t"
        "movq 72(%%rax), %%rbx\n\t"
        "movq 80(%%rax), %%rbp\n\t"
        "movq 88(%%rax), %%r12\n\t"
        "movq 96(%%rax), %%r13\n\t"
        "movq 104(%%rax), %%r14\n\t"
        "movq 112(%%rax), %%r15\n\t"
        "xorl %%ecx, %%ecx\n\t"
        "xorl %%r11d, %%r11d\n\t"
        "xorl %%eax, %%eax\n\t" /* what the system call returns here */
        "iretq\n\t"
        :
        : "a"(entry->registers), "r"(entry->user_sp), "r"(entry->entry_pc)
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
    if (entry->has_registers) enter_with_registers(entry);
    uint64_t cr3_val;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3_val));

    bh_thread_t *thread = sched_current_thread();

    // Attempt to read TSS rsp0 (assuming CPU 0 for now)


    console_write_raw("USER_ENTRY_X86:\n", 16);

    console_write_raw("  rip=", 6);
    print_hex(entry->entry_pc);
    console_write_raw("\n  rsp=", 7);
    print_hex(entry->user_sp);
    console_write_raw("\n  arg0=", 8);
    print_hex(entry->arg0);
    console_write_raw("\n  cs=" X86_STRINGIFY(X86_USER_CS) "\n  ss=" X86_STRINGIFY(X86_USER_DS) "\n  rflags=0x202\n", 36);

    console_write_raw("  cr3_actual=", 13);
    print_hex(cr3_val);
    console_write_raw("\n  cr3_expected=", 16);
    print_hex(entry->aspace && entry->aspace->prot_domain
                  ? (uint64_t)(uintptr_t)entry->aspace->prot_domain->backend_state
                  : 0);
    console_write_raw("\n  pid=", 7);
    print_hex(thread ? thread->process_id : 0);
    console_write_raw("\n  tid=", 7);
    print_hex(thread ? thread->thread_id : 0);
    console_write_raw("\n  cpu=", 7);
    print_hex(hal_cpu_get_id());
    console_write_raw("\n", 1);

    __asm__ volatile (
        "cli\n\t"
        "swapgs\n\t" /* the next trap from user mode swaps it back */
        "movq %0, %%rdi\n\t"
        "movw $" X86_STRINGIFY(X86_USER_DS) ", %%ax\n\t"
        "movw %%ax, %%ds\n\t"
        "movw %%ax, %%es\n\t"
        "pushq $" X86_STRINGIFY(X86_USER_DS) "\n\t"
        "pushq %1\n\t"
        "pushq $0x202\n\t"
        "pushq $" X86_STRINGIFY(X86_USER_CS) "\n\t"
        "pushq %2\n\t"
        /* The program must not see what the kernel left in the registers. A Linux program
         * would also call the address in RDX when it ends. */
        "xorl %%eax, %%eax\n\t"
        "xorl %%ebx, %%ebx\n\t"
        "xorl %%ecx, %%ecx\n\t"
        "xorl %%edx, %%edx\n\t"
        "xorl %%esi, %%esi\n\t"
        "xorl %%ebp, %%ebp\n\t"
        "xorl %%r8d, %%r8d\n\t"
        "xorl %%r9d, %%r9d\n\t"
        "xorl %%r10d, %%r10d\n\t"
        "xorl %%r11d, %%r11d\n\t"
        "xorl %%r12d, %%r12d\n\t"
        "xorl %%r13d, %%r13d\n\t"
        "xorl %%r14d, %%r14d\n\t"
        "xorl %%r15d, %%r15d\n\t"
        "iretq\n\t"
        :
        : "r"(entry->arg0), "r"(entry->user_sp), "r"(entry->entry_pc)
        : "rax", "rdi", "memory"
    );
    while (1) {}
}

#define X86_MSR_FS_BASE 0xC0000100U

/* Programs cannot write the base themselves. They can clear it by loading FS, which harms
 * nobody else: it is loaded again for the next thread that uses it. */
bool arch_thread_pointer_load(uintptr_t value) {
    if ((value >> 47) != 0U) return false; /* the CPU would fault on such an address */
    __asm__ volatile("wrmsr" : : "a"((uint32_t)value), "d"((uint32_t)(value >> 32)),
                     "c"(X86_MSR_FS_BASE));
    return true;
}

uintptr_t arch_thread_pointer_save(uintptr_t loaded) { return loaded; }
