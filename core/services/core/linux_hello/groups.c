#define _GNU_SOURCE /* pipe2() */
#include "groups.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define STATUS 7
#define TICK_NS 2000000L
#define TRIES 5000

static volatile sig_atomic_t g_count;
static volatile siginfo_t g_info;
static volatile uint32_t g_work;

static void remember(int signal, siginfo_t *info, void *context) {
    (void)signal;
    (void)context;
    g_info = *info;
    ++g_count;
}

static void nap(long ns) {
    struct timespec left = {.tv_nsec = ns};
    while (nanosleep(&left, &left) != 0 && errno == EINTR) {}
}

static int set_handler(int signal, void (*handler)(int)) {
    struct sigaction action = {.sa_flags = 0};
    action.sa_handler = handler;
    return sigaction(signal, &action, NULL) == 0;
}

/* These say 1 if the child did just that */
static int was_stopped(pid_t child, int signal) {
    int status = 0;
    return waitpid(child, &status, WUNTRACED) == child && WIFSTOPPED(status) &&
           WSTOPSIG(status) == signal;
}

static int was_continued(pid_t child) {
    int status = 0;
    return waitpid(child, &status, WCONTINUED) == child && WIFCONTINUED(status);
}

static int was_ended_by(pid_t child, int signal) {
    int status = 0;
    return waitpid(child, &status, 0) == child && WIFSIGNALED(status) && WTERMSIG(status) == signal;
}

static int has_exited(pid_t child) {
    int status = 0;
    return waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == STATUS;
}

/* Whether somebody writes into the pipe, whose reading end does not wait. This can take long on a
 * CPU that has much else to do. */
static int is_written(int in) {
    char byte;
    for (int i = 0; i < TRIES; ++i) {
        if (read(in, &byte, 1) == 1) return 1;
        nap(TICK_NS);
    }
    return 0;
}

static int is_silent(int in) {
    char bytes[64];
    while (read(in, bytes, sizeof(bytes)) > 0) {} /* what was written before */
    nap(TICK_NS * 10);
    return read(in, bytes, 1) == -1 && errno == EAGAIN;
}

static void *write_for_ever(void *argument) {
    const int out = *(const int *)argument;
    for (;;) {
        for (uint32_t i = 0; i < 20000U; ++i) ++g_work;
        (void)!write(out, "x", 1);
    }
    return argument;
}

static void *compute_for_ever(void *argument) {
    for (;;) ++g_work;
    return argument;
}

static void *pause_for_ever(void *argument) {
    for (;;) (void)pause();
    return argument;
}

/* Threads that compute, wait and call, on several CPUs */
static void live(int out) {
    pthread_t thread;
    if (pthread_create(&thread, NULL, compute_for_ever, NULL) != 0 ||
        pthread_create(&thread, NULL, pause_for_ever, NULL) != 0) _exit(1);
    (void)write_for_ever(&out);
}

static int programs_stop(void) {
    int ends[2];
    if (pipe2(ends, O_NONBLOCK) != 0) return 0;
    const pid_t child = fork();
    if (child == 0) live(ends[1]);
    int ok = child > 0 && is_written(ends[0]) && waitpid(child, NULL, WNOHANG | WUNTRACED) == 0;
    for (int i = 0; ok && i < 5; ++i) {
        ok = kill(child, SIGSTOP) == 0 && was_stopped(child, SIGSTOP) && is_silent(ends[0]) &&
             waitpid(child, NULL, WNOHANG | WUNTRACED) == 0 && /* it is told once */
             kill(child, SIGCONT) == 0 && was_continued(child) && is_written(ends[0]);
    }
    /* Other signals wait until it goes on, but not SIGKILL */
    ok = ok && kill(child, SIGSTOP) == 0 && was_stopped(child, SIGSTOP) &&
         kill(child, SIGTERM) == 0;
    nap(TICK_NS);
    ok = ok && waitpid(child, NULL, WNOHANG) == 0 && kill(child, SIGCONT) == 0 &&
         was_ended_by(child, SIGTERM);
    const pid_t other = fork();
    if (other == 0) live(ends[1]);
    ok = ok && other > 0 && kill(other, SIGSTOP) == 0 && was_stopped(other, SIGSTOP) &&
         kill(other, SIGKILL) == 0 && was_ended_by(other, SIGKILL);
    return close(ends[0]) == 0 && close(ends[1]) == 0 && ok;
}

/* A call that waited goes on as if nothing had been */
static int calls_go_on(void) {
    int ends[2];
    char byte = 0;
    if (pipe(ends) != 0) return 0;
    const pid_t child = fork();
    if (child == 0) _exit(read(ends[0], &byte, 1) == 1 && byte == 'y' ? STATUS : 1);
    nap(TICK_NS);
    int ok = child > 0 && kill(child, SIGSTOP) == 0 && was_stopped(child, SIGSTOP) &&
             write(ends[1], "y", 1) == 1 && kill(child, SIGCONT) == 0 && has_exited(child);
    return close(ends[0]) == 0 && close(ends[1]) == 0 && ok;
}

