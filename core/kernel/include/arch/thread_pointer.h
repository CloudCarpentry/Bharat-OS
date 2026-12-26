#ifndef BHARAT_ARCH_THREAD_POINTER_H
#define BHARAT_ARCH_THREAD_POINTER_H

#include <stdbool.h>
#include <stdint.h>

/* The register in which a program finds the data of its thread: the FS base on x86_64,
 * TPIDR_EL0 on ARM64 and TPIDRURO on ARM32. The kernel does not use it. On RISC-V it is tp,
 * which is saved with the other registers, so these functions are not needed there. */

/* Loads the register. False if the CPU does not take the value or has no such register. */
bool arch_thread_pointer_load(uintptr_t value);
/* The register, or loaded if the program cannot have changed it since. */
uintptr_t arch_thread_pointer_save(uintptr_t loaded);

#endif
