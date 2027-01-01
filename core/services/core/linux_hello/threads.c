#include "threads.h"

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define WORKERS 3
#define ROUNDS 2000
#define CALLS 50
#define UNKNOWN_CALL 1000L
#define ONE_AFTER_ANOTHER 40
#define BLOCK_BYTES 100000U
#define WAIT_NS 20000000L
#define WAIT_MAX_NS 5000000000LL

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_changed = PTHREAD_COND_INITIALIZER;
static pthread_barrier_t g_barrier;
static int g_counter; /* only changed under the lock */
static int g_turn;
static _Thread_local int t_number = -1;

static long long now_ns(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return -1;
    return now.tv_sec * 1000000000LL + now.tv_nsec;
}

/* Memory from malloc() in every thread, which C libraries take from another heap for each */
static int own_memory(int number) {
    unsigned char *block = malloc(BLOCK_BYTES);
    if (!block) return 0;
    memset(block, number, BLOCK_BYTES);
    sched_yield();
    int ok = 1;
    for (size_t i = 0; i < BLOCK_BYTES; ++i) ok = ok && block[i] == (unsigned char)number;
    free(block);
    return ok;
}

/* Each waits until it is its turn, and then lets the next one go on */
static void take_turns(int number) {
    pthread_mutex_lock(&g_lock);
    while (g_turn != number) pthread_cond_wait(&g_changed, &g_lock);
    ++g_turn;
    pthread_cond_broadcast(&g_changed);
    pthread_mutex_unlock(&g_lock);
}

/* Calls that the kernel serves on whatever CPU the thread is on. Each thread has its own number
 * and its own signal mask there too, and time does not go back. */
static int own_calls(int number) {
    sigset_t mask, before;
    sigemptyset(&mask);
    sigaddset(&mask, SIGUSR1);
    if (number % 2 != 0) sigaddset(&mask, SIGUSR2);
    if (pthread_sigmask(SIG_SETMASK, &mask, &before) != 0) return 0;
    const long thread = syscall(SYS_gettid);
    int ok = thread != (long)getpid();
    for (int i = 0; i < CALLS && ok; ++i) {
        const long long start = now_ns();
        sched_yield();
        ok = syscall(SYS_gettid) == thread && pthread_sigmask(SIG_BLOCK, NULL, &mask) == 0 &&
             sigismember(&mask, SIGUSR1) == 1 && sigismember(&mask, SIGUSR2) == number % 2 &&
             now_ns() >= start && syscall(UNKNOWN_CALL) == -1 && errno == ENOSYS;
    }
    return ok && pthread_sigmask(SIG_SETMASK, &before, NULL) == 0;
}

static void *worker(void *argument) {
    const int number = (int)(size_t)argument;
    if (t_number != -1) return NULL;
    t_number = number;
    pthread_barrier_wait(&g_barrier);
    for (int i = 0; i < ROUNDS; ++i) {
        pthread_mutex_lock(&g_lock);
        ++g_counter;
        pthread_mutex_unlock(&g_lock);
    }
    if (!own_memory(number + 1) || !own_calls(number)) return NULL;
    take_turns(number);
    return t_number == number ? (void *)(size_t)(number + 100) : NULL;
}

static int together(void) {
    pthread_t threads[WORKERS];
    if (pthread_barrier_init(&g_barrier, NULL, WORKERS) != 0) return 0;
    for (int i = 0; i < WORKERS; ++i) {
        if (pthread_create(&threads[i], NULL, worker, (void *)(size_t)i) != 0) return 0;
    }
    int ok = 1;
    for (int i = 0; i < WORKERS; ++i) {
        void *result = NULL;
        ok = pthread_join(threads[i], &result) == 0 && result == (void *)(size_t)(i + 100) && ok;
    }
    return ok && g_counter == WORKERS * ROUNDS && g_turn == WORKERS && t_number == -1;
}

static void *add_one(void *argument) {
    ++*(int *)argument;
    return argument;
}

/* More than may exist at the same time, so the place of each has to come back */
static int one_after_another(void) {
    int count = 0;
    for (int i = 0; i < ONE_AFTER_ANOTHER; ++i) {
        pthread_t thread;
        if (pthread_create(&thread, NULL, add_one, &count) != 0) return 0;
        if (pthread_join(thread, NULL) != 0) return 0;
    }
    return count == ONE_AFTER_ANOTHER;
}

static int took_about(long long start) {
    const long long passed = now_ns() - start;
    return passed >= WAIT_NS && passed < WAIT_MAX_NS;
}

/* Nobody signals, so this ends with the time. Programs give the point in time, not the length. */
static int waits_end_in_time(void) {
    pthread_condattr_t clock;
    pthread_cond_t never;
    struct timespec end;
    const struct timespec length = {.tv_nsec = WAIT_NS};
    if (pthread_condattr_init(&clock) != 0 ||
        pthread_condattr_setclock(&clock, CLOCK_MONOTONIC) != 0 ||
        pthread_cond_init(&never, &clock) != 0) return 0;
    long long start = now_ns();
    clock_gettime(CLOCK_MONOTONIC, &end);
    end.tv_nsec += WAIT_NS;
    if (end.tv_nsec >= 1000000000L) {
        end.tv_nsec -= 1000000000L;
        ++end.tv_sec;
    }
    pthread_mutex_lock(&g_lock);
    const int result = pthread_cond_timedwait(&never, &g_lock, &end);
    pthread_mutex_unlock(&g_lock);
    if (result != ETIMEDOUT || !took_about(start)) return 0;
    start = now_ns();
    return nanosleep(&length, NULL) == 0 && took_about(start);
}

const char *threads_failed_step(void) {
    if (!together()) return "threads together";
    if (!one_after_another()) return "threads one after another";
    if (!waits_end_in_time()) return "waiting for a time";
    return NULL;
}

static void *wait_forever(void *argument) {
    pthread_mutex_lock(&g_lock); /* the first thread has it and never gives it back */
    return argument;
}

static void *sleep_forever(void *argument) {
    const struct timespec hour = {.tv_sec = 3600};
    while (nanosleep(&hour, NULL) == 0) {}
    return argument;
}

static pthread_t g_first;
static void *(*g_last)(void *);

/* exit() takes away the tables that pthread_exit() reads in a static program, and abort() ends
 * the program if both run at the same time. So the first thread has to be gone before. */
static void *after_first(void *argument) {
    if (pthread_join(g_first, NULL) != 0) return NULL;
    return g_last(argument);
}

int threads_end_from_another(void *(*last)(void *)) {
    pthread_t thread;
    g_first = pthread_self();
    g_last = last;
    pthread_mutex_lock(&g_lock);
    if (pthread_create(&thread, NULL, wait_forever, NULL) != 0) return 1;
    if (pthread_create(&thread, NULL, sleep_forever, NULL) != 0) return 1;
    if (pthread_create(&thread, NULL, after_first, NULL) != 0) return 1;
    pthread_exit(NULL);
}
