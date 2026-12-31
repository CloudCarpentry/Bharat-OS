/* An ordinary C program for Linux, compiled and linked against the C library of the build
 * machine. The file that runs on Bharat-OS is the one that runs on Linux. */
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "copies.h"
#include "exec.h"
#include "files.h"
#include "programs.h"
#include "groups.h"
#include "signals.h"
#include "locks.h"
#include "races.h"
#include "schedule.h"
#include "frames.h"
#include "code.h"
#include "pages.h"
#include "threads.h"

#define SMALL_COUNT 1000
#define LARGE_BYTES (4U * 1024U * 1024U) /* malloc() asks the kernel for a mapping */
#define TURNS 20000000UL
#define WAIT_MS 20
#define DEEP_BYTES (1024U * 1024U)       /* more stack than a program is given at first */

static int compare(const void *a, const void *b) {
    const int left = *(const int *)a;
    const int right = *(const int *)b;
    return (left > right) - (left < right);
}

static int sorted_numbers(void) {
    int *numbers = malloc(SMALL_COUNT * sizeof(*numbers));
    if (!numbers) return 0;
    for (int i = 0; i < SMALL_COUNT; ++i) numbers[i] = (i * 7919) % SMALL_COUNT;
    qsort(numbers, SMALL_COUNT, sizeof(*numbers), compare);
    int ok = 1;
    for (int i = 0; i < SMALL_COUNT; ++i) ok = ok && numbers[i] == i;
    free(numbers);
    return ok;
}

static int large_memory(void) {
    unsigned char *memory = malloc(LARGE_BYTES);
    if (!memory) return 0;
    volatile unsigned char *bytes = memory; /* or the compiler leaves all of this out */
    int ok = 1;
    for (size_t i = 0; i < LARGE_BYTES; i += 4096U) bytes[i] = (unsigned char)(i / 4096U);
    for (size_t i = 0; i < LARGE_BYTES; i += 4096U) ok = ok && bytes[i] == (unsigned char)(i / 4096U);
    free(memory);
    return ok;
}

static int deep_stack(void) {
    volatile unsigned char bytes[DEEP_BYTES];
    for (size_t i = 0; i < DEEP_BYTES; i += 1024U) bytes[i] = (unsigned char)(i / 1024U);
    int ok = 1;
    for (size_t i = 0; i < DEEP_BYTES; i += 1024U) ok = ok && bytes[i] == (unsigned char)(i / 1024U);
    return ok;
}

/* Other programs run on this CPU in between, with other values in the same registers. The
 * kernel has to give the registers back as they were. */
#define FIRST_PATTERN(mark) {(mark), 0xFEDCBA9876543210ULL, 0x5555AAAA5555AAAAULL, 0xC3C33C3CC3C33C3CULL}

#if defined(__x86_64__)
#define REGISTERS "AVX"

static int has_registers(void) { return __builtin_cpu_supports("avx"); }

__attribute__((target("avx"))) static int registers_kept(unsigned long long mark) {
    const unsigned long long pattern[4] = FIRST_PATTERN(mark);
    unsigned long long first[4];
    unsigned long long last[4];
    unsigned long turns = TURNS;
    __asm__ volatile(
        "vmovdqu %[pattern], %%ymm0\n\t"
        "vmovdqu %[pattern], %%ymm15\n"
        "1:\n\t"
        "dec %[turns]\n\t"
        "jnz 1b\n\t"
        "vmovdqu %%ymm0, %[first]\n\t"
        "vmovdqu %%ymm15, %[last]\n\t"
        "vzeroupper"
        : [first] "=m"(first), [last] "=m"(last), [turns] "+r"(turns)
        : [pattern] "m"(pattern)
        : "xmm0", "xmm15", "cc");
    return memcmp(first, pattern, sizeof(pattern)) == 0 && memcmp(last, pattern, sizeof(pattern)) == 0;
}
#elif defined(__aarch64__)
#define REGISTERS "SIMD"

static int has_registers(void) { return 1; }

static int registers_kept(unsigned long long mark) {
    const unsigned long long pattern[4] = FIRST_PATTERN(mark);
    unsigned long long values[4];
    unsigned long turns = TURNS;
    __asm__ volatile(
        "ldp q0, q31, [%[pattern]]\n"
        "1:\n\t"
        "subs %[turns], %[turns], #1\n\t"
        "b.ne 1b\n\t"
        "stp q0, q31, [%[values]]"
        : [turns] "+r"(turns)
        : [pattern] "r"(pattern), [values] "r"(values)
        : "v0", "v31", "cc", "memory");
    return memcmp(values, pattern, sizeof(pattern)) == 0;
}
#elif defined(__arm__)
#define REGISTERS "VFP"

static int has_registers(void) { return 1; }

