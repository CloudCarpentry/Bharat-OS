#include "locks.h"

#include <errno.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* All threads have the same priority here, because programs cannot change it yet. So this shows
 * that the locks work, and not that anybody runs earlier. */

#define WORKERS 4
#define ROUNDS 2000
#define SIGNALS 100
#define LONG_NS 20000000L
#define FREE_WORD 0U

static pthread_mutex_t g_lock;
static int g_counter; /* only changed under the lock */
static uint32_t g_word;
static int g_ready;
static int g_signals;

static int get(const int *value) { return __atomic_load_n(value, __ATOMIC_ACQUIRE); }
static void add(int *value) { (void)__atomic_fetch_add(value, 1, __ATOMIC_ACQ_REL); }
static uint32_t word(void) { return __atomic_load_n(&g_word, __ATOMIC_ACQUIRE); }

static void nap(void) {
    const struct timespec length = {.tv_nsec = LONG_NS};
    (void)nanosleep(&length, NULL);
}

/* 0, or the number of the error */
static int futex(uint32_t *address, int operation) {
    return syscall(SYS_futex, address, operation | FUTEX_PRIVATE_FLAG, 0, NULL, NULL, 0) == 0
               ? 0 : errno;
}

static uint32_t own_number(void) { return (uint32_t)syscall(SYS_gettid); }

/* As a C library does it: without the kernel if nobody waits */
static int take(uint32_t *address) {
    uint32_t is_free = FREE_WORD;
    return __atomic_compare_exchange_n(address, &is_free, own_number(), 0, __ATOMIC_ACQUIRE,
                                       __ATOMIC_RELAXED) ? 0 : futex(address, FUTEX_LOCK_PI);
}

static int leave(uint32_t *address) {
    uint32_t own = own_number();
    return __atomic_compare_exchange_n(address, &own, FREE_WORD, 0, __ATOMIC_RELEASE,
                                       __ATOMIC_RELAXED) ? 0 : futex(address, FUTEX_UNLOCK_PI);
}

static int init_lock(pthread_mutex_t *lock, int type) {
    pthread_mutexattr_t options;
    return pthread_mutexattr_init(&options) == 0 &&
           pthread_mutexattr_settype(&options, type) == 0 &&
           pthread_mutexattr_setprotocol(&options, PTHREAD_PRIO_INHERIT) == 0 &&
           pthread_mutex_init(lock, &options) == 0;
}

static void *counts(void *argument) {
    for (int i = 0; i < ROUNDS; ++i) {
        if (i % 8 == 0) {
            const int result = pthread_mutex_trylock(&g_lock);
            if (result == EBUSY) continue;
            if (result != 0) return NULL;
        } else if (pthread_mutex_lock(&g_lock) != 0) {
            return NULL;
        }
        const int before = g_counter;
        if (i % 64 == 1) (void)sched_yield(); /* so that others find it taken */
        g_counter = before + 1;
        add((int *)argument);
        if (pthread_mutex_unlock(&g_lock) != 0) return NULL;
    }
    return argument;
}

static int one_at_a_time(void) {
    pthread_t threads[WORKERS];
    int expected = 0;
    int ok = init_lock(&g_lock, PTHREAD_MUTEX_NORMAL);
    g_counter = 0;
    for (int i = 0; i < WORKERS; ++i)
        if (pthread_create(&threads[i], NULL, counts, &expected) != 0) return 0;
    for (int i = 0; i < WORKERS; ++i) {
        void *result = NULL;
        ok = pthread_join(threads[i], &result) == 0 && result == &expected && ok;
    }
    return ok && g_counter == expected && pthread_mutex_destroy(&g_lock) == 0;
}

static int mistakes_are_told(void) {
    pthread_mutex_t lock;
    g_word = FREE_WORD;
    int ok = init_lock(&lock, PTHREAD_MUTEX_ERRORCHECK) && pthread_mutex_lock(&lock) == 0 &&
             pthread_mutex_lock(&lock) == EDEADLK && pthread_mutex_unlock(&lock) == 0 &&
             pthread_mutex_unlock(&lock) == EPERM && pthread_mutex_destroy(&lock) == 0;
    /* The kernel also takes and frees a lock for which nobody waits */
    ok = ok && futex(&g_word, FUTEX_UNLOCK_PI) == EPERM && futex(&g_word, FUTEX_TRYLOCK_PI) == 0 &&
         word() == own_number() && futex(&g_word, FUTEX_LOCK_PI) == EDEADLK &&
         futex(&g_word, FUTEX_UNLOCK_PI) == 0 && word() == FREE_WORD;
    ok = ok && futex(&g_word, FUTEX_LOCK_PI) == 0 && leave(&g_word) == 0;
    g_word = FUTEX_TID_MASK - 1U; /* no thread has this number */
    ok = ok && futex(&g_word, FUTEX_TRYLOCK_PI) == ESRCH && futex(&g_word, FUTEX_LOCK_PI) == ESRCH;
    g_word = FREE_WORD;
    return ok;
}

