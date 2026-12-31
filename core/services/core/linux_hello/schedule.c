#define _GNU_SOURCE
#include "schedule.h"

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define LOW 1
#define MEDIUM 2
#define HIGH 3
#define MAX_THREADS 32
#define WAIT_NAPS 25 /* longer than a turn of SCHED_RR here */
#define NAP_NS 1000000L
#define LIMIT_NAPS 3000

static pthread_mutex_t g_lock;
static int g_has_lock, g_go, g_runs, g_stop, g_too_late;
static unsigned g_steps; /* of the thread that has the lock */

static int get(const int *value) { return __atomic_load_n(value, __ATOMIC_ACQUIRE); }
static void set(int *value, int to) { __atomic_store_n(value, to, __ATOMIC_RELEASE); }

static void nap(void) {
    const struct timespec length = {.tv_nsec = NAP_NS};
    (void)nanosleep(&length, NULL);
}

static int set_own(int policy, int priority) {
    const struct sched_param wanted = {.sched_priority = priority};
    return sched_setscheduler(0, policy, &wanted) == 0 ? 0 : errno;
}

static int has(pid_t thread, int policy, int priority) {
    struct sched_param found = {.sched_priority = -1};
    return sched_getscheduler(thread) == policy && sched_getparam(thread, &found) == 0 &&
           found.sched_priority == priority;
}

static int answers(void) {
    const int most = sched_get_priority_max(SCHED_FIFO);
    return sched_get_priority_min(SCHED_FIFO) == 1 && most > HIGH &&
           sched_get_priority_max(SCHED_RR) == most && sched_get_priority_max(SCHED_OTHER) == 0 &&
           sched_get_priority_max(1000) == -1 && errno == EINVAL &&
           set_own(SCHED_FIFO, most + 1) == EINVAL && set_own(SCHED_FIFO, 0) == EINVAL &&
           set_own(SCHED_OTHER, 1) == EINVAL && set_own(1000, 1) == EINVAL &&
           set_own(SCHED_OTHER, 0) == 0 && has(0, SCHED_OTHER, 0) && has(getpid(), SCHED_OTHER, 0);
}

static int start(pthread_t *thread, int policy, int priority, void *(*run)(void *)) {
    const struct sched_param wanted = {.sched_priority = priority};
    pthread_attr_t options;
    return pthread_attr_init(&options) == 0 &&
           pthread_attr_setinheritsched(&options, PTHREAD_EXPLICIT_SCHED) == 0 &&
           pthread_attr_setschedpolicy(&options, policy) == 0 &&
           pthread_attr_setschedparam(&options, &wanted) == 0 &&
           pthread_create(thread, &options, run, NULL) == 0;
}

static void *reads_its_own(void *argument) {
    (void)argument;
    return (void *)(intptr_t)has(0, SCHED_RR, LOW);
}

static void *is_changed(void *argument) {
    set(&g_runs, (int)syscall(SYS_gettid));
    while (!get(&g_stop)) nap();
    return (void *)(intptr_t)(argument == NULL && has(0, SCHED_FIFO, LOW));
}

/* For a new thread, for another one that runs, and for a copy of the program */
static int each_thread_has_its_own(void) {
    const struct sched_param low = {.sched_priority = LOW};
    pthread_t thread;
    void *result = NULL;
    if (!start(&thread, SCHED_RR, LOW, reads_its_own) || pthread_join(thread, &result) != 0 ||
        !result || !has(0, SCHED_OTHER, 0)) return 0;

    g_runs = g_stop = 0;
    if (pthread_create(&thread, NULL, is_changed, NULL) != 0) return 0;
    while (get(&g_runs) == 0) nap();
    int ok = has(get(&g_runs), SCHED_OTHER, 0) &&
             pthread_setschedparam(thread, SCHED_FIFO, &low) == 0 &&
             has(get(&g_runs), SCHED_FIFO, LOW) && has(0, SCHED_OTHER, 0);
    set(&g_stop, 1);
    ok = pthread_join(thread, &result) == 0 && result && ok;

    ok = set_own(SCHED_RR, MEDIUM) == 0 && ok;
    const pid_t child = fork();
    if (child == 0) _exit(has(0, SCHED_RR, MEDIUM) ? 0 : 1);
    int status = -1;
    ok = child > 0 && waitpid(child, &status, 0) == child && status == 0 && ok;
    return set_own(SCHED_OTHER, 0) == 0 && ok;
}

