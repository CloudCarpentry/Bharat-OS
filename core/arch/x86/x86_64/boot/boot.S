/* boot.S — Multiboot2 x86_64 kernel entry
 *
 * Minimal bring-up: Multiboot2 header → long mode → kernel_main()
 *
 * Design: Everything is identity-mapped (virtual address == physical address)
 * at load time. The kernel is loaded at 0x100000 and the page tables live in
 * .bss, so all addresses here are plain physical addresses that the linker
 * resolves directly with R_X86_64_32 relocations (no higher-half arithmetic).
 */

/* ── Multiboot2 constants ──────────────────────────────────────────────── */
#define MB2_MAGIC    0xe85250d6
#define MB2_ARCH_X86 0

/* ── CPU flag bits ────────────────────────────────────────────────────────*/
#define CR4_PAE      (1 << 5)
#define CR0_PE       (1 << 0)
#define CR0_PG       (1 << 31)
#define EFER_MSR     0xC0000080
#define EFER_LME     (1 << 8)
#define EFER_NXE     (1 << 11)
#define PAGE_P       1
#define PAGE_RW      2
#define PAGE_PS      (1 << 7)   /* large (2 MiB) page */

#include "arch/x86_segments.h"
#include "bharat_config.h"

/* ── Multiboot 1 constants ──────────────────────────────────────────────── */
#define MB1_MAGIC    0x1BADB002
#if defined(BHARAT_BOOT_GUI) && BHARAT_BOOT_GUI
#define MB1_FLAGS    0x00000007  /* ALIGN + MEMINFO + VIDEO_MODE */
#else
#define MB1_FLAGS    0x00000003  /* ALIGN + MEMINFO */
#endif

/* Boot Headers (Multiboot 1 & 2 + PVH ELF Note) */
.section .multiboot, "a"
.align 8

/* Multiboot 1 Header (Must be in the first 8 KB) */
mb1_header:
    .long MB1_MAGIC
    .long MB1_FLAGS
    .long -(MB1_MAGIC + MB1_FLAGS)
    /* Address fields (required if bit 16 set; 0 if not used) */
    .long 0
    .long 0
    .long 0
    .long 0
    .long 0
    /* Graphics mode fields (required if bit 2 set) */
    .long 0    /* mode_type: 0 = linear graphics */
#if defined(BHARAT_PROFILE_MOBILE) && BHARAT_PROFILE_MOBILE
    .long 480  /* width */
    .long 800  /* height */
#else
    .long 1024 /* width */
    .long 768  /* height */
#endif
    .long 32   /* depth */

/* Multiboot 2 Header (Must be in the first 32 KB) */
.align 8
mb2_start:
    .long  0xe85250d6   /* MB2_MAGIC */
    .long  0            /* MB2_ARCH_X86 */
    .long  (mb2_end - mb2_start)
    .long  -(0xe85250d6 + 0 + (mb2_end - mb2_start))

    /* Header Address Tag (Type 2) */
    .align 8
    .short 2
    .short 0
    .long  24
    .long  mb2_start    /* header_addr */
    .long  mb2_start    /* load_addr */
    .long  kernel_end   /* load_end_addr */
    .long  bss_end      /* bss_end_addr */

    /* Entry Address Tag (Type 3) */
    .align 8
    .short 3            /* type = entry address */
    .short 0            /* flags */
    .long  12           /* size */
    .long  _start       /* entry addr */

    /* Framebuffer Tag (Type 7) */
    .align 8
    .short 7            /* type = framebuffer */
    .short 0            /* flags */
    .long  20           /* size */
#if defined(BHARAT_PROFILE_MOBILE) && BHARAT_PROFILE_MOBILE
    .long  480          /* width */
    .long  800          /* height */
#else
    .long  1024         /* width */
    .long  768          /* height */
#endif
    .long  32           /* depth */

    /* end tag */
    .align 8
    .short 0
    .short 0
    .long  8
mb2_end:

/* PVH ELF Note */
.section .note.Xen, "a", @note
.align 4
    .long 4              /* name len ("Xen\0") */
    .long 4              /* desc len (entry address) */
    .long 18             /* type (XEN_ELFNOTE_PHYS32_ENTRY) */
    .ascii "Xen\0"
    .long _start         /* entry point (physical address) */


/* ── Minimal bootstrap page tables (identity-map first 1 GiB) ────────────
 * All in .bss — zeroed by the boot code itself before use.
 */
.section .bss, "aw", @nobits
.align 4096
pml4: .skip 4096
pdpt: .skip 4096
pdt:  .skip 4096 * 4  /* 2048 × 2 MiB = 4 GiB */

