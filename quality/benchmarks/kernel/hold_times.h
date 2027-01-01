#ifndef BHARAT_HOLD_TIMES_H
#define BHARAT_HOLD_TIMES_H

#include <stdint.h>

/*
 * Response benchmark builds only (BHARAT_RESPONSE_BENCHMARK). hold_times.c records how long each
 * CPU keeps interrupts off, holds a spinlock, and stays in the kernel without a point where
 * another thread could run. Weak, so that code which is tested alone does not need it.
 */
void bh_hold_locked(const void *lock) __attribute__((weak));
void bh_hold_unlocked(const void *lock) __attribute__((weak));
/* A period starts, and in the last one a program ran for so many steps of the clock too long */
void bh_hold_ran_over(uint64_t steps) __attribute__((weak));
/* A program that slept until the start of its period runs again, so many steps after it */
void bh_hold_started_late(uint64_t steps) __attribute__((weak));

/* Operations on the bootstrap capability, which only this build knows. Far away from those of
 * service_launch.h, and no part of what programs may rely on. */
#define BH_HOLD_OP_START 0x4801U /* forgets what was recorded, and records from now on */
#define BH_HOLD_OP_REPORT 0x4802U /* stops, and prints the lines for run_response_bench.py */

#endif
