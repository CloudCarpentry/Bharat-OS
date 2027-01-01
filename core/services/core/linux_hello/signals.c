#define _GNU_SOURCE /* ppoll() */
#include "signals.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#define STATUS 7
#define TICK_NS 2000000L
#define ENOUGH 20
#define STACK_BYTES (64U * 1024U)
#define PAGE_BYTES 4096U

static volatile sig_atomic_t g_count;
static volatile sig_atomic_t g_second;
static volatile sig_atomic_t g_ok;
static volatile siginfo_t g_info;
static volatile pthread_t g_thread;
static volatile uintptr_t g_stack;
static sigjmp_buf g_place;
static volatile double g_other;

static void count(int signal) {
    (void)signal;
    ++g_count;
}

static void remember(int signal, siginfo_t *info, void *context) {
    g_ok = signal == info->si_signo && context != NULL;
    g_info = *info;
    g_thread = pthread_self();
    g_stack = (uintptr_t)&signal;
    errno = EDOM; /* the program must not see it if the C library keeps it */
    ++g_count;
}

static int set_handler(int signal, void (*handler)(int), int flags) {
    struct sigaction action = {.sa_flags = flags};
    action.sa_handler = handler;
    return sigaction(signal, &action, NULL) == 0;
}

static int set_info_handler(int signal, void (*handler)(int, siginfo_t *, void *), int flags) {
    struct sigaction action = {.sa_flags = flags | SA_SIGINFO};
    action.sa_sigaction = handler;
    return sigaction(signal, &action, NULL) == 0;
}

static void nap(long ns) {
    struct timespec left = {.tv_nsec = ns};
    while (nanosleep(&left, &left) != 0 && errno == EINTR) {}
}

static int change_mask(int how, int signal) {
    sigset_t set;
    return sigemptyset(&set) == 0 && sigaddset(&set, signal) == 0 &&
           sigprocmask(how, &set, NULL) == 0;
}

/* How a child ended: its exit status, the negative number of the signal, or 256 */
static int end_of(pid_t child) {
    int status = 0;
    if (child <= 0 || waitpid(child, &status, 0) != child) return 256;
    return WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? -WTERMSIG(status) : 256;
}

static int handler_runs(void) {
    g_count = 0;
    if (!set_info_handler(SIGUSR1, remember, 0) || raise(SIGUSR1) != 0 || g_count != 1) return 0;
    if (!g_ok || g_info.si_code != SI_TKILL || g_info.si_pid != getpid()) return 0;
    if (kill(getpid(), SIGUSR1) != 0 || g_count != 2 || g_info.si_code != SI_USER) return 0;
    /* One that runs only once, and one without the longer arguments */
    if (!set_handler(SIGUSR1, count, SA_RESETHAND) || raise(SIGUSR1) != 0 || g_count != 3) return 0;
    struct sigaction now;
    return sigaction(SIGUSR1, NULL, &now) == 0 && now.sa_handler == SIG_DFL &&
           kill(getpid(), 0) == 0 && kill(getpid(), 65) == -1 && errno == EINVAL &&
           kill(0x7FFFFFF0, SIGUSR1) == -1 && errno == ESRCH;
}

/* A signal arrives anywhere in this, and its handler uses the same registers */
static void disturb(int signal) {
    double value = signal;
    for (int i = 0; i < 50; ++i) value = value * 1.5 + (double)i;
    g_other = value;
    ++g_count;
}

static __attribute__((noinline)) uint64_t compute(uint32_t turns) {
    double a = 1.0, b = 2.0, c = 3.0, d = 5.0;
    uint64_t x = 88172645463325252ULL, y = 7U, z = 11U;
    for (uint32_t i = 0; i < turns; ++i) {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        y = y * 31U + (x & 15U);
        z ^= y + i;
        a = a * 0.999 + (double)(x & 255U);
        b = b * 0.5 + a;
        c = c * 0.25 + b;
        d = d * 0.125 + c;
    }
    return x ^ y ^ z ^ (uint64_t)(a + b * 3.0 + c * 7.0 + d * 11.0);
}

