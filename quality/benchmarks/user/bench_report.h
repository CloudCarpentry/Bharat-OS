#ifndef BHARAT_BENCH_REPORT_H
#define BHARAT_BENCH_REPORT_H

#include <bharat/runtime/runtime.h>
#include <stddef.h>
#include <stdint.h>

/* The lines that tools/bench/run_smp_bench.py reads, written by programs */

static inline size_t put_text(char *line, size_t n, const char *text) {
    while (*text != '\0') line[n++] = *text++;
    return n;
}

static inline size_t put_number(char *line, size_t n, uint64_t value) {
    char digits[20];
    uint32_t used = 0U;
    do {
        digits[used++] = (char)('0' + value % 10U);
        value /= 10U;
    } while (value != 0U);
    line[n++] = ' ';
    while (used != 0U) line[n++] = digits[--used];
    return n;
}

/* Sorts the samples. home is the CPU where the system calls of the measured program run. */
static inline void bench_report(const char *name, uint32_t home, uint64_t *samples, uint32_t count) {
    char line[128];
    for (uint32_t i = 1U; i < count; ++i) {
        const uint64_t value = samples[i];
        uint32_t at = i;
        for (; at != 0U && samples[at - 1U] > value; --at) samples[at] = samples[at - 1U];
        samples[at] = value;
    }
    size_t n = put_text(line, 0U, "SMP_BENCH: program_on_cpu");
    line[n++] = (char)('0' + home);
    line[n++] = '.';
    n = put_text(line, n, name);
    n = put_number(line, n, samples[0]);
    n = put_number(line, n, samples[count / 2U]);
    n = put_number(line, n, samples[count - 1U]);
    line[n++] = '\n';
    line[n] = '\0';
    bharat_runtime_log(line);
}

#endif
