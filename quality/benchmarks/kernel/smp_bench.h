#ifndef BHARAT_SMP_BENCH_H
#define BHARAT_SMP_BENCH_H

#include <stdbool.h>
#include <stdint.h>

#include "capability.h"

/* Shared by the parts of the benchmark: smp_bench.c measures on a quiet system, and
 * smp_load.c while several CPUs work at once. */

#define BENCH_RIGHTS (CAP_RIGHT_DELEGATE | CAP_RIGHT_MEMORY_MAP)

/* The capability table that each CPU created for itself */
extern capability_table_t *g_bench_tables[];

/* Sorts the samples and prints the smallest, the median and the largest. */
void smp_bench_report(const char *name, uint64_t *samples, uint32_t count);
void smp_bench_not_measured(const char *name);

/* How soon a real-time thread runs, and how even its periods are (rt_bench.c) */
bool smp_bench_run_rt(uint32_t online);

/* What allocations cost (kmem_bench.c) */
bool smp_bench_run_kmem(uint32_t online);

/* From a kernel thread on CPU 0, with online CPUs that are otherwise idle */
bool smp_bench_run_load(uint32_t online);

#endif /* BHARAT_SMP_BENCH_H */