static int registers_survive(void) {
    const uint64_t expected = compute(20000U);
    int ok = 1;
    g_count = 0;
    if (!set_handler(SIGUSR1, disturb, 0)) return 0;
    const pid_t parent = getpid();
    const pid_t child = fork();
    if (child == 0) {
        while (kill(parent, SIGUSR1) == 0) nap(TICK_NS / 2);
        _exit(1);
    }
    while (child > 0 && ok && g_count < ENOUGH) ok = compute(20000U) == expected;
    return child > 0 && kill(child, SIGKILL) == 0 && end_of(child) == -SIGKILL && ok;
}

static void in_handler(int signal) {
    const int before = g_second;
    ++g_count;
    if (g_count == 1) {
        (void)raise(signal);  /* waits until this one has returned */
        (void)raise(SIGUSR2); /* so does this one, because of sa_mask */
        g_ok = g_count == 1 && g_second == before;
    }
}

static void second(int signal) {
    (void)signal;
    ++g_second;
}

static int masks_hold(void) {
    sigset_t set;
    struct sigaction action = {.sa_flags = 0};
    g_count = 0;
    if (!set_handler(SIGUSR1, count, 0) || !change_mask(SIG_BLOCK, SIGUSR1)) return 0;
    if (raise(SIGUSR1) != 0 || kill(getpid(), SIGUSR1) != 0 || g_count != 0) return 0;
    if (sigpending(&set) != 0 || !sigismember(&set, SIGUSR1) || sigismember(&set, SIGUSR2)) return 0;
    /* One for the thread and one for the program */
    if (!change_mask(SIG_UNBLOCK, SIGUSR1) || g_count != 2) return 0;
    /* Ignoring a signal drops it */
    if (!change_mask(SIG_BLOCK, SIGUSR1) || raise(SIGUSR1) != 0 ||
        !set_handler(SIGUSR1, SIG_IGN, 0) || !set_handler(SIGUSR1, count, 0) ||
        !change_mask(SIG_UNBLOCK, SIGUSR1) || g_count != 2) return 0;
    g_count = g_second = g_ok = 0;
    action.sa_handler = in_handler;
    if (sigaddset(&action.sa_mask, SIGUSR2) != 0 || sigaction(SIGUSR1, &action, NULL) != 0 ||
        !set_handler(SIGUSR2, second, 0) || raise(SIGUSR1) != 0) return 0;
    return g_ok && g_count == 2 && g_second == 1;
}

/* Sends SIGUSR1 to its parent after a while, and then a byte into the pipe */
static pid_t disturber(int out) {
    const pid_t parent = getpid();
    const pid_t child = fork();
    if (child != 0) return child;
    nap(TICK_NS * 5);
    const int sent = kill(parent, SIGUSR1) == 0;
    nap(TICK_NS * 5);
    _exit(sent && (out < 0 || write(out, "x", 1) == 1) ? STATUS : 1);
}

/* The signal may only arrive in this wait, however late the wait begins */
static int wait_takes_signal(const int *ends) {
    struct pollfd file = {.fd = ends[0], .events = POLLIN};
    sigset_t blocked, old;
    char byte;
    g_count = 0;
    if (sigemptyset(&blocked) != 0 || sigaddset(&blocked, SIGUSR1) != 0 ||
        sigprocmask(SIG_BLOCK, &blocked, &old) != 0) return 0;
    const pid_t child = disturber(ends[1]);
    const int ok = ppoll(&file, 1, NULL, &old) == -1 && errno == EINTR && g_count == 1;
    return read(ends[0], &byte, 1) == 1 && end_of(child) == STATUS &&
           sigprocmask(SIG_SETMASK, &old, NULL) == 0 && ok;
}

#define TRIES 10

/* On a busy machine the signal may come before the call. Then the call waits as if there was
 * none, and it takes another try. */
