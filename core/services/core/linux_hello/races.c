#include "races.h"

#include "exec.h"

#include <errno.h>
#include <limits.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define TARGETS 4
#define ROUNDS 150
#define SHARED_ROUNDS 200
#define AWAIT_ROUNDS 30
#define SHORT_THREADS 48 /* with two signals each, more than any queue of 32 has places */
#define ENDS 4
#define LIMIT_S 8
#define NAP_NS 50000L

#define FOR_THREAD SIGRTMIN
#define FOR_PROGRAM (SIGRTMIN + 1)

static __thread int t_number = -1;
static int g_arrived[TARGETS]; /* signals for that thread */
static int g_shared;           /* signals for the program, whoever took them */
static int g_wrong;
static int g_stop;
static int g_ready;
static int g_word;

static int get(const int *value) { return __atomic_load_n(value, __ATOMIC_ACQUIRE); }
static void set(int *value, int to) { __atomic_store_n(value, to, __ATOMIC_RELEASE); }
static void add(int *value) { (void)__atomic_fetch_add(value, 1, __ATOMIC_ACQ_REL); }

static void nap(long ns) {
    const struct timespec length = {.tv_nsec = ns};
    (void)nanosleep(&length, NULL);
}

static time_t seconds(void) {
    struct timespec now = {0};
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec;
}

/* The signal is lost if this fails, because nobody sends it again */
static int reaches(const int *value, int wanted) {
    const time_t end = seconds() + LIMIT_S;
    while (get(value) < wanted) {
        if (seconds() > end) return 0;
        (void)sched_yield();
    }
    return get(value) == wanted;
}

static void arrives(int signal, siginfo_t *info, void *context) {
    const int kept = errno;
    (void)info;
    (void)context;
    if (signal == FOR_PROGRAM) add(&g_shared);
    else if (t_number >= 0) add(&g_arrived[t_number]);
    else add(&g_wrong);
    errno = kept;
}

static int set_handlers(void) {
    struct sigaction action = {.sa_flags = SA_SIGINFO | SA_RESTART};
    action.sa_sigaction = arrives;
    return sigaction(FOR_THREAD, &action, NULL) == 0 && sigaction(FOR_PROGRAM, &action, NULL) == 0;
}

static void change_mask(int how) {
    sigset_t set;
    (void)sigemptyset(&set);
    (void)sigaddset(&set, FOR_THREAD);
    (void)sigaddset(&set, FOR_PROGRAM);
    (void)pthread_sigmask(how, &set, NULL);
}

static __attribute__((noinline)) uint32_t compute_for(uint32_t turns) {
    volatile uint32_t value = turns;
    for (uint32_t i = 0; i < turns; ++i) value = value * 1664525U + 1013904223U;
    return value;
}

static uint32_t compute(uint32_t value) { return value + compute_for(5000U); }

/* Each step is another moment at which a signal can arrive. Computing makes the thread go to
 * another CPU, and most of the calls bring it back to the first one. */
static void *is_disturbed(void *argument) {
    static volatile uint32_t result;
    uint32_t value = 1U;
    t_number = (int)(intptr_t)argument;
    add(&g_ready);
    for (int step = t_number; !get(&g_stop); ++step) {
        const struct timespec length = {.tv_nsec = NAP_NS};
        switch (step % 7) {
        case 0: change_mask(SIG_BLOCK); nap(NAP_NS / 2); change_mask(SIG_UNBLOCK); break;
        case 1: value = compute(value); break;
        case 2: nap(NAP_NS); break;
        case 3:
            (void)syscall(SYS_futex, &g_word, FUTEX_WAIT_PRIVATE, 0, &length, NULL, 0);
            break;
        case 4: (void)syscall(SYS_futex, &g_word, FUTEX_WAKE_PRIVATE, INT_MAX, NULL, NULL, 0); break;
        case 5: (void)sched_yield(); break;
        default: change_mask(SIG_BLOCK); value = compute(value); change_mask(SIG_UNBLOCK); break;
        }
    }
    result = value;
    (void)result;
    return NULL;
}

static int start(pthread_t *threads) {
    memset(g_arrived, 0, sizeof(g_arrived));
    g_shared = g_wrong = g_stop = g_ready = 0;
    if (!set_handlers()) return 0;
    for (intptr_t i = 0; i < TARGETS; ++i)
        if (pthread_create(&threads[i], NULL, is_disturbed, (void *)i) != 0) return 0;
    return reaches(&g_ready, TARGETS);
}

static int stop(const pthread_t *threads) {
    int ok = 1;
    set(&g_stop, 1);
    for (int i = 0; i < TARGETS; ++i) ok = pthread_join(threads[i], NULL) == 0 && ok;
    return ok && g_wrong == 0;
}

