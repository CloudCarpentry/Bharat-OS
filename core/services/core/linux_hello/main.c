/* An ordinary C program for Linux, compiled and linked against the C library of the build
 * machine. The file that runs on Bharat-OS is the one that runs on Linux. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "threads.h"

#define SMALL_COUNT 1000
#define LARGE_BYTES (4U * 1024U * 1024U) /* malloc() asks the kernel for a mapping */
#define AVX_TURNS 20000000UL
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
__attribute__((target("avx"))) static int avx_kept(unsigned long long mark) {
    const unsigned long long pattern[4] = {
        mark, 0xFEDCBA9876543210ULL, 0x5555AAAA5555AAAAULL, 0xC3C33C3CC3C33C3CULL};
    unsigned long long first[4];
    unsigned long long last[4];
    unsigned long turns = AVX_TURNS;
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

static const char *g_name;
static int g_arguments;
static int g_has_avx;

/* Runs in another thread, after the first one has ended. exit() ends the one that waits too. */
static void *report(void *argument) {
    (void)argument;
    printf("LINUX_PROGRAM: %s OK, %d argument, 1/8 is %.3f, AVX %s, threads\n", g_name, g_arguments,
           0.125, g_has_avx ? "kept" : "not available");
    exit(0);
}

int main(int argc, char **argv) {
    const int has_avx = __builtin_cpu_supports("avx");
    if (!sorted_numbers() || !large_memory() || !deep_stack() || (has_avx && !avx_kept((unsigned long long)getpid()))) {
        printf("LINUX_PROGRAM: %s FAILED\n", argv[0]);
        return 1;
    }
    const char *failed = threads_failed_step();
    if (failed) {
        printf("LINUX_PROGRAM: %s FAILED: %s\n", argv[0], failed);
        return 1;
    }
    g_name = argv[0];
    g_arguments = argc;
    g_has_avx = has_avx;
    return threads_end_from_another(report);
}
