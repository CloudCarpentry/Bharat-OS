#include "pages.h"

#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PAGE 4096U
#define WRITERS 3U
#define ROUNDS 100
#define FORKS 20
#define LOOKS 2000
#define LIMIT_S 8
#define MARK 0x80000000U /* no writer gets this far */

/* Each writer has a word in the same page, and one in a page of its own */
typedef struct {
    uint32_t together[PAGE / sizeof(uint32_t)];
    uint32_t alone[WRITERS][PAGE / sizeof(uint32_t)];
} pages_t;

static pages_t *g_pages;
static int g_may_write;
static int g_stop;

static uint32_t get(const uint32_t *value) { return __atomic_load_n(value, __ATOMIC_ACQUIRE); }

static time_t seconds(void) {
    struct timespec now = {0};
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec;
}

/* The write is repeated once it is allowed again */
static void wait_for_right(int signal) {
    (void)signal;
    while (!__atomic_load_n(&g_may_write, __ATOMIC_ACQUIRE)) (void)sched_yield();
}

/* Never in the kernel by itself, which could hide a mistake */
static void *writes(void *argument) {
    const uint32_t me = (uint32_t)(uintptr_t)argument;
    for (uint32_t i = 1U; !__atomic_load_n(&g_stop, __ATOMIC_ACQUIRE); ++i) {
        __atomic_store_n(&g_pages->together[me], i % MARK, __ATOMIC_RELEASE);
        __atomic_store_n(&g_pages->alone[me][0], i % MARK, __ATOMIC_RELEASE);
    }
    return NULL;
}

static void read_all(uint32_t values[2U * WRITERS]) {
    for (uint32_t i = 0U; i < WRITERS; ++i) {
        values[2U * i] = get(&g_pages->together[i]);
        values[2U * i + 1U] = get(&g_pages->alone[i][0]);
    }
}

static int nothing_changes(void) {
    uint32_t before[2U * WRITERS];
    uint32_t after[2U * WRITERS];
    read_all(before);
    for (int look = 0; look < LOOKS; ++look) {
        read_all(after);
        for (uint32_t i = 0U; i < 2U * WRITERS; ++i) if (before[i] != after[i]) return 0;
    }
    return 1;
}

static int all_go_on(void) {
    uint32_t before[2U * WRITERS];
    uint32_t after[2U * WRITERS];
    read_all(before);
    const time_t end = seconds() + LIMIT_S;
    for (uint32_t i = 0U; i < 2U * WRITERS;) {
        read_all(after);
        if (after[i] != before[i]) ++i;
        else if (seconds() > end) return 0;
        else (void)sched_yield();
    }
    return 1;
}

/* Once mprotect() has returned, no CPU may still write */
static int rights_end_everywhere(void) {
    for (int round = 0; round < ROUNDS; ++round) {
        __atomic_store_n(&g_may_write, 0, __ATOMIC_RELEASE);
        if (mprotect(g_pages, sizeof(*g_pages), PROT_READ) != 0) return 0;
        const int ok = nothing_changes();
        if (mprotect(g_pages, sizeof(*g_pages), PROT_READ | PROT_WRITE) != 0) return 0;
        __atomic_store_n(&g_may_write, 1, __ATOMIC_RELEASE);
        if (!ok || (round % 10 == 0 && !all_go_on())) return 0;
    }
    return 1;
}

/* Neither sees what the other writes from fork() on */
static int child_is_apart(void) {
    if (!nothing_changes()) return 0;
    for (uint32_t i = 0U; i < WRITERS; ++i) {
        g_pages->together[i] = MARK;
        g_pages->alone[i][0] = MARK;
    }
    const pid_t grandchild = fork();
    if (grandchild < 0) return 0;
    if (grandchild == 0) {
        g_pages->together[0] = 1U;
        _exit(g_pages->alone[0][0] == MARK && g_pages->together[1] == MARK ? 0 : 1);
    }
    int status = -1;
    return waitpid(grandchild, &status, 0) == grandchild && status == 0 &&
           g_pages->together[0] == MARK;
}

static int copies_are_apart(void) {
    for (int i = 0; i < FORKS; ++i) {
        const pid_t child = fork();
        if (child < 0) return 0;
        if (child == 0) _exit(child_is_apart() ? 0 : 1);
        uint32_t values[2U * WRITERS];
        int ok = all_go_on();
        int status = -1;
        ok = waitpid(child, &status, 0) == child && status == 0 && ok;
        read_all(values);
        for (uint32_t j = 0U; j < 2U * WRITERS; ++j) ok = ok && values[j] < MARK;
        if (!ok) return 0;
    }
    return 1;
}

const char *pages_failed_step(void) {
    void *memory = mmap(NULL, sizeof(pages_t), PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    struct sigaction action = {.sa_handler = wait_for_right};
    struct sigaction before;
    if (memory == MAP_FAILED || sigaction(SIGSEGV, &action, &before) != 0) return "memory for pages";
    g_pages = memory;
    g_may_write = 1;
    g_stop = 0;
    pthread_t threads[WRITERS];
    uint32_t started = 0U;
    while (started < WRITERS && pthread_create(&threads[started], NULL, writes,
                                               (void *)(uintptr_t)started) == 0) ++started;
    const char *failed = started == WRITERS && all_go_on() ? NULL : "threads that write";
    if (!failed && !rights_end_everywhere()) failed = "a write after mprotect() took the right away";
    if (!failed && !copies_are_apart()) failed = "a copy while threads write";
    __atomic_store_n(&g_may_write, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&g_stop, 1, __ATOMIC_RELEASE);
    while (started > 0U) (void)pthread_join(threads[--started], NULL);
    (void)sigaction(SIGSEGV, &before, NULL);
    return munmap(memory, sizeof(pages_t)) == 0 ? failed : "the end of the pages";
}