static void *has_the_lock(void *argument) {
    if (pthread_mutex_lock(&g_lock) != 0) return NULL;
    set(&g_has_lock, 1);
    while (!get(&g_go)) (void)__atomic_fetch_add(&g_steps, 1U, __ATOMIC_RELAXED);
    set(&g_has_lock, 0);
    return pthread_mutex_unlock(&g_lock) == 0 ? &g_lock : argument;
}

static void *never_stops(void *argument) {
    while (!get(&g_stop)) {} /* a call of the kernel could bring it to another CPU */
    return argument;
}

/* So that a mistake is reported, and does not hang */
static void *ends_it_at_last(void *argument) {
    for (int i = 0; i < LIMIT_NAPS && !get(&g_stop); ++i) nap();
    if (!get(&g_stop)) set(&g_too_late, 1);
    set(&g_stop, 1);
    return argument;
}

static int stands_still(void) {
    const unsigned before = __atomic_load_n(&g_steps, __ATOMIC_RELAXED);
    for (int i = 0; i < WAIT_NAPS; ++i) nap();
    return before == __atomic_load_n(&g_steps, __ATOMIC_RELAXED);
}

/* So many threads of medium priority compute that the one that has the lock gets no CPU. Only the
 * priority of the first thread, which wants the lock, can help it. They take turns, SCHED_RR,
 * because there may be more of them than CPUs. */
static int nobody_in_between_delays_the_urgent_one(void) {
    pthread_t low, watchdog, medium[MAX_THREADS];
    pthread_mutexattr_t options;
    void *result = NULL;
    g_has_lock = g_go = g_stop = g_too_late = 0;
    if (pthread_mutexattr_init(&options) != 0 ||
        pthread_mutexattr_setprotocol(&options, PTHREAD_PRIO_INHERIT) != 0 ||
        pthread_mutex_init(&g_lock, &options) != 0 || set_own(SCHED_FIFO, HIGH) != 0 ||
        !start(&low, SCHED_FIFO, LOW, has_the_lock)) return 0;
    while (!get(&g_has_lock)) nap();
    int count = 0;
    int ok; /* Looks only once: threads of another program may help, and end right afterwards */
    while (!(ok = stands_still()) && count < MAX_THREADS)
        if (!start(&medium[count++], SCHED_RR, MEDIUM, never_stops)) return 0;
    if (!start(&watchdog, SCHED_FIFO, HIGH, ends_it_at_last)) return 0;
    set(&g_go, 1);
    ok = pthread_mutex_lock(&g_lock) == 0 && !get(&g_too_late) && !get(&g_has_lock) && ok;
    set(&g_stop, 1);
    ok = pthread_mutex_unlock(&g_lock) == 0 && ok;
    ok = pthread_join(watchdog, NULL) == 0 && ok;
    ok = pthread_join(low, &result) == 0 && result == &g_lock && ok;
    for (int i = 0; i < count; ++i) ok = pthread_join(medium[i], NULL) == 0 && ok;
    return set_own(SCHED_OTHER, 0) == 0 && pthread_mutex_destroy(&g_lock) == 0 && ok;
}

const char *schedule_failed_step(int must_be_allowed) {
    struct rlimit limit = {0};
    if (!answers()) return "questions about priorities";
    if (getrlimit(RLIMIT_RTPRIO, &limit) != 0) return "the limit for priorities";
    const int refused = set_own(SCHED_FIFO, HIGH);
    if (refused != 0)
        return refused == EPERM && !must_be_allowed && limit.rlim_cur < HIGH
                   ? NULL : "a priority that is allowed";
    if (!has(0, SCHED_FIFO, HIGH) || set_own(SCHED_OTHER, 0) != 0) return "a priority";
    if (!each_thread_has_its_own()) return "priorities of several threads";
    if (!nobody_in_between_delays_the_urgent_one()) return "a lock that lends a priority";
    return NULL;
}
