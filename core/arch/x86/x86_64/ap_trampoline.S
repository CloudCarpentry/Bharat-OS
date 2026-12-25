#include "smp.h"
#include "arch/x86_segments.h"

/*
 * Where an application processor starts after the startup interrupt: 16-bit real
 * mode, CS base X86_AP_PAGE. smp.c copies this page there, fills in the fields at
 * its end and starts one CPU at a time. Addresses are therefore written as
 * AT(label), never as the linked address.
 */
#define AT(label) (X86_AP_PAGE + (label) - _secondary_trampoline)

.section .text
.balign 16
.global _secondary_trampoline
_secondary_trampoline:
.code16
    cli
    cld
    movw %cs, %ax
    movw %ax, %ds
    lgdtl (ap_gdt_pointer - _secondary_trampoline)

    /* The boot CPU's paging setup, then protection and paging in one step:
     * that enters long mode directly. */
    movl (x86_ap_cr4 - _secondary_trampoline), %eax
    movl %eax, %cr4
    movl (x86_ap_cr3 - _secondary_trampoline), %eax
    movl %eax, %cr3
    movl $0xC0000080, %ecx      /* EFER */
    xorl %edx, %edx
    movl (x86_ap_efer - _secondary_trampoline), %eax
    wrmsr
    movl (x86_ap_cr0 - _secondary_trampoline), %eax
    movl %eax, %cr0
    ljmpl $X86_KERNEL_CS, $AT(ap_long_mode)

.code64
ap_long_mode:
    movw $X86_KERNEL_DS, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    xorl %eax, %eax
    movw %ax, %fs
    movw %ax, %gs

    movq AT(x86_ap_stack), %rsp
    movl AT(x86_ap_cpu_local), %eax
    movl AT(x86_ap_cpu_local) + 4, %edx
    movl $0xC0000101, %ecx      /* GS base */
    wrmsr

    movl $1, AT(x86_ap_taken)   /* the page may be reused for the next CPU */

    xorl %edi, %edi
    movabsq $bh_secondary_cpu_entry, %rax
    call *%rax
1:  hlt
    jmp 1b

.balign 8
ap_gdt:
    .quad 0
    .quad 0x00af9a000000ffff    /* X86_KERNEL_CS */
    .quad 0x00af92000000ffff    /* X86_KERNEL_DS */
ap_gdt_pointer:
    .short ap_gdt_pointer - ap_gdt - 1
    .long AT(ap_gdt)

.balign 8
.global x86_ap_cr0, x86_ap_cr3, x86_ap_cr4, x86_ap_efer
.global x86_ap_stack, x86_ap_cpu_local, x86_ap_taken, x86_ap_end
x86_ap_stack:     .quad 0
x86_ap_cpu_local: .quad 0
x86_ap_cr0:       .long 0
x86_ap_cr3:       .long 0
x86_ap_cr4:       .long 0
x86_ap_efer:      .long 0
x86_ap_taken:     .long 0
x86_ap_end:
