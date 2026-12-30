#ifndef BHARAT_USER_WORD_H
#define BHARAT_USER_WORD_H

#include <stdint.h>
#include "kernel/status.h"

/* Changes a word that other threads of the current program may change at the same time, from the
 * expected value to a new one, in one step. K_ERR_AGAIN: nothing was written, and *expected is
 * what is there now. It can be the same as before, if the CPU was disturbed: try again, but not
 * without a limit, because a program could disturb it all the time.
 *
 * Only in builds with a personality that needs it, see trap/CMakeLists.txt. */
kstatus_t user_word_replace(uintptr_t address, uint32_t *expected, uint32_t value);

/* The same for an address that has been checked. K_ERR_FAULT if the CPU refuses it. */
kstatus_t arch_user_word_replace_nofault(uint32_t *word, uint32_t *expected, uint32_t value);

#endif
