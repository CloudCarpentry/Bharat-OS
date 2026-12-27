#ifndef BHARAT_PROGRAM_BENCH_H
#define BHARAT_PROGRAM_BENCH_H

#include <stdint.h>

/* Returns NULL, or the step that failed */
const char *program_bench_run(uint32_t namesvc_cap, uint32_t cpu);

#endif
