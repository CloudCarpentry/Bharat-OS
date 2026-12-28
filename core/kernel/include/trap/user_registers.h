#ifndef BHARAT_TRAP_USER_REGISTERS_H
#define BHARAT_TRAP_USER_REGISTERS_H

#include <stddef.h>

/* The registers of the calling program as a debugger or a signal handler of it sees them:
 *   x86_64: the memory image of XSAVE, or of FXSAVE on a CPU without XSAVE
 *   ARM64:  FPSR, FPCR, 8 bytes of zero, V0 to V31
 *   ARM32:  D0 to D31, FPSCR and 4 bytes of zero
 *   RISC-V: F0 to F31, FCSR and 4 bytes of zero
 * Reading returns the size, which is at most ARCH_EXT_USER_BYTES, or 0 if there are none.
 * Writing takes memory that the program had: what the CPU would refuse is corrected. */
#define ARCH_EXT_USER_BYTES 1024U
size_t arch_ext_state_read_user(void *buffer);
void arch_ext_state_write_user(void *buffer, size_t size);

#endif /* BHARAT_TRAP_USER_REGISTERS_H */
