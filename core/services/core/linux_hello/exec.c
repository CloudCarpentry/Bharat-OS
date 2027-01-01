#define _GNU_SOURCE /* pipe2() */

#include "exec.h"
#include "signals.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define SELF "/bin/linux_hello"
#define MODE "--started-by-exec"
#define STATUS EXEC_STATUS
#define LONG_BYTES 9000 /* more than two pages, so that a string crosses their borders */
#define TOO_LONG (200U * 1024U)
#define CHAIN "5"
#define WAITERS 3

extern char **environ;

static uint32_t g_marker = 1U; /* in memory that a new program must get anew */

static int status_of(pid_t child) {
    int status = 0;
    return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status)
               ? WEXITSTATUS(status) : -1;
}

/* --- What the new program does --- */

static int number(const char *text) { return (int)strtol(text, NULL, 10); }

/* argv: what, pid, long string, closed file, open file. The environment has one entry. */
static int arrived(int argc, char **argv) {
    const char *value = getenv("KEY");
    int ok = argc == 7 && g_marker == 1U && getpid() == number(argv[3]) && value &&
             strcmp(value, "a value") == 0 && environ[0] && !environ[1];
    ok = ok && strlen(argv[4]) == LONG_BYTES && strspn(argv[4], "s") == LONG_BYTES;
    ok = ok && fcntl(number(argv[5]), F_GETFD) == -1 && errno == EBADF;
    ok = ok && write(number(argv[6]), "k", 1) == 1;
    sigset_t mask;
    ok = ok && sigprocmask(SIG_BLOCK, NULL, &mask) == 0 && sigismember(&mask, SIGUSR1) == 1;
    return ok && signals_are_kept_by_exec() ? STATUS : 1;
}

/* Copies its input to its output, each letter one further */
static int shift(void) {
    char bytes[64];
    ssize_t got;
    while ((got = read(STDIN_FILENO, bytes, sizeof(bytes))) > 0) {
        for (ssize_t i = 0; i < got; ++i) ++bytes[i];
        if (write(STDOUT_FILENO, bytes, (size_t)got) != got) return 1;
    }
    return got == 0 ? 0 : 1;
}

/* A program that replaces itself again and again */
static int chain(char **argv) {
    char left[12];
    const int count = number(argv[3]);
    if (g_marker++ != 1U) return 1;
    if (count == 0) return STATUS;
    (void)snprintf(left, sizeof(left), "%d", count - 1);
    char *next[] = {argv[0], argv[1], argv[2], left, NULL};
    (void)execv(SELF, next);
    return 1;
}

int exec_started_as(int argc, char **argv) {
    if (argc < 3 || strcmp(argv[1], MODE) != 0) return -1;
    if (strcmp(argv[2], "arrived") == 0) return arrived(argc, argv);
    if (strcmp(argv[2], "shift") == 0) return shift();
    if (strcmp(argv[2], "chain") == 0) return chain(argv);
    if (strcmp(argv[2], "exit") == 0) return STATUS;
    return 1;
}

void exec_only_to_end(void) {
    char *argv[] = {"x", MODE, "exit", NULL};
    char *envp[] = {NULL};
    (void)execve(SELF, argv, envp);
}

/* --- The checks --- */

static int everything_arrives(void) {
    int closed[2];
    int open_ends[2];
    char byte = 0;
    if (pipe2(closed, O_CLOEXEC) != 0 || pipe(open_ends) != 0) return 0;
    const pid_t child = fork();
    if (child == 0) {
        static char text[LONG_BYTES + 1];
        char numbers[3][12];
        sigset_t mask;
        memset(text, 's', LONG_BYTES);
        (void)snprintf(numbers[0], sizeof(numbers[0]), "%d", (int)getpid());
        (void)snprintf(numbers[1], sizeof(numbers[1]), "%d", closed[1]);
        (void)snprintf(numbers[2], sizeof(numbers[2]), "%d", open_ends[1]);
        char *argv[] = {"a name", MODE, "arrived", numbers[0], text, numbers[1], numbers[2], NULL};
        char *envp[] = {"KEY=a value", NULL};
        g_marker = 2U;
        (void)sigemptyset(&mask);
        (void)sigaddset(&mask, SIGUSR1);
        (void)sigprocmask(SIG_BLOCK, &mask, NULL);
        signals_prepare_exec();
        (void)execve(SELF, argv, envp);
        _exit(1);
    }
    int ok = close(closed[1]) == 0 && close(open_ends[1]) == 0;
    ok = read(closed[0], &byte, 1) == 0 && ok; /* execve() closed the other end */
    ok = read(open_ends[0], &byte, 1) == 1 && byte == 'k' && ok;
    ok = read(open_ends[0], &byte, 1) == 0 && ok;
    return close(closed[0]) == 0 && close(open_ends[0]) == 0 && status_of(child) == STATUS && ok;
}

/* The program goes on after each of these */
static int failures_change_nothing(void) {
    char *argv[] = {"x", NULL};
    char *large = malloc(TOO_LONG);
    if (!large) return 0;
    memset(large, 'l', TOO_LONG - 1U);
    large[TOO_LONG - 1U] = 0;
    char *too_much[] = {"x", large, NULL};
    char **volatile nowhere = (char **)16;
    g_marker = 7U;
    int ok = execv("/bin/not-offered", argv) == -1 && errno == ENOENT;
    ok = execv("", argv) == -1 && errno == ENOENT && ok;
    ok = execv(SELF, too_much) == -1 && errno == E2BIG && ok;
    ok = execv(large, argv) == -1 && errno == ENAMETOOLONG && ok;
    ok = execv(SELF, nowhere) == -1 && errno == EFAULT && ok;
    ok = execv("/bin/taken-back", argv) == -1 && errno == EACCES && ok;
    free(large);
    ok = g_marker == 7U && ok;
    g_marker = 1U;
    return ok;
}

