#ifndef BHARAT_HAL_FRESHNESS_H
#define BHARAT_HAL_FRESHNESS_H

#include <stdbool.h>
#include <stdint.h>

/* What differs from one start of the machine to the next. Each returns false if the machine
 * does not have it, which is what the weak versions in boot_session.c do. None of them waits,
 * and all can be called as soon as the kernel has a console. */

/* A random number from the CPU */
bool arch_random_u64(uint64_t *out);

/* A number that the board keeps without power, and has increased for this start. It is never
 * the same twice. No board of this repository has one yet. */
bool hal_boot_counter_read(uint64_t *out);

/* The registers of a clock that goes on without power, in any order. Not a time: they may
 * change while they are read. */
bool hal_wall_clock_bits(uint64_t *out);

#endif /* BHARAT_HAL_FRESHNESS_H */