static int parents_are_told(void) {
    sigset_t blocked;
    sigset_t old;
    struct sigaction action = {.sa_flags = SA_SIGINFO};
    action.sa_sigaction = remember;
    if (sigemptyset(&blocked) != 0 || sigaddset(&blocked, SIGCHLD) != 0 ||
        sigprocmask(SIG_BLOCK, &blocked, &old) != 0 || sigaction(SIGCHLD, &action, NULL) != 0)
        return 0;
    g_count = 0;
    const pid_t child = fork();
    if (child == 0) (void)pause_for_ever(NULL);
    int ok = child > 0 && kill(child, SIGSTOP) == 0;
    while (ok && g_count == 0) (void)sigsuspend(&old);
    ok = ok && g_info.si_code == CLD_STOPPED && g_info.si_status == SIGSTOP &&
         g_info.si_pid == child && kill(child, SIGCONT) == 0;
    while (ok && g_count == 1) (void)sigsuspend(&old);
    ok = ok && g_info.si_code == CLD_CONTINUED && g_info.si_status == SIGCONT;
    /* Who does not want to know hears only of the end */
    action.sa_flags = SA_SIGINFO | SA_NOCLDSTOP;
    ok = ok && sigaction(SIGCHLD, &action, NULL) == 0 && kill(child, SIGSTOP) == 0 &&
         was_stopped(child, SIGSTOP) && kill(child, SIGKILL) == 0;
    while (ok && g_count == 2) (void)sigsuspend(&old);
    ok = ok && g_info.si_code == CLD_KILLED && was_ended_by(child, SIGKILL);
    return set_handler(SIGCHLD, SIG_DFL) && sigprocmask(SIG_SETMASK, &old, NULL) == 0 && ok;
}

/* Programs in a group of their own, as a shell makes them for a pipeline */
static pid_t start_in_group(pid_t group) {
    const pid_t child = fork();
    if (child == 0) {
        (void)setpgid(0, group);
        (void)pause_for_ever(NULL);
    }
    /* Both do it, because either may be first */
    return child > 0 && setpgid(child, group) == 0 ? child : -1;
}

static int groups_work(void) {
    const pid_t own = getpgrp();
    if (own <= 0 || getpgid(0) != own || getsid(0) <= 0) return 0;
    if (getpgid(0x7FFFFFF0) != -1 || errno != ESRCH) return 0;
    if (setpgid(0, -1) != -1 || errno != EINVAL) return 0;
    if (setpgid(getppid() > 0 ? getppid() : 0x7FFFFFF0, 0) != -1 || errno != ESRCH) return 0;
    if (kill(-0x7FFFFFF0, SIGTERM) != -1 || errno != ESRCH) return 0;
    const pid_t first = start_in_group(0);
    const pid_t second = first > 0 ? start_in_group(first) : -1;
    if (second <= 0 || getpgid(first) != first || getpgid(second) != first || getpgrp() != own)
        return 0;
    if (setpgid(second, 0x7FFFFFF0) != -1 || errno != EPERM) return 0;
    if (waitpid(0, NULL, WNOHANG) != -1 || errno != ECHILD) return 0; /* not in its own group */
    if (waitpid(-first, NULL, WNOHANG) != 0) return 0;
    /* Ctrl-Z, fg and Ctrl-C */
    int status = 0;
    if (kill(-first, SIGTSTP) != 0 || !was_stopped(first, SIGTSTP) ||
        !was_stopped(second, SIGTSTP) || kill(-first, SIGCONT) != 0 || !was_continued(first) ||
        !was_continued(second) || kill(-first, SIGINT) != 0) return 0;
    for (int i = 0; i < 2; ++i)
        if (waitpid(-first, &status, 0) <= 0 || !WIFSIGNALED(status) || WTERMSIG(status) != SIGINT)
            return 0;
    return waitpid(-first, NULL, 0) == -1 && errno == ECHILD;
}

static int sessions_work(void) {
    const pid_t child = fork();
    if (child == 0) {
        const pid_t self = getpid();
        const int ok = setsid() == self && getsid(0) == self && getpgrp() == self &&
                       setsid() == -1 && errno == EPERM && setpgid(0, 0) == -1 && errno == EPERM &&
                       /* Nobody in its session could continue it, so this does nothing */
                       raise(SIGTSTP) == 0;
        _exit(ok ? STATUS : 1);
    }
    return child > 0 && has_exited(child);
}

/* When the program ends that watches a stopped group, the group gets SIGHUP and goes on */
static int stopped_groups_are_released(void) {
    int ends[2];
    char byte;
    if (pipe(ends) != 0) return 0;
    const pid_t child = fork();
    if (child == 0) {
        const pid_t stopped = start_in_group(0);
        _exit(stopped > 0 && kill(stopped, SIGSTOP) == 0 && was_stopped(stopped, SIGSTOP) ? STATUS
                                                                                          : 1);
    }
    const int ok = child > 0 && close(ends[1]) == 0 && has_exited(child) &&
                   read(ends[0], &byte, 1) == 0; /* the last writer has gone */
    return close(ends[0]) == 0 && ok;
}

const char *groups_failed_step(void) {
    if (!programs_stop()) return "stopping a program";
    if (!calls_go_on()) return "a call of a program that was stopped";
    if (!parents_are_told()) return "the signal of a child that stopped";
    if (!groups_work()) return "groups of programs";
    if (!sessions_work()) return "a session";
    if (!stopped_groups_are_released()) return "a stopped group without a shell";
    return NULL;
}
