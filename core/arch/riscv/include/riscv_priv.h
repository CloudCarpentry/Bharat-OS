#ifndef BHARAT_RISCV_PRIV_H
#define BHARAT_RISCV_PRIV_H

/*
 * Names of the trap registers for the privilege mode that the kernel runs in.
 * It normally runs in supervisor mode on top of OpenSBI. The RV32 MPU build runs
 * in machine mode, the only mode that can program physical memory protection.
 */
#ifdef __ASSEMBLER__
#define BH_RV_CSR(name) name
#else
#define BH_RV_CSR(name) #name
#endif

#if defined(BHARAT_RISCV_PRIV_MODE_M)
#define RV_STATUS BH_RV_CSR(mstatus)
#define RV_IE BH_RV_CSR(mie)
#define RV_TVEC BH_RV_CSR(mtvec)
#define RV_SCRATCH BH_RV_CSR(mscratch)
#define RV_EPC BH_RV_CSR(mepc)
#define RV_CAUSE BH_RV_CSR(mcause)
#define RV_TVAL BH_RV_CSR(mtval)
#define RV_XRET BH_RV_CSR(mret)
#define RV_STATUS_IE 0x8        /* interrupts on */
#define RV_STATUS_PIE 0x80      /* interrupts on after the return */
#define RV_STATUS_PP_MASK 0x1800 /* zero: the trap came from user mode */
#define RV_IRQ_SOFT 3
#define RV_IRQ_TIMER 7
#define RV_IRQ_DEVICE 11
#define RV_PLIC_CONTEXT(hart) ((hart) * 2)
#define BH_MMODE_MAX_HARTS 8
#else
#define RV_STATUS BH_RV_CSR(sstatus)
#define RV_IE BH_RV_CSR(sie)
#define RV_TVEC BH_RV_CSR(stvec)
#define RV_SCRATCH BH_RV_CSR(sscratch)
#define RV_EPC BH_RV_CSR(sepc)
#define RV_CAUSE BH_RV_CSR(scause)
#define RV_TVAL BH_RV_CSR(stval)
#define RV_XRET BH_RV_CSR(sret)
#define RV_STATUS_IE 0x2
#define RV_STATUS_PIE 0x20
#define RV_STATUS_PP_MASK 0x100
#define RV_IRQ_SOFT 1
#define RV_IRQ_TIMER 5
#define RV_IRQ_DEVICE 9
#define RV_PLIC_CONTEXT(hart) ((hart) * 2 + 1)
#endif

#endif /* BHARAT_RISCV_PRIV_H */