static pid_t start(const char *path, const char *what, const char *more) {
    const pid_t child = fork();
    if (child == 0) {
        char *argv[] = {"a name", MODE, (char *)what, (char *)more, NULL};
        (void)execv(path, argv);
        _exit(1);
    }
    return child;
}

static int directory_counts(void) {
    if (chdir("/usr") != 0) return 0;
    const int ok = status_of(start("../bin/./linux_hello", "exit", NULL)) == STATUS &&
                   status_of(start("linux_hello", "exit", NULL)) == 1;
    return chdir("/") == 0 && ok;
}

/* What a shell does for "shift | shift | shift" */
static int pipeline(void) {
    pid_t children[3];
    int to[2];
    int from[2];
    char got[8] = {0};
    if (pipe(to) != 0) return 0;
    const int first = to[1];
    int input = to[0];
    for (int i = 0; i < 3; ++i) {
        if (pipe(from) != 0) return 0;
        children[i] = fork();
        if (children[i] == 0) {
            (void)close(first);
            (void)dup2(input, STDIN_FILENO);
            (void)dup2(from[1], STDOUT_FILENO);
            (void)close(input);
            (void)close(from[0]);
            (void)close(from[1]);
            char *argv[] = {"shift", MODE, "shift", NULL};
            (void)execv(SELF, argv);
            _exit(1);
        }
        (void)close(input);
        (void)close(from[1]);
        input = from[0];
    }
    int ok = write(first, "HAL", 3) == 3 && close(first) == 0;
    size_t length = 0;
    ssize_t part;
    while (length < sizeof(got) && (part = read(input, got + length, sizeof(got) - length)) > 0)
        length += (size_t)part;
    ok = ok && length == 3U && memcmp(got, "KDO", 3) == 0 && close(input) == 0;
    for (int i = 0; i < 3; ++i) ok = status_of(children[i]) == 0 && ok;
    return ok;
}

/* How system() and popen() start programs, too */
static int spawn_starts(void) {
    posix_spawn_file_actions_t actions;
    char *argv[] = {"shift", MODE, "shift", NULL};
    int to[2];
    int from[2];
    char got[4] = {0};
    pid_t child = 0;
    if (pipe2(to, O_CLOEXEC) != 0 || pipe2(from, O_CLOEXEC) != 0) return 0;
    int ok = posix_spawn_file_actions_init(&actions) == 0 &&
             posix_spawn_file_actions_adddup2(&actions, to[0], STDIN_FILENO) == 0 &&
             posix_spawn_file_actions_adddup2(&actions, from[1], STDOUT_FILENO) == 0 &&
             posix_spawn(&child, SELF, &actions, NULL, argv, environ) == 0;
    ok = close(to[0]) == 0 && close(from[1]) == 0 && ok;
    ok = write(to[1], "HAL", 3) == 3 && close(to[1]) == 0 && ok;
    ok = read(from[0], got, 3) == 3 && memcmp(got, "IBM", 3) == 0 && close(from[0]) == 0 && ok;
    ok = posix_spawn_file_actions_destroy(&actions) == 0 && status_of(child) == 0 && ok;
    /* There is no shell. Without one the status is 127, as POSIX says. */
    const int status = system("exit 0");
    return WIFEXITED(status) && WEXITSTATUS(status) == 127 && ok;
}

static int g_never[2];

static void *wait_for_nothing(void *argument) {
    char byte;
    (void)!read(g_never[0], &byte, 1);
    return argument;
}

static void *compute(void *argument) {
    for (volatile unsigned long i = 0;; ++i) {}
    return argument;
}

static void *replace_program(void *argument) {
    char pid[12];
    (void)snprintf(pid, sizeof(pid), "%d", (int)getpid());
    char *argv[] = {"a name", MODE, "chain", "0", pid, NULL};
    (void)execv(SELF, argv);
    return argument;
}

/* The others wait in the kernel, compute on any CPU, or want the same */
static int threads_end(int threads_that_exec) {
    const pid_t child = fork();
    if (child == 0) {
        pthread_t thread;
        if (pipe(g_never) != 0) _exit(1);
        for (int i = 0; i < WAITERS; ++i)
            if (pthread_create(&thread, NULL, i == 0 ? compute : wait_for_nothing, NULL) != 0) _exit(1);
        for (int i = 0; i < threads_that_exec; ++i)
            if (pthread_create(&thread, NULL, replace_program, NULL) != 0) _exit(1);
        (void)wait_for_nothing(NULL);
        _exit(1);
    }
    return status_of(child) == STATUS;
}

const char *exec_failed_step(void) {
    if (!failures_change_nothing()) return "execve() that fails";
    if (!everything_arrives()) return "what execve() passes on";
    if (!directory_counts()) return "execve() with a relative path";
    if (status_of(start(SELF, "chain", CHAIN)) != STATUS) return "execve() many times";
    if (!pipeline()) return "programs that a pipe joins";
    if (!spawn_starts()) return "posix_spawn()";
    if (!threads_end(1)) return "execve() with other threads";
    if (!threads_end(2)) return "two threads that call execve()";
    return NULL;
}