static int read_is_interrupted(const int *ends) {
    char byte;
    for (int i = 0; i < TRIES; ++i) {
        g_count = 0;
        const pid_t child = disturber(ends[1]);
        const ssize_t length = read(ends[0], &byte, 1);
        const int ok = length == -1 && errno == EINTR;
        if ((length != 1 && read(ends[0], &byte, 1) != 1) || end_of(child) != STATUS ||
            g_count != 1) return 0;
        if (ok) return 1;
    }
    return 0;
}

/* A sleep never goes on, and tells what is left */
static int sleep_is_interrupted(void) {
    const struct timespec length = {.tv_sec = 1};
    for (int i = 0; i < TRIES; ++i) {
        struct timespec left = {0};
        g_count = 0;
        const pid_t child = disturber(-1);
        const int ended = nanosleep(&length, &left);
        const int ok = ended == -1 && errno == EINTR && left.tv_sec == 0 && left.tv_nsec > 0;
        if (end_of(child) != STATUS || g_count != 1 || (ended != 0 && !ok)) return 0;
        if (ok) return 1;
    }
    return 0;
}

static int waits_are_interrupted(void) {
    int ends[2];
    char byte;
    if (pipe(ends) != 0 || !set_handler(SIGUSR1, count, 0)) return 0;
    int ok = wait_takes_signal(ends) && read_is_interrupted(ends) && sleep_is_interrupted();
    /* The same with a handler that lets the call go on */
    if (!set_handler(SIGUSR1, count, SA_RESTART)) return 0;
    g_count = 0;
    pid_t child = disturber(ends[1]);
    ok = read(ends[0], &byte, 1) == 1 && end_of(child) == STATUS && g_count == 1 && ok;
    child = disturber(-1);
    ok = end_of(child) == STATUS && g_count == 2 && ok; /* wait4() goes on */
    return close(ends[0]) == 0 && close(ends[1]) == 0 && ok;
}

static int children_are_told(void) {
    sigset_t blocked;
    sigset_t old;
    if (sigemptyset(&blocked) != 0 || sigaddset(&blocked, SIGCHLD) != 0 ||
        sigprocmask(SIG_BLOCK, &blocked, &old) != 0 || !set_info_handler(SIGCHLD, remember, 0))
        return 0;
    g_count = 0;
    pid_t child = fork();
    if (child == 0) _exit(STATUS);
    while (g_count == 0) (void)sigsuspend(&old);
    int ok = child > 0 && errno == EINTR && g_ok && g_info.si_code == CLD_EXITED &&
             g_info.si_pid == child && g_info.si_status == STATUS && end_of(child) == STATUS;
    g_count = 0;
    child = fork();
    if (child == 0) {
        (void)raise(SIGKILL);
        _exit(1);
    }
    while (g_count == 0) (void)sigsuspend(&old);
    ok = g_info.si_code == CLD_KILLED && g_info.si_status == SIGKILL && end_of(child) == -SIGKILL && ok;
    /* A program that ignores its children has none to wait for */
    if (sigprocmask(SIG_SETMASK, &old, NULL) != 0 || !set_handler(SIGCHLD, SIG_IGN, 0)) return 0;
    child = fork();
    if (child == 0) _exit(STATUS);
    ok = waitpid(child, NULL, 0) == -1 && errno == ECHILD && ok;
    return set_handler(SIGCHLD, SIG_DFL, 0) && ok;
}

static int broken_pipe_ends(void) {
    int ends[2];
    if (pipe(ends) != 0 || close(ends[0]) != 0 || !set_handler(SIGPIPE, SIG_DFL, 0)) return 0;
    const pid_t child = fork();
    if (child == 0) {
        (void)!write(ends[1], "x", 1);
        _exit(STATUS);
    }
    int ok = end_of(child) == -SIGPIPE && set_handler(SIGPIPE, SIG_IGN, 0);
    ok = write(ends[1], "x", 1) == -1 && errno == EPIPE && ok;
    return close(ends[1]) == 0 && set_handler(SIGPIPE, SIG_DFL, 0) && ok;
}

