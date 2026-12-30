#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdlib.h>
#include <time.h>

#include "thread_backend.h"

/* The threads of the computer that a hosted program is built for */

typedef struct {
    void (*function)(void *);
    void *argument;
} start_t;

static pthread_t g_threads[BH_THREAD_BACKEND_THREADS];
static start_t g_starts[BH_THREAD_BACKEND_THREADS];

static void *run(void *argument) {
    const start_t *start = argument;
    start->function(start->argument);
    return NULL;
}

int bh_thread_backend_start(uint32_t place, void (*function)(void *), void *argument,
                            size_t stack_size) {
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) != 0) return BH_THREAD_BACKEND_NO_MEMORY;
    if (stack_size == 0u) stack_size = 65536u;
    if (stack_size < (size_t)PTHREAD_STACK_MIN) stack_size = (size_t)PTHREAD_STACK_MIN;
    /* Some systems accept whole pages only */
    int failed = pthread_attr_setstacksize(&attributes, (stack_size + 0xffffu) & ~(size_t)0xffffu);
    g_starts[place] = (start_t){.function = function, .argument = argument};
    if (failed == 0) failed = pthread_create(&g_threads[place], &attributes, run, &g_starts[place]);
    (void)pthread_attr_destroy(&attributes);
    if (failed == 0) return BH_THREAD_BACKEND_OK;
    return failed == EAGAIN ? BH_THREAD_BACKEND_NO_MEMORY : BH_THREAD_BACKEND_FAILED;
}

int bh_thread_backend_join(uint32_t place) {
    return pthread_join(g_threads[place], NULL) == 0 ? BH_THREAD_BACKEND_OK
                                                     : BH_THREAD_BACKEND_FAILED;
}

void bh_thread_backend_exit(void) { pthread_exit(NULL); }

uint64_t bh_thread_backend_now_ns(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) abort();
    return (uint64_t)now.tv_sec * UINT64_C(1000000000) + (uint64_t)now.tv_nsec;
}

/* One queue for all words is slow with many threads, and correct everywhere */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_woken = PTHREAD_COND_INITIALIZER;

int bh_thread_backend_wait(const uint32_t *word, uint32_t expected, uint64_t timeout_ns) {
    int failed = 0;
    struct timespec until;
    if (timeout_ns != BH_THREAD_BACKEND_FOREVER) {
        /* Long waits end early, and the caller looks at the clock */
        if (timeout_ns > UINT64_C(1000000000)) timeout_ns = UINT64_C(1000000000);
        if (clock_gettime(CLOCK_REALTIME, &until) != 0) return BH_THREAD_BACKEND_FAILED;
        until.tv_nsec += (long)timeout_ns;
        if (until.tv_nsec >= 1000000000L) {
            until.tv_nsec -= 1000000000L;
            until.tv_sec += 1;
        }
    }
    (void)pthread_mutex_lock(&g_lock);
    if (__atomic_load_n(word, __ATOMIC_SEQ_CST) == expected)
        failed = timeout_ns == BH_THREAD_BACKEND_FOREVER
                     ? pthread_cond_wait(&g_woken, &g_lock)
                     : pthread_cond_timedwait(&g_woken, &g_lock, &until);
    (void)pthread_mutex_unlock(&g_lock);
    if (failed == 0) return BH_THREAD_BACKEND_OK;
    return failed == ETIMEDOUT ? BH_THREAD_BACKEND_TIMEOUT : BH_THREAD_BACKEND_FAILED;
}

int bh_thread_backend_wake(const uint32_t *word, uint32_t threads) {
    (void)word;
    (void)threads;
    (void)pthread_mutex_lock(&g_lock);
    (void)pthread_cond_broadcast(&g_woken);
    (void)pthread_mutex_unlock(&g_lock);
    return BH_THREAD_BACKEND_OK;
}

/* The threads of the computer have no priorities here, so the lock is only a lock */
uint32_t bh_thread_backend_number(void) {
    static uint32_t numbers;
    return __atomic_add_fetch(&numbers, 1u, __ATOMIC_RELAXED);
}

int bh_thread_backend_lock(uint32_t *word, uint32_t expected, uint64_t timeout_ns) {
    const int waited = bh_thread_backend_wait(word, expected, timeout_ns);
    return waited == BH_THREAD_BACKEND_OK ? BH_THREAD_BACKEND_AGAIN : waited;
}

int bh_thread_backend_unlock(uint32_t *word) {
    __atomic_store_n(word, 0u, __ATOMIC_SEQ_CST);
    return bh_thread_backend_wake(word, UINT32_MAX);
}
