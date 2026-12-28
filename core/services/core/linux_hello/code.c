#include "code.h"

#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>

#define PAGE 4096U
#define ROUNDS 300
#define LIMIT_S 8

typedef int (*function_t)(void);

static uint32_t *g_code;
static int g_round;  /* the function that is there returns this */
static int g_result; /* what it returned to the other thread */

static int get(const int *value) { return __atomic_load_n(value, __ATOMIC_ACQUIRE); }
static void set(int *value, int to) { __atomic_store_n(value, to, __ATOMIC_RELEASE); }

static time_t seconds(void) {
    struct timespec now = {0};
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec;
}

/* A function that returns the value, which is below 2048 */
static void write_function(uint32_t *code, uint32_t value) {
#if defined(__x86_64__)
    const uint32_t instructions[2] = {0xB8U | value << 8, 0xC3U << 8}; /* mov eax; ret */
#elif defined(__aarch64__)
    const uint32_t instructions[2] = {0x52800000U | value << 5, 0xD65F03C0U}; /* mov w0; ret */
#elif defined(__arm__)
    const uint32_t instructions[2] = {0xE3000000U | (value >> 12) << 16 | (value & 0xFFFU),
                                      0xE12FFF1EU}; /* movw r0; bx lr */
#else
    const uint32_t instructions[2] = {0x00000513U | value << 20, 0x00008067U}; /* li a0; ret */
#endif
    memcpy(code, instructions, sizeof(instructions));
}

static int call(void) {
#if defined(__aarch64__)
    __asm__ volatile("isb"); /* a CPU may have fetched the old instructions already */
#elif defined(__arm__)
    __asm__ volatile("isb");
#endif
    function_t function;
    memcpy(&function, &g_code, sizeof(function));
    return function();
}

static void *executes(void *argument) {
    for (int seen = 0; seen < ROUNDS;) {
        const int round = get(&g_round);
        if (round == seen) continue; /* never in the kernel, which could hide a mistake */
        if (round < 0) break;
        seen = round;
        set(&g_result, call() == round ? round : -1);
    }
    return argument;
}

static int changes_arrive(void) {
    pthread_t thread;
    int ok = pthread_create(&thread, NULL, executes, NULL) == 0;
    if (!ok) return 0;
    for (int round = 1; ok && round <= ROUNDS; ++round) {
        ok = mprotect(g_code, PAGE, PROT_READ | PROT_WRITE) == 0;
        if (!ok) break;
        write_function(g_code, (uint32_t)round);
        /* Before or after the change of rights, as programs do both */
        if (round % 2 == 0) __builtin___clear_cache((char *)g_code, (char *)(g_code + 2));
        ok = mprotect(g_code, PAGE, PROT_READ | PROT_EXEC) == 0;
        if (round % 2 != 0) __builtin___clear_cache((char *)g_code, (char *)(g_code + 2));
        if (ok && round % 3 == 0) ok = call() == round;
        const time_t end = seconds() + LIMIT_S;
        set(&g_round, round);
        while (ok && get(&g_result) != round) {
            ok = get(&g_result) >= 0 && seconds() <= end;
            (void)sched_yield();
        }
    }
    if (!ok) set(&g_round, -1);
    return pthread_join(thread, NULL) == 0 && ok;
}

const char *code_failed_step(void) {
    void *page = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (page == MAP_FAILED) return "memory for code";
    g_code = page;
    g_round = g_result = 0;
    const int ok = changes_arrive();
    return munmap(page, PAGE) == 0 && ok ? NULL : "code that another thread changed";
}