static void *compute_for_ever(void *argument) {
    for (;;) g_other = (double)compute(1000U);
    return argument;
}

enum { PAUSES, READS, COMPUTES, HAS_THREADS, WAYS };

static void live(int way, int ready) {
    pthread_t thread;
    char byte;
    int ends[2];
    if (pipe(ends) != 0) _exit(1);
    if (way == HAS_THREADS && (pthread_create(&thread, NULL, compute_for_ever, NULL) != 0 ||
                               pthread_create(&thread, NULL, compute_for_ever, NULL) != 0)) _exit(1);
    if (write(ready, "x", 1) != 1) _exit(1);
    if (way == COMPUTES) (void)compute_for_ever(NULL);
    if (way == READS) (void)!read(ends[0], &byte, 1);
    for (;;) (void)pause();
}

/* Whatever a program does, others can end it */
static int programs_are_ended(void) {
    int ends[2];
    char byte;
    if (pipe(ends) != 0) return 0;
    for (int i = 0; i < 2 * WAYS; ++i) {
        const int signal = i < WAYS ? SIGTERM : SIGKILL;
        if (signal == SIGKILL && !change_mask(SIG_BLOCK, SIGTERM)) return 0;
        const pid_t child = fork();
        if (child == 0) live(i % WAYS, ends[1]);
        if (child < 0 || read(ends[0], &byte, 1) != 1) return 0;
        nap(TICK_NS);
        if (kill(child, SIGTERM) != 0) return 0;
        if (signal == SIGKILL) {
            nap(TICK_NS);
            if (waitpid(child, NULL, WNOHANG) != 0 || kill(child, SIGKILL) != 0) return 0;
        }
        if (end_of(child) != -signal) return 0;
    }
    return change_mask(SIG_UNBLOCK, SIGTERM) && close(ends[0]) == 0 && close(ends[1]) == 0;
}

static void jump_back(int signal, siginfo_t *info, void *context) {
    remember(signal, info, context);
    siglongjmp(g_place, 1);
}

static __attribute__((noinline)) void do_wrong(int signal, volatile char *address) {
    if (signal == SIGSEGV) *address = 1;
#if defined(__x86_64__)
    if (signal == SIGILL) __asm__ volatile("ud2");
    if (signal == SIGFPE) __asm__ volatile("xorl %%ecx, %%ecx\n\tidivl %%ecx" ::: "eax", "ecx", "edx", "cc");
#elif defined(__riscv)
    if (signal == SIGILL) __asm__ volatile("unimp");
#else
    if (signal == SIGILL) __asm__ volatile("udf #0");
#endif
    if (signal == SIGABRT) abort();
}

/* Does it, and the handler jumps back to here */
static __attribute__((noinline)) int handled_fault(int signal, char *address) {
    g_count = 0;
    if (!set_info_handler(signal, jump_back, 0)) return 0;
    if (sigsetjmp(g_place, 1) == 0) do_wrong(signal, address);
    return g_count == 1 && g_info.si_code > 0;
}

static int faults_are_told(void) {
    static const int wrong[] = {
        SIGSEGV, SIGILL, SIGABRT,
#if defined(__x86_64__)
        SIGFPE, /* the others do not report a division by zero */
#endif
    };
    char *page = mmap(NULL, PAGE_BYTES, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (page == MAP_FAILED) return 0;
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); ++i) {
        const pid_t child = fork();
        if (child == 0) {
            (void)set_handler(wrong[i], SIG_DFL, 0);
            do_wrong(wrong[i], page);
            _exit(1);
        }
        if (end_of(child) != -wrong[i]) return 0;
        if (wrong[i] == SIGABRT) continue;
        if (!handled_fault(wrong[i], page + 24) || !set_handler(wrong[i], SIG_DFL, 0)) return 0;
        if (wrong[i] == SIGSEGV && (g_info.si_addr != page + 24 || g_info.si_code != SEGV_ACCERR))
            return 0;
    }
    return munmap(page, PAGE_BYTES) == 0 && handled_fault(SIGSEGV, page + 24) &&
           g_info.si_code == SEGV_MAPERR && set_handler(SIGSEGV, SIG_DFL, 0);
}

