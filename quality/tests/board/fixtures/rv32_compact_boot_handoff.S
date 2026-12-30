/*
 * Minimal RV32 machine-mode compact boot handoff fixture.
 * Placed at BH_HANDOFF_BASE (default 0x80002000), above QEMU's 2 MiB FDT
 * region (0x80000000..0x80001200) and below the relocated kernel (0x80004000).
 *
 * Validates the FDT header magic (0xd00dfeed BE = 0xedfe0dd0 LE) and non-zero
 * totalsize before jumping to BH_HANDOFF_KERNEL_ENTRY with:
 *   a0 = mhartid
 *   a1 = BH_HANDOFF_FDT_ADDR
 * Fails closed (infinite WFI loop) if the FDT is missing or invalid.
 */

#ifndef BH_HANDOFF_FDT_ADDR
#define BH_HANDOFF_FDT_ADDR 0x80000000
#endif

#ifndef BH_HANDOFF_KERNEL_ENTRY
#define BH_HANDOFF_KERNEL_ENTRY 0x80004000
#endif

.section .text.init, "ax"
.globl _start
_start:
    csrr    a0, mhartid
    li      a1, BH_HANDOFF_FDT_ADDR

    /* Validate FDT magic (big-endian 0xd00dfeed == little-endian 0xedfe0dd0) */
    lw      t0, 0(a1)
    li      t1, 0xedfe0dd0
    bne     t0, t1, .Lfdt_fail

    /* Validate non-zero FDT totalsize (offset 4) */
    lw      t0, 4(a1)
    beqz    t0, .Lfdt_fail

    /* Jump to relocated kernel entry preserving a0 (hartid) and a1 (fdt_ptr) */
    li      t2, BH_HANDOFF_KERNEL_ENTRY
    jr      t2

.Lfdt_fail:
    wfi
    j       .Lfdt_fail