static int registers_kept(unsigned long long mark) {
    const unsigned long long pattern[4] = FIRST_PATTERN(mark);
    unsigned long long values[4];
    unsigned long turns = TURNS;
    __asm__ volatile(
        ".fpu vfpv3\n\t" /* the compiler itself uses only the first 16 */
        "vldr d0, [%[pattern]]\n\t"
        "vldr d15, [%[pattern], #8]\n\t"
        "vldr d16, [%[pattern], #16]\n\t"
        "vldr d31, [%[pattern], #24]\n"
        "1:\n\t"
        "subs %[turns], %[turns], #1\n\t"
        "bne 1b\n\t"
        "vstr d0, [%[values]]\n\t"
        "vstr d15, [%[values], #8]\n\t"
        "vstr d16, [%[values], #16]\n\t"
        "vstr d31, [%[values], #24]\n\t"
        ".fpu vfpv3-d16"
        : [turns] "+r"(turns)
        : [pattern] "r"(pattern), [values] "r"(values)
        : "d0", "d15", "cc", "memory");
    return memcmp(values, pattern, sizeof(pattern)) == 0;
}
#elif defined(__riscv) && __riscv_xlen == 64
#define REGISTERS "FPU"

static int has_registers(void) { return 1; }

static int registers_kept(unsigned long long mark) {
    const unsigned long long pattern[4] = FIRST_PATTERN(mark);
    unsigned long long values[4];
    unsigned long turns = TURNS;
    __asm__ volatile(
        "fld ft0, 0(%[pattern])\n\t"
        "fld fs0, 8(%[pattern])\n\t"
        "fld fa7, 16(%[pattern])\n\t"
        "fld ft11, 24(%[pattern])\n"
        "1:\n\t"
        "addi %[turns], %[turns], -1\n\t"
        "bnez %[turns], 1b\n\t"
        "fsd ft0, 0(%[values])\n\t"
        "fsd fs0, 8(%[values])\n\t"
        "fsd fa7, 16(%[values])\n\t"
        "fsd ft11, 24(%[values])"
        : [turns] "+r"(turns)
        : [pattern] "r"(pattern), [values] "r"(values)
        : "ft0", "fs0", "fa7", "ft11", "memory");
    return memcmp(values, pattern, sizeof(pattern)) == 0;
}
#endif

static long long now_ns(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return -1;
    return now.tv_sec * 1000000000LL + now.tv_nsec;
}

/* Both ways to sleep last at least as long as asked */
static int waits_last(void) {
    const struct timespec length = {.tv_nsec = WAIT_MS * 1000000L};
    const long long start = now_ns();
    if (poll(NULL, 0, WAIT_MS) != 0) return 0;
    const long long between = now_ns();
    return start >= 0 && between - start >= length.tv_nsec &&
           nanosleep(&length, NULL) == 0 && now_ns() - between >= length.tv_nsec;
}

static void print_result(const char *name, int arguments) {
    printf("LINUX_PROGRAM: %s OK, %d argument, 1/8 is %.3f, " REGISTERS " %s, threads, pipes, fork, exec, signals, groups\n", name, arguments,
           0.125, has_registers() ? "kept" : "not available");
}

static const char *g_name;
static int g_arguments;

/* Not 0, so that whoever started the program can see that this number arrived */
#define SUCCESS 42

/* Runs in another thread, after the first one has ended. exit() ends the one that waits too. */
static void *report(void *argument) {
    (void)argument;
    print_result(g_name, g_arguments);
    exit(SUCCESS);
}

int main(int argc, char **argv) {
    int status = exec_started_as(argc, argv);
    if (status < 0) status = copies_started_as(argc, argv);
    if (status >= 0) return status;
    if (!sorted_numbers() || !large_memory() || !deep_stack() || !waits_last() ||
        (has_registers() && !registers_kept((unsigned long long)getpid()))) {
        printf("LINUX_PROGRAM: %s FAILED\n", argv[0]);
        return 1;
    }
    const char *failed = threads_failed_step();
    if (!failed) failed = locks_failed_step();
    /* init allows real-time priorities to every second program, or to none */
#ifndef BH_BUDGET_REQUIRED
#define BH_BUDGET_REQUIRED 0
#endif
    const char last = argv[0][strlen(argv[0]) - 1U];
    if (!failed) failed = schedule_failed_step(!BH_BUDGET_REQUIRED && last >= '0' && last <= '9' && (last - '0') % 2 != 0);
    if (!failed) failed = files_failed_step();
    if (!failed) failed = programs_failed_step();
    if (!failed) failed = copies_failed_step();
    if (!failed) failed = exec_failed_step();
    if (!failed) failed = signals_failed_step();
    if (!failed) failed = groups_failed_step();
    /* These take long. Of the programs that init starts, linux_hello_0 and so on, each does one. */
    const int part = last >= '0' && last <= '9' ? (last - '0') % 3 : -1;
    if (!failed && (part == 0 || part == -1)) failed = races_failed_step();
    if (!failed && (part == 1 || part == -1)) failed = frames_failed_step();
    if (!failed && (part == 2 || part == -1)) failed = code_failed_step();
    if (!failed && (part == 2 || part == -1)) failed = pages_failed_step();
    if (!failed && !programs_leave_child()) failed = "a child that is left";
    if (!failed && !files_wait_forever()) failed = "threads that wait for ever";
    if (failed) {
        printf("LINUX_PROGRAM: %s FAILED: %s\n", argv[0], failed);
        return 1;
    }
    g_name = argv[0];
    g_arguments = argc;
    return threads_end_from_another(report);
}
