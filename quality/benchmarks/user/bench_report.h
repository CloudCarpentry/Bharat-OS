#ifndef BHARAT_BENCH_REPORT_H
#define BHARAT_BENCH_REPORT_H

#include <stddef.h>
#include <stdint.h>

#if !defined(BENCH_LOG) /* a program without the runtime library brings its own */
#include <bharat/runtime/runtime.h>
#define BENCH_LOG(line) bharat_runtime_log(line)
#endif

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

static inline void bench_sort(uint64_t *samples, uint32_t count) {
    for (uint32_t i = 1U; i < count; ++i) {
        const uint64_t value = samples[i];
        uint32_t at = i;
        for (; at != 0U && samples[at - 1U] > value; --at) samples[at] = samples[at - 1U];
        samples[at] = value;
    }
}

static inline size_t put_operation(char *line, const char *kind, const char *name, uint32_t home) {
    size_t n = put_text(line, 0U, kind);
    n = put_text(line, n, "program_on_cpu");
    line[n++] = (char)('0' + home);
    line[n++] = '.';
    return put_text(line, n, name);
}

/* Sorts the samples. home is the CPU where the system calls of the measured program run. */
static inline void bench_report(const char *name, uint32_t home, uint64_t *samples, uint32_t count) {
    char line[128];
    bench_sort(samples, count);
    size_t n = put_operation(line, "SMP_BENCH: ", name, home);
    n = put_number(line, n, samples[0]);
    n = put_number(line, n, samples[count / 2U]);
    n = put_number(line, n, samples[count - 1U]);
    line[n++] = '\n';
    line[n] = '\0';
    BENCH_LOG(line);
}

/* How many samples of single operations, and what 50, 95 and 99 percent of them do not exceed */
static inline void bench_report_tail(const char *name, uint32_t home, uint64_t *samples,
                                     uint32_t count) {
    static const uint32_t percents[] = {50U, 95U, 99U};
    char line[128];
    bench_sort(samples, count);
    size_t n = put_operation(line, "SMP_BENCH_TAIL: ", name, home);
    n = put_number(line, n, count);
    for (uint32_t i = 0; i < 3U; ++i)
        n = put_number(line, n, samples[(count * percents[i] + 99U) / 100U - 1U]);
    line[n++] = '\n';
    line[n] = '\0';
    BENCH_LOG(line);
}

#endif
