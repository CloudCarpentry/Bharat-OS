#ifndef BHARAT_LIBC_CHECK_H
#define BHARAT_LIBC_CHECK_H

#include <bharat/libc/start.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <thread_check.h>

/*
 * A program that uses the C library of native programs (core/lib/bharatlibc) on the real
 * kernel: memory, output, time, threads and exit(). That the results of the functions are
 * right in every case is for the tests of the library, which run on Linux. Both sides are
 * here, because init and rt-supervisor each start another program for this.
 */

#define BH_LIBC_THREADS 3U
#define BH_LIBC_STACK 0x2000U
#define BH_LIBC_ROUNDS 60U
#define BH_LIBC_BLOCKS 8U
#define BH_LIBC_LARGE 0x9000U /* the heap needs more memory for some of these */

typedef struct {
    uint32_t index;
    uint32_t failed; /* the step, or 0 */
    uint64_t id;
    void *stack;
} bh_libc_worker_t;

static inline bool bh_libc_is_filled(const uint8_t *memory, size_t size, uint8_t value) {
    for (size_t i = 0; i < size; ++i) {
        if (memory[i] != value) return false;
    }
    return true;
}

/* Blocks of changing sizes, each full of a value that no other block has. All threads do
 * this at the same time. */
static __attribute__((unused)) void bh_libc_worker(void *argument) {
    bh_libc_worker_t *self = argument;
    struct { uint8_t *memory; size_t size; uint8_t value; } blocks[BH_LIBC_BLOCKS] = {0};
    uint32_t failed = 0U;
    for (uint32_t round = 0; round < BH_LIBC_ROUNDS + BH_LIBC_BLOCKS && failed == 0U; ++round) {
        const uint32_t i = (round * 5U) % BH_LIBC_BLOCKS;
        const size_t size = 1U + (round * 397U + self->index * 131U) % 700U;
        const uint8_t value = (uint8_t)(round * 4U + self->index + 1U);
        if (!bh_libc_is_filled(blocks[i].memory, blocks[i].size, blocks[i].value)) failed = 1U;
        if (round >= BH_LIBC_ROUNDS) {
            free(blocks[i].memory);
            continue;
        }
        if (round % 3U == 0U) {
            free(blocks[i].memory);
            blocks[i].memory = calloc(1U, size);
            if (blocks[i].memory == NULL || !bh_libc_is_filled(blocks[i].memory, size, 0U))
                failed = 2U;
        } else {
            uint8_t *memory = realloc(blocks[i].memory, size);
            const size_t kept = size < blocks[i].size ? size : blocks[i].size;
            if (memory == NULL || !bh_libc_is_filled(memory, kept, blocks[i].value)) failed = 3U;
            if (memory != NULL) blocks[i].memory = memory;
        }
        if (failed != 0U) break;
        (void)memset(blocks[i].memory, value, size);
        blocks[i].size = size;
        blocks[i].value = value;

        char text[24];
        const int length = snprintf(text, sizeof(text), "%u/%u", self->index, round);
        char *end = NULL;
        if (strtoul(text, &end, 10) != self->index || *end != '/' ||
            strtoul(end + 1, &end, 10) != round || end != text + length) failed = 4U;
    }
    self->failed = failed;
}

static inline int32_t bh_libc_check_threads(uint32_t me, uint64_t online, uint32_t home) {
    bh_libc_worker_t *workers = calloc(BH_LIBC_THREADS, sizeof(*workers));
    if (workers == NULL) return 111;
    for (uint32_t i = 0; i < BH_LIBC_THREADS; ++i) {
        bh_libc_worker_t *worker = &workers[i];
        *worker = (bh_libc_worker_t){.index = i, .failed = 100U, .stack = malloc(BH_LIBC_STACK)};
        if (worker->stack == NULL) return 112;
        long status = bh_thread_run(me, bh_libc_worker, worker, worker->stack, BH_LIBC_STACK,
                                    bh_thread_cpu(online, home, i), BH_PROCESS_PRIORITY_TASK,
                                    &worker->id);
        /* Where CPUs are partitioned, some refuse the thread */
        if (status != 0)
            status = bh_thread_run(me, bh_libc_worker, worker, worker->stack, BH_LIBC_STACK, 0U,
                                   BH_PROCESS_PRIORITY_TASK, &worker->id);
        if (status != 0) return 113;
    }
    for (uint32_t i = 0; i < BH_LIBC_THREADS; ++i) {
        if (bh_thread_join(me, workers[i].id) != 0) return 114;
        if (workers[i].failed != 0U) return 115 + (int32_t)workers[i].failed;
        free(workers[i].stack);
    }
    free(workers);
    return 0;
}

static __attribute__((unused)) int bh_libc_compare(const void *a, const void *b) {
    const uint32_t left = *(const uint32_t *)a;
    const uint32_t right = *(const uint32_t *)b;
    return (left > right) - (left < right);
}

/* What depends on the architecture: variable arguments, 64-bit division, and the bits of a
 * floating point number */