static __attribute__((noinline)) int go_deeper(volatile int *from) {
    volatile int here[256];
    here[0] = *from + 1;
    return here[0] < 0 ? 0 : go_deeper(here) + here[0];
}

static void end_well(int signal) {
    (void)signal;
    _exit(STATUS);
}

/* A handler on its own stack works even where the program has used up its stack */
static int own_stack_is_used(void) {
    stack_t stack = {.ss_size = STACK_BYTES};
    stack_t now;
    stack.ss_sp = malloc(STACK_BYTES);
    const uintptr_t base = (uintptr_t)stack.ss_sp;
    if (!stack.ss_sp || sigaltstack(&stack, NULL) != 0) return 0;
    if (!set_info_handler(SIGUSR1, remember, SA_ONSTACK) || raise(SIGUSR1) != 0) return 0;
    if (g_stack < base || g_stack >= base + STACK_BYTES) return 0;
    const pid_t child = fork();
    if (child == 0) {
        volatile int start = 0;
        if (!set_handler(SIGSEGV, end_well, SA_ONSTACK)) _exit(1);
        _exit(go_deeper(&start) == 0);
    }
    if (end_of(child) != STATUS) return 0;
    if (sigaltstack(NULL, &now) != 0 || now.ss_sp != stack.ss_sp || now.ss_flags != 0) return 0;
    now.ss_size = 1;
    if (sigaltstack(&now, NULL) != -1 || errno != ENOMEM) return 0;
    now.ss_flags = SS_DISABLE;
    if (sigaltstack(&now, NULL) != 0) return 0;
    free(stack.ss_sp);
    return 1;
}

/* Signals that a program takes without a handler, and those of which each one counts */
static int signals_are_awaited(void) {
    sigset_t set;
    siginfo_t info;
    const struct timespec length = {.tv_nsec = TICK_NS};
    const struct timespec longer = {.tv_sec = 5};
    if (sigemptyset(&set) != 0 || sigaddset(&set, SIGRTMIN) != 0 || sigaddset(&set, SIGUSR1) != 0 ||
        sigprocmask(SIG_BLOCK, &set, NULL) != 0) return 0;
    if (sigtimedwait(&set, &info, &length) != -1 || errno != EAGAIN) return 0;
    for (int i = 0; i < 3; ++i)
        if (sigqueue(getpid(), SIGRTMIN, (union sigval){.sival_int = 10 + i}) != 0) return 0;
    for (int i = 0; i < 3; ++i)
        if (sigwaitinfo(&set, &info) != SIGRTMIN || info.si_code != SI_QUEUE ||
            info.si_value.sival_int != 10 + i || info.si_pid != getpid()) return 0;
    const pid_t child = disturber(-1);
    return sigtimedwait(&set, &info, &longer) == SIGUSR1 && info.si_pid == child &&
           end_of(child) == STATUS && sigprocmask(SIG_UNBLOCK, &set, NULL) == 0;
}

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_change = PTHREAD_COND_INITIALIZER;
static int g_waits;
static int g_released;

static void *wait_for_release(void *argument) {
    (void)pthread_mutex_lock(&g_lock);
    g_waits = 1;
    while (!g_released) (void)pthread_cond_wait(&g_change, &g_lock);
    (void)pthread_mutex_unlock(&g_lock);
    return argument;
}

static void *wait_for_cancel(void *argument) {
    __atomic_store_n(&g_waits, 1, __ATOMIC_RELEASE);
    for (;;) (void)pause();
    return argument;
}

