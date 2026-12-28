#ifndef BHARAT_LINUX_START_H
#define BHARAT_LINUX_START_H

#include <stdbool.h>
#include <stdint.h>
#include "personality_ops.h"

/* Writes argc, argv, envp and the auxiliary vector as Linux does. Without start->arguments the
 * only argument is the name, and the environment is empty. */
kstatus_t linux_prepare_start(const personality_start_t *start, uintptr_t *out_sp);

/* A number that nobody can guess, from the CPU. False if the CPU offers none. */
bool arch_random_u64(uint64_t *out);

#endif /* BHARAT_LINUX_START_H */
