#ifndef BHARAT_CPU_LIMITS_H
#define BHARAT_CPU_LIMITS_H

#include "bharat_config.h"

/*
 * How many CPUs this kernel can run. The build decides it (BHARAT_MAX_CORES), and every
 * table with one entry per CPU has this size. All names are the same number.
 *
 * It is not the number of CPUs that the firmware reports: that list can be longer, and
 * has its own limit in hal/hal_discovery.h (BHARAT_MAX_FIRMWARE_CPUS).
 */
#define MAX_CPUS        MAX_SUPPORTED_CORES
#define BHARAT_MAX_CPUS MAX_SUPPORTED_CORES

_Static_assert(MAX_SUPPORTED_CORES >= 1 && MAX_SUPPORTED_CORES <= 32,
               "sets of CPUs in capabilities and programs have 32 bits");

#endif /* BHARAT_CPU_LIMITS_H */