static int threads_get_signals(void) {
    pthread_t thread;
    void *result = NULL;
    g_count = g_waits = g_released = 0;
    if (!set_info_handler(SIGUSR1, remember, 0) ||
        pthread_create(&thread, NULL, wait_for_release, NULL) != 0) return 0;
    for (int waits = 0; !waits; (void)pthread_mutex_unlock(&g_lock)) {
        (void)pthread_mutex_lock(&g_lock);
        waits = g_waits;
    }
    if (pthread_kill(thread, SIGUSR1) != 0) return 0;
    for (int i = 0; i < 1000 && g_count == 0; ++i) nap(TICK_NS);
    const int ok = g_count == 1 && pthread_equal(g_thread, thread);
    (void)pthread_mutex_lock(&g_lock);
    g_released = 1;
    (void)pthread_cond_signal(&g_change);
    (void)pthread_mutex_unlock(&g_lock);
    if (pthread_join(thread, NULL) != 0 || !ok) return 0;
    /* The C library cancels a thread with a signal of its own */
    g_waits = 0;
    if (pthread_create(&thread, NULL, wait_for_cancel, NULL) != 0) return 0;
    while (!__atomic_load_n(&g_waits, __ATOMIC_ACQUIRE)) nap(TICK_NS);
    return pthread_cancel(thread) == 0 && pthread_join(thread, &result) == 0 &&
           result == PTHREAD_CANCELED;
}

static void break_context(int signal, siginfo_t *info, void *context) {
    (void)signal;
    (void)info;
    memset(&((ucontext_t *)context)->uc_mcontext, 0xFF, sizeof(((ucontext_t *)context)->uc_mcontext));
}

/* What a handler returns to is the program's own, and still it gets no rights by it */
static int broken_context_ends(void) {
    const pid_t child = fork();
    if (child == 0) {
        if (set_info_handler(SIGUSR1, break_context, 0)) (void)raise(SIGUSR1);
        _exit(1);
    }
    const int end = end_of(child);
    return end == -SIGSEGV || end == -SIGBUS || end == -SIGILL;
}

void signals_prepare_exec(void) {
    (void)set_handler(SIGUSR1, SIG_IGN, 0);
    (void)set_handler(SIGUSR2, count, 0);
    (void)change_mask(SIG_BLOCK, SIGTERM);
    (void)raise(SIGTERM);
}

int signals_are_kept_by_exec(void) {
    struct sigaction ignored;
    struct sigaction handled;
    sigset_t mask;
    sigset_t waiting;
    return sigaction(SIGUSR1, NULL, &ignored) == 0 && ignored.sa_handler == SIG_IGN &&
           sigaction(SIGUSR2, NULL, &handled) == 0 && handled.sa_handler == SIG_DFL &&
           sigprocmask(SIG_BLOCK, NULL, &mask) == 0 && sigismember(&mask, SIGTERM) == 1 &&
           sigpending(&waiting) == 0 && sigismember(&waiting, SIGTERM) == 1;
}

const char *signals_failed_step(void) {
    if (!handler_runs()) return "a signal handler";
    if (!registers_survive()) return "registers after a signal";
    if (!masks_hold()) return "blocked signals";
    if (!waits_are_interrupted()) return "a wait that a signal interrupts";
    if (!children_are_told()) return "the signal of a child that ended";
    if (!broken_pipe_ends()) return "a pipe without reader";
    if (!programs_are_ended()) return "ending another program";
    if (!faults_are_told()) return "a handler for a fault";
    if (!own_stack_is_used()) return "a stack for handlers";
    if (!signals_are_awaited()) return "waiting for signals";
    if (!threads_get_signals()) return "a signal for a thread";
    if (!broken_context_ends()) return "a wrong context after a handler";
    return set_handler(SIGUSR1, SIG_DFL, 0) && set_handler(SIGUSR2, SIG_DFL, 0)
               ? NULL : "the end of the signals";
}
