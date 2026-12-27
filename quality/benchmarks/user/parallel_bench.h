#ifndef BHARAT_PARALLEL_BENCH_H
#define BHARAT_PARALLEL_BENCH_H

#include <stdbool.h>
#include <stdint.h>

#define BENCH_PARALLEL_MAX 4U

/* Divides the same work among so many new threads, and waits for their end. Returns false if
 * a thread did not start or computed something wrong. */
bool bench_compute_with_threads(uint32_t threads);

#endif