static int none_gets_lost(void) {
    pthread_t threads[TARGETS];
    if (!start(threads)) return 0;
    int ok = 1;
    for (int round = 1; ok && round <= ROUNDS; ++round) {
        for (int i = 0; ok && i < TARGETS; ++i) ok = pthread_kill(threads[i], FOR_THREAD) == 0;
        for (int i = 0; ok && i < TARGETS; ++i) ok = reaches(&g_arrived[i], round);
    }
    return stop(threads) && ok;
}

/* Who is told of the signal may block it before it takes it. Then another one has to. */
static int others_take_over(void) {
    pthread_t threads[TARGETS];
    change_mask(SIG_BLOCK);
    int ok = start(threads); /* which begin with this mask, and give it up */
    for (int round = 1; ok && round <= SHARED_ROUNDS; ++round)
        ok = kill(getpid(), FOR_PROGRAM) == 0 && reaches(&g_shared, round);
    ok = stop(threads) && ok;
    change_mask(SIG_UNBLOCK);
    return ok && g_shared == SHARED_ROUNDS;
}

static int g_go;

static void *takes_what_is_left(void *argument) {
    add(&g_ready);
    while (!get(&g_stop)) (void)syscall(SYS_futex, &g_word, FUTEX_WAIT_PRIVATE, 0, NULL, NULL, 0);
    return argument;
}

static void *sends_when_told(void *argument) {
    change_mask(SIG_BLOCK);
    add(&g_ready);
    for (int round = 1; round <= SHARED_ROUNDS; ++round) {
        while (get(&g_go) < round)
            if (get(&g_stop)) return argument;
        (void)kill(getpid(), FOR_PROGRAM);
    }
    return argument;
}

static int stop_waiting(pthread_t taker, pthread_t sender) {
    set(&g_stop, 1);
    set(&g_word, 1);
    (void)syscall(SYS_futex, &g_word, FUTEX_WAKE_PRIVATE, INT_MAX, NULL, NULL, 0);
    const int ok = pthread_join(taker, NULL) == 0 && pthread_join(sender, NULL) == 0;
    set(&g_word, 0);
    return ok;
}

/* The first thread is told of each signal, and blocks it at that moment. The other one, which
 * only waits, has to get it then, because the first one keeps it blocked. */
static int blocked_at_the_last_moment(void) {
    pthread_t taker, sender;
    g_shared = g_go = g_stop = g_ready = 0;
    if (pthread_create(&taker, NULL, takes_what_is_left, NULL) != 0 ||
        pthread_create(&sender, NULL, sends_when_told, NULL) != 0 || !reaches(&g_ready, 2)) return 0;
    int ok = 1;
    for (int round = 1; ok && round <= SHARED_ROUNDS; ++round) {
        change_mask(SIG_UNBLOCK);
        set(&g_go, round);
        (void)compute_for((uint32_t)round * 37U % 2000U);
        change_mask(SIG_BLOCK);
        ok = reaches(&g_shared, round);
    }
    change_mask(SIG_UNBLOCK);
    return stop_waiting(taker, sender) && ok;
}

static void *sends_two_when_told(void *argument) {
    change_mask(SIG_BLOCK);
    add(&g_ready);
    for (int round = 1; round <= AWAIT_ROUNDS; ++round) {
        while (get(&g_go) < round) {
            if (get(&g_stop)) return argument;
            nap(NAP_NS);
        }
        nap(2 * NAP_NS); /* the first thread waits by now */
        (void)kill(getpid(), FOR_THREAD);
        (void)kill(getpid(), FOR_PROGRAM);
    }
    return argument;
}

/* The first thread awaits two signals, and gets one. The other one is for another thread. */
static int one_of_two_is_awaited(void) {
    const struct timespec length = {.tv_nsec = 20000000L};
    pthread_t taker, sender;
    sigset_t both;
    g_shared = g_wrong = g_go = g_stop = g_ready = 0;
    if (pthread_create(&taker, NULL, takes_what_is_left, NULL) != 0 ||
        pthread_create(&sender, NULL, sends_two_when_told, NULL) != 0 || !reaches(&g_ready, 2)) return 0;
    change_mask(SIG_BLOCK);
    (void)sigemptyset(&both);
    (void)sigaddset(&both, FOR_THREAD);
    (void)sigaddset(&both, FOR_PROGRAM);
    int ok = 1;
    int own = 0;
    for (int round = 1; ok && round <= AWAIT_ROUNDS; ++round) {
        const time_t end = seconds() + LIMIT_S;
        set(&g_go, round);
        if (sigtimedwait(&both, NULL, &length) > 0) ++own;
        while (ok && own + get(&g_shared) + get(&g_wrong) < 2 * round) {
            ok = seconds() <= end;
            nap(NAP_NS);
        }
    }
    change_mask(SIG_UNBLOCK);
    return stop_waiting(taker, sender) && ok && own + g_shared + g_wrong == 2 * AWAIT_ROUNDS;
}