static inline int32_t bh_libc_check_text(void) {
    char text[96];
    volatile uint64_t largest = UINT64_MAX;
    const int length = snprintf(text, sizeof(text), "%d %s %llu %llx %c", -5, "text",
                                (unsigned long long)largest,
                                (unsigned long long)(largest / 10U + largest % 1000U), 'c');
    const char expected[] = "-5 text 18446744073709551615 1999999999999c00 c";
    if (strcmp(text, expected) != 0 || length != (int)sizeof(expected) - 1) return 121;
#if !defined(__riscv) || __riscv_xlen != 32
    /* The kernel for 32-bit RISC-V does not keep the floating point registers of programs */
    volatile double number = -1234.56789;
    volatile double small = 1.23456789e-6;
    (void)snprintf(text, sizeof(text), "%.3f %g", number, small);
    if (strcmp(text, "-1234.568 1.23457e-06") != 0) return 126;
#endif

    uint32_t values[40];
    for (uint32_t i = 0; i < 40U; ++i) values[i] = (i * 23U) % 40U;
    qsort(values, 40U, sizeof(values[0]), bh_libc_compare);
    for (uint32_t i = 0; i < 40U; ++i) {
        if (values[i] != i) return 122;
    }
    errno = 0;
    if (strtol("99999999999999999999", NULL, 10) <= 0 || errno != ERANGE) return 123;
    return 0;
}

static inline int32_t bh_libc_check_time(void) {
    struct timespec before;
    struct timespec after;
    const struct timespec pause = {.tv_sec = 0, .tv_nsec = 3000000};
    if (clock_gettime(CLOCK_MONOTONIC, &before) != 0 || nanosleep(&pause, NULL) != 0 ||
        clock_gettime(CLOCK_MONOTONIC, &after) != 0) return 124;
    return (after.tv_sec - before.tv_sec) * 1000000000 + after.tv_nsec - before.tv_nsec >=
                   pause.tv_nsec ? 0 : 125;
}

/* The heap gets memory from the kernel and gives it back */
static inline int32_t bh_libc_check_memory(uint32_t me) {
    bh_process_memory_t first = {0};
    bh_process_memory_t now = {0};
    errno = 0;
    volatile size_t impossible = (size_t)-1;
    if (malloc(impossible) != NULL || errno != ENOMEM) return 131;
    impossible = 0x20000000U; /* more than the heap may have */
    if (malloc(impossible) != NULL) return 132;
    for (uint32_t round = 0; round < 5U; ++round) {
        uint8_t *blocks[3];
        for (uint32_t i = 0; i < 3U; ++i) {
            blocks[i] = malloc(BH_LIBC_LARGE);
            if (blocks[i] == NULL) return 133;
            (void)memset(blocks[i], (int)(i + 1U), BH_LIBC_LARGE);
        }
        for (uint32_t i = 0; i < 3U; ++i) {
            if (!bh_libc_is_filled(blocks[i], BH_LIBC_LARGE, (uint8_t)(i + 1U))) return 134;
            free(blocks[i]);
        }
        if (!bh_limit_query(me, &now)) return 135;
        if (round < 2U) first = now; /* the heap keeps one of its regions, and it got larger */
        if (now.used != first.used) return 136;
    }
    return 0;
}

/* ---- The program ---- */

/* interface/sdk/examples/threads/main.c, which knows only the public headers of the SDK */
int bh_sdk_threads_example(void);

static bh_share_child_t bh_libc_self;

/* Called by exit() */
static __attribute__((unused)) void bh_libc_last(void) {
    (void)bh_share_report(&bh_libc_self, BH_BOOTSTRAP_EVENT_READY, BH_THREAD_MSG_ENDING);
}

/* Returns the step that failed. If all is well it calls exit(). */
static inline int32_t bh_libc_run_child(const bh_share_child_t *self, uint64_t online,
                                        uint32_t home) {
    uint32_t message = 0;
    uint32_t length = 0;
    uint32_t none = 0;
    bh_libc_self = *self;
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, 0)) return 101;
    if (ipc_endpoint_receive(self->receive_cap, &message, sizeof(message), &length,
                             BH_SHARE_TICKS, &none) != 0) return 102;
    int32_t step = bh_libc_check_text();
    if (step == 0) step = bh_libc_check_time();
    if (step == 0) step = bh_libc_check_memory(self->process_cap);
    if (step == 0) step = bh_libc_check_threads(self->process_cap, online, home);
    if (step == 0 && (step = bh_sdk_threads_example()) != 0) step += 140;
    if (step != 0) return step;
    if (atexit(bh_libc_last) != 0) return 103;
    if (printf("LIBC_CHECK: program on CPU %u\n", (unsigned)home) <= 0) return 104;
    exit(EXIT_SUCCESS);
}

/* ---- The program that starts it ---- */

/* Returns 0, or the step that failed. The caller then reaps the other program. */
static inline int32_t bh_libc_run_parent(const bh_share_parent_t *p) {
    bh_process_objects_t objects = {0};
    bh_process_image_result_t info = {0};
    if (!bh_share_child_says(p, 0U)) return 81;
    if (!bh_limit_query_objects(p->process_cap, &objects) ||
        !bh_limit_set_objects(p->process_cap, objects.endpoint_limit, objects.process_limit,
                              BH_LIBC_THREADS + 1U)) return 82;
    if (!bh_share_tell(p, 1U, 0U)) return 83;
    if (!bh_share_child_says(p, BH_THREAD_MSG_ENDING)) return 84;
    for (uint32_t tick = 0; bh_shared_invoke(p->process_cap, BH_PROCESS_OP_QUERY, 0, &info) == 0;
         ++tick) {
        if (tick == BH_SHARE_TICKS) return 85;
        bh_share_sleep();
    }
    return 0;
}

#endif