/* 32 KiB bootstrap stack, later that of the first idle thread. Starting up uses 14.3 KiB
 * of it, and the page tables lie directly below. */
.align 16
stack_bottom:
    .skip 32768
stack_top:

/* ── 32-bit protected-mode entry (GRUB / QEMU -kernel places us here) ────*/
.section .text
.code32
.global _start
_start:
    cli
    movl %eax, %ebp
    movl %ebx, %esi
    movl $stack_top, %esp   /* physical address — no arithmetic needed */

    /* Zero the page-table pages (PML4 + PDPT + 4xPDT = 6 pages) */
    movl $pml4,  %edi
    xorl %eax,   %eax
    movl $(6*4096/4), %ecx
    rep stosl

    /* PML4[0] and PML4[256] → PDPT (identity and high-half physical map) */
    movl $(pdpt + PAGE_P + PAGE_RW), %eax
    movl %eax, pml4
    movl %eax, pml4 + 2048

    /* PDPT[0] → PDT (present + write) */
    movl $(pdt + PAGE_P + PAGE_RW), %eax
    movl %eax, pdpt
    /* PDPT[1] → PDT2 (present + write) */
    movl $(pdt + 4096 + PAGE_P + PAGE_RW), %eax
    movl %eax, pdpt + 8
    /* PDPT[2] → PDT3 (present + write) */
    movl $(pdt + 8192 + PAGE_P + PAGE_RW), %eax
    movl %eax, pdpt + 16
    /* PDPT[3] → PDT4 (present + write) */
    movl $(pdt + 12288 + PAGE_P + PAGE_RW), %eax
    movl %eax, pdpt + 24

    /* Fill 4 PDTs with 2048 × 2 MiB identity pages (4 GiB total) */
    movl $2048, %ecx
    movl $pdt,  %edi
    movl $(PAGE_P + PAGE_RW + PAGE_PS), %eax
.fill_pdt:
    movl %eax, (%edi)
    movl $0, 4(%edi)
    addl $0x200000, %eax
    addl $8, %edi
    loop .fill_pdt

    /* Load CR3 */
    movl $pml4, %eax
    movl %eax,  %cr3

    /* Enable PAE and SSE (OSFXSR, OSXMMEXCPT) for compiler SIMD zeroing */
    movl %cr4,  %eax
    orl  $(CR4_PAE | (1 << 9) | (1 << 10)), %eax
    movl %eax,  %cr4

    /* Enable long mode and NX before installing any NX-marked mappings. */
    movl $EFER_MSR, %ecx
    rdmsr
    orl  $(EFER_LME | EFER_NXE), %eax
    wrmsr

    /* Enable paging → activates long mode */
    movl %cr0,        %eax
    orl  $(CR0_PG | CR0_PE), %eax
    movl %eax,        %cr0

    /* Load a minimal GDT and far-jump into 64-bit code */
    lgdtl (gdt_ptr)
    ljmpl $X86_KERNEL_CS, $(_start64)

/* ── Minimal GDT (null + 64-bit code + 64-bit data) ─────────────────────*/
.section .rodata
.align 8
gdt:
    .quad 0x0000000000000000   /* null descriptor */
    .quad 0x00af9a000000ffff   /* 64-bit code: DPL0, exec/read */
    .quad 0x00af92000000ffff   /* 64-bit data: DPL0, read/write */
gdt_ptr:
    .short (gdt_ptr - gdt - 1)
    .long  gdt

/* ── 64-bit long mode entry ──────────────────────────────────────────────*/
.section .text
.code64
_start64:
    movw $X86_KERNEL_DS, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    xorw %ax, %ax
    movw %ax, %fs
    movw %ax, %gs

    /* Clear .bss (starting AFTER our bootstrap area to avoid wiping page tables in use) */
    movq $stack_top, %rdi
    movq $bss_end,   %rcx
    subq %rdi, %rcx
    cmpq $0, %rcx
    jle .no_clear
    xorb %al,  %al
    rep stosb
.no_clear:

    /* The boot CPU is CPU 0 from here on: hal_cpu_get_id() reads its CPU-local data */
    movl $0xC0000101, %ecx      /* GS base */
    movl $g_cpu_locals, %eax
    xorl %edx, %edx
    wrmsr

    /* Call the C kernel — pass Multiboot magic/info in rdi/rsi (SysV ABI) */
    movl %ebp, %edi
    movl %esi, %esi         /* Zero-extends to rsi */
    call kernel_main

.hang:
    hlt
    jmp .hang