/* Blocks the signal for good. Only the one that waits for its turn can take it. */
static void *keeps_blocked(void *argument) {
    change_mask(SIG_BLOCK);
    add(&g_ready);
    while (!get(&g_stop)) nap(NAP_NS);
    return argument;
}

/* What waits for a thread that ends has to go with it */
static int ended_threads_leave_nothing(void) {
    sigset_t signals;
    siginfo_t info;
    const struct timespec none = {0};
    const int signal = FOR_THREAD;
    for (int i = 0; i < SHORT_THREADS; ++i) {
        pthread_t thread;
        g_ready = g_stop = 0;
        if (pthread_create(&thread, NULL, keeps_blocked, NULL) != 0 || !reaches(&g_ready, 1) ||
            pthread_kill(thread, signal) != 0 || pthread_kill(thread, signal) != 0) return 0;
        set(&g_stop, 1);
        if (pthread_join(thread, NULL) != 0) return 0;
    }
    /* All places are free again */
    change_mask(SIG_BLOCK);
    int ok = 1;
    for (int i = 0; ok && i < 32; ++i)
        ok = sigqueue(getpid(), signal, (union sigval){.sival_int = i}) == 0;
    (void)sigemptyset(&signals);
    (void)sigaddset(&signals, signal);
    for (int i = 0; ok && i < 32; ++i)
        ok = sigtimedwait(&signals, &info, &none) == signal && info.si_value.sival_int == i;
    change_mask(SIG_UNBLOCK);
    return ok;
}

/* --- The program ends, or becomes another one, in the middle of it --- */

static void *sends_all_the_time(void *argument) {
    const pthread_t *threads = argument;
    change_mask(SIG_BLOCK);
    while (!get(&g_stop)) {
        for (int i = 0; i < TARGETS; ++i) (void)pthread_kill(threads[i], FOR_THREAD);
        (void)kill(getpid(), FOR_PROGRAM);
        nap(NAP_NS);
    }
    return NULL;
}

static void *becomes_another(void *argument) {
    change_mask(SIG_BLOCK);
    nap(5000000L);
    exec_only_to_end();
    return argument;
}

static void disturbed_child(int is_replaced) {
    static pthread_t threads[TARGETS];
    pthread_t sender, other;
    if (!start(threads) || pthread_create(&sender, NULL, sends_all_the_time, threads) != 0 ||
        (is_replaced && pthread_create(&other, NULL, becomes_another, NULL) != 0)) _exit(1);
    (void)pthread_join(sender, NULL);
    _exit(1);
}

/* A status of waitpid(), or -1 */
static int end_within_limit(pid_t child) {
    const time_t end = seconds() + LIMIT_S;
    int status = -1;
    for (;;) {
        const pid_t ended = waitpid(child, &status, WNOHANG);
        if (ended == child) return status;
        if (ended != 0 || seconds() > end) break;
        nap(1000000L);
    }
    (void)kill(child, SIGKILL);
    (void)waitpid(child, &status, 0);
    return -1;
}

static int programs_end_meanwhile(void) {
    for (int i = 0; i < ENDS; ++i) {
        const pid_t child = fork();
        if (child == 0) disturbed_child(0);
        if (child < 0) return 0;
        nap(3000000L * (i + 1));
        if (kill(child, i % 2 == 0 ? SIGKILL : SIGTERM) != 0) return 0;
        const int status = end_within_limit(child);
        if (status == -1 || !WIFSIGNALED(status) ||
            WTERMSIG(status) != (i % 2 == 0 ? SIGKILL : SIGTERM)) return 0;
    }
    return 1;
}

static int programs_are_replaced_meanwhile(void) {
    for (int i = 0; i < ENDS; ++i) {
        const pid_t child = fork();
        if (child == 0) disturbed_child(1);
        if (child < 0) return 0;
        const int status = end_within_limit(child);
        if (status == -1 || !WIFEXITED(status) || WEXITSTATUS(status) != EXEC_STATUS) return 0;
    }
    return 1;
}

const char *races_failed_step(void) {
    if (!none_gets_lost()) return "a signal for a thread that moves";
    if (!others_take_over()) return "a signal that another thread has to take";
    if (!blocked_at_the_last_moment()) return "a signal that a thread blocks just then";
    if (!one_of_two_is_awaited()) return "the other one of two awaited signals";
    if (!ended_threads_leave_nothing()) return "signals of threads that ended";
    if (!programs_end_meanwhile()) return "a program that ends among signals";
    if (!programs_are_replaced_meanwhile()) return "execve() among signals";
    return NULL;
}