/* The kernel writes the word, and must not do so where the program may not */
static int memory_is_respected(void) {
    const size_t size = (size_t)sysconf(_SC_PAGESIZE);
    uint32_t *page = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (page == MAP_FAILED) return 0;
    int ok = futex(page, FUTEX_LOCK_PI) == 0 && *page == own_number(); /* the first touch */
    *page = FREE_WORD;
    /* A copy has its own word. Its number is another one. */
    const pid_t child = fork();
    if (child == 0)
        _exit(futex(page, FUTEX_LOCK_PI) == 0 && *page == own_number() ? 0 : 1);
    int status = -1;
    ok = child > 0 && waitpid(child, &status, 0) == child && status == 0 && *page == FREE_WORD && ok;
    ok = ok && mprotect(page, size, PROT_READ) == 0 && futex(page, FUTEX_LOCK_PI) == EFAULT &&
         *page == FREE_WORD;
    ok = munmap(page, size) == 0 && ok;
    return ok && futex(page, FUTEX_LOCK_PI) == EFAULT && futex(page, FUTEX_UNLOCK_PI) == EFAULT;
}

static void *takes_and_leaves(void *argument) {
    add(&g_ready);
    const int taken = take(&g_word);
    if (taken != 0) return (void *)(intptr_t)taken;
    const int has_it = (word() & FUTEX_TID_MASK) == own_number();
    return leave(&g_word) == 0 && has_it ? argument : NULL;
}

static void counts_signals(int signal) {
    (void)signal;
    add(&g_signals);
}

static void wait_until(const int *value, int wanted) {
    while (get(value) < wanted) (void)sched_yield();
}

/* The handler runs, and the thread then waits on. C libraries do not expect EINTR here. */
static int signals_do_not_end_the_wait(void) {
    struct sigaction action = {.sa_handler = counts_signals}; /* without SA_RESTART */
    struct sigaction before;
    pthread_t thread;
    void *result = NULL;
    g_ready = g_signals = 0;
    if (sigaction(SIGUSR1, &action, &before) != 0 || take(&g_word) != 0 ||
        pthread_create(&thread, NULL, takes_and_leaves, &g_ready) != 0) return 0;
    wait_until(&g_ready, 1);
    while ((word() & FUTEX_WAITERS) == 0U) (void)sched_yield();
    int ok = 1;
    for (int i = 1; ok && i <= SIGNALS; ++i) {
        ok = pthread_kill(thread, SIGUSR1) == 0;
        wait_until(&g_signals, i);
    }
    ok = leave(&g_word) == 0 && ok;
    ok = pthread_join(thread, &result) == 0 && result == &g_ready && ok;
    return sigaction(SIGUSR1, &before, NULL) == 0 && ok && word() == FREE_WORD;
}

static void *only_takes(void *lock) {
    (void)take(lock);
    return NULL;
}

static void *ends_with_the_lock(void *argument) {
    if (take(&g_word) != 0) return NULL;
    add(&g_ready);
    while ((word() & FUTEX_WAITERS) == 0U) (void)sched_yield();
    nap();
    return argument;
}

/* Who waits then gets the lock, with a bit that says what happened. Who comes later does not. */
static int holder_ends(void) {
    pthread_t thread;
    void *result = NULL;
    g_ready = 0;
    if (pthread_create(&thread, NULL, ends_with_the_lock, &g_ready) != 0) return 0;
    wait_until(&g_ready, 1);
    int ok = futex(&g_word, FUTEX_LOCK_PI) == 0 && (word() & FUTEX_OWNER_DIED) != 0U &&
             (word() & FUTEX_TID_MASK) == own_number();
    ok = pthread_join(thread, &result) == 0 && result == &g_ready && ok;
    ok = futex(&g_word, FUTEX_UNLOCK_PI) == 0 && word() == FREE_WORD && ok;
    if (pthread_create(&thread, NULL, only_takes, &g_word) != 0 ||
        pthread_join(thread, NULL) != 0) return 0;
    ok = futex(&g_word, FUTEX_TRYLOCK_PI) == ESRCH && futex(&g_word, FUTEX_LOCK_PI) == ESRCH && ok;
    g_word = FREE_WORD;
    return ok;
}

/* This thread waits for the other one, which then asks for what this one has */
static uint32_t g_second;
static void *closes_the_circle(void *argument) {
    if (take(&g_second) != 0) return NULL;
    add(&g_ready);
    while ((__atomic_load_n(&g_second, __ATOMIC_ACQUIRE) & FUTEX_WAITERS) == 0U) (void)sched_yield();
    nap(); /* the first thread sleeps by now */
    const int circle = futex(&g_word, FUTEX_LOCK_PI);
    return leave(&g_second) == 0 && circle == EDEADLK ? argument : NULL;
}

static int circle_is_found(void) {
    pthread_t thread;
    void *result = NULL;
    g_ready = 0;
    if (take(&g_word) != 0 || pthread_create(&thread, NULL, closes_the_circle, &g_ready) != 0)
        return 0;
    wait_until(&g_ready, 1);
    int ok = take(&g_second) == 0 && leave(&g_second) == 0;
    ok = leave(&g_word) == 0 && ok;
    return pthread_join(thread, &result) == 0 && result == &g_ready && ok;
}

const char *locks_failed_step(void) {
    if (!one_at_a_time()) return "a lock with priority inheritance";
    if (!mistakes_are_told()) return "mistakes with such a lock";
    if (!memory_is_respected()) return "such a lock in memory of other kinds";
    if (!signals_do_not_end_the_wait()) return "a signal while a thread waits for such a lock";
    if (!holder_ends()) return "a thread that ends with such a lock";
    if (!circle_is_found()) return "two threads that wait for each other";
    return NULL;
}
