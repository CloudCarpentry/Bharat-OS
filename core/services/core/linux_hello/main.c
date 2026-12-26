/* An ordinary C program for Linux, compiled and linked against the C library of the build
 * machine. The file that runs on Bharat-OS is the one that runs on Linux. */
#include <stdio.h>
#include <stdlib.h>

#define SMALL_COUNT 1000
#define LARGE_BYTES (4U * 1024U * 1024U) /* malloc() asks the kernel for a mapping */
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

int main(int argc, char **argv) {
    if (!sorted_numbers() || !large_memory() || !deep_stack()) {
        printf("LINUX_PROGRAM: %s FAILED\n", argv[0]);
        return 1;
    }
    printf("LINUX_PROGRAM: %s OK, %d argument, 1/8 is %.3f\n", argv[0], argc, 0.125);
    return 0;
}
