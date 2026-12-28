#include "programs.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define BLOCK_BYTES (1024U * 1024U)
#define WORDS (BLOCK_BYTES / sizeof(uint32_t))
#define CHILDREN 3
#define MANY 64
#define STATUS 7

static uint32_t g_value = 1U;

/* Waits for this child. Returns its exit status, or -1. */
static int status_of(pid_t child) {
    int status = 0;
    return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status)
               ? WEXITSTATUS(status) : -1;
}

static int all_are(const uint32_t *words, uint32_t value) {
    for (size_t i = 0; i < WORDS; ++i) if (words[i] != value + i) return 0;
    return 1;
}

static void set_all(uint32_t *words, uint32_t value) {
    for (size_t i = 0; i < WORDS; ++i) words[i] = value + (uint32_t)i;
}

/* Each finds what was there before the fork(), and does not see what the other one writes */
static int memory_is_copied(void) {
    int from_child[2];
    int to_child[2];
    char byte = 'x';
    uint32_t local = 1U;
    uint32_t *block = malloc(BLOCK_BYTES);
    if (!block || pipe(from_child) != 0 || pipe(to_child) != 0) return 0;
    set_all(block, 100U);
    const pid_t parent = getpid();
    const pid_t child = fork();
    if (child == 0) {
        volatile uint32_t *own = &local;
        int ok = getppid() == parent && getpid() != parent && g_value == 1U && *own == 1U &&
                 all_are(block, 100U);
        g_value = 2U;
        *own = 2U;
        set_all(block, 200U);
        ok = ok && write(from_child[1], &byte, 1) == 1 && read(to_child[0], &byte, 1) == 1;
        _exit(ok && g_value == 2U && *own == 2U && all_are(block, 200U) ? STATUS : 1);
    }
    if (child < 0) return 0;
    int ok = read(from_child[0], &byte, 1) == 1 && g_value == 1U &&
             *(volatile uint32_t *)&local == 1U && all_are(block, 100U);
    set_all(block, 300U);
    ok = write(to_child[1], &byte, 1) == 1 && ok;
    ok = status_of(child) == STATUS && ok && all_are(block, 300U);
    for (int i = 0; i < 2; ++i) ok = close(from_child[i]) == 0 && close(to_child[i]) == 0 && ok;
    free(block);
    return ok;
}

/* What a program may not touch at the moment is copied too */
static int locked_memory_is_copied(void) {
    char *page = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (page == MAP_FAILED) return 0;
    page[7] = 'k';
    if (mprotect(page, 4096, PROT_NONE) != 0) return 0;
    const pid_t child = fork();
    if (child == 0)
        _exit(mprotect(page, 4096, PROT_READ) == 0 && page[7] == 'k' ? STATUS : 1);
    return status_of(child) == STATUS && munmap(page, 4096) == 0;
}

/* fork() itself, between loading and storing registers that the C library may use */
#define PATTERN {0x1111222233334444ULL, 0x5555666677778888ULL, 0x9999AAAABBBBCCCCULL, 0xDDDDEEEEFFFF0001ULL}
#if defined(__x86_64__)
static long fork_with_registers(const uint64_t *pattern, uint64_t *values) {
    long result = 57;
    __asm__ volatile("movdqu (%[pattern]), %%xmm0\n\t"
                     "movdqu 16(%[pattern]), %%xmm15\n\t"
                     "syscall\n\t"
                     "movdqu %%xmm0, (%[values])\n\t"
                     "movdqu %%xmm15, 16(%[values])"
                     : "+a"(result)
                     : [pattern] "r"(pattern), [values] "r"(values)
                     : "rcx", "r11", "xmm0", "xmm15", "cc", "memory");
    return result;
}
#elif defined(__aarch64__)
static long fork_with_registers(const uint64_t *pattern, uint64_t *values) {
    register long number __asm__("x8") = 220;
    register long result __asm__("x0") = SIGCHLD;
    register long stack __asm__("x1") = 0;
    __asm__ volatile("ldp q0, q31, [%[pattern]]\n\t"
                     "svc #0\n\t"
                     "stp q0, q31, [%[values]]"
                     : "+r"(result)
                     : "r"(number), "r"(stack), [pattern] "r"(pattern), [values] "r"(values)
                     : "v0", "v31", "cc", "memory");
    return result;
}
#elif defined(__arm__)
static long fork_with_registers(const uint64_t *pattern, uint64_t *values) {
    register long result __asm__("r0") = 0;
    /* Not left to the compiler, which could choose r7 */
    register const uint64_t *from __asm__("r4") = pattern;
    register uint64_t *to __asm__("r5") = values;
    __asm__ volatile("mov r6, r7\n\t" /* the compiler may need r7 */
                     "mov r7, #2\n\t"
                     "vldmia %[pattern], {d0-d3}\n\t"
                     "svc #0\n\t"
                     "vstmia %[values], {d0-d3}\n\t"
                     "mov r7, r6"
                     : "+r"(result)
                     : [pattern] "r"(from), [values] "r"(to)
                     : "r6", "d0", "d1", "d2", "d3", "cc", "memory");
    return result;
}
#elif defined(__riscv) && __riscv_xlen == 64
static long fork_with_registers(const uint64_t *pattern, uint64_t *values) {
    register long number __asm__("a7") = 220;
    register long result __asm__("a0") = SIGCHLD;
    register long stack __asm__("a1") = 0;
    __asm__ volatile("fld ft0, 0(%[pattern])\n\t"
                     "fld fs0, 8(%[pattern])\n\t"
                     "fld fa7, 16(%[pattern])\n\t"
                     "fld ft11, 24(%[pattern])\n\t"
                     "ecall\n\t"
                     "fsd ft0, 0(%[values])\n\t"
                     "fsd fs0, 8(%[values])\n\t"
                     "fsd fa7, 16(%[values])\n\t"
                     "fsd ft11, 24(%[values])"
                     : "+r"(result)
                     : "r"(number), "r"(stack), [pattern] "r"(pattern), [values] "r"(values)
                     : "ft0", "fs0", "fa7", "ft11", "memory");
    return result;
}
#endif

static int registers_are_copied(void) {
    const uint64_t pattern[4] = PATTERN;
    uint64_t values[4] = {0};
    const long child = fork_with_registers(pattern, values);
    const int ok = memcmp(values, pattern, sizeof(pattern)) == 0;
    if (child == 0) _exit(ok ? STATUS : 1);
    return status_of((pid_t)child) == STATUS && ok;
}

/* The reader sees the end when the last program with a writing end has closed it */
static int pipe_between_programs(void) {
    static const char text[] = "from the child";
    char got[sizeof(text)] = {0};
    int ends[2];
    if (pipe(ends) != 0) return 0;
    const pid_t child = fork();
    if (child == 0) {
        (void)close(ends[0]);
        _exit(write(ends[1], text, sizeof(text)) == (ssize_t)sizeof(text) ? STATUS : 1);
    }
    int ok = child > 0 && close(ends[1]) == 0;
    ok = ok && read(ends[0], got, sizeof(got)) == (ssize_t)sizeof(got) &&
         memcmp(got, text, sizeof(text)) == 0 && read(ends[0], got, 1) == 0;
    return close(ends[0]) == 0 && status_of(child) == STATUS && ok;
}

static int waits_choose_children(void) {
    int hold[2];
    char byte;
    int status = 0;
    pid_t children[CHILDREN];
    if (waitpid(-1, &status, 0) != -1 || errno != ECHILD) return 0;
    if (pipe(hold) != 0) return 0;
    for (int i = 0; i < CHILDREN; ++i) {
        children[i] = fork();
        if (children[i] < 0) return 0;
        if (children[i] == 0) {
            (void)close(hold[1]);
            _exit(read(hold[0], &byte, 1) == 0 ? STATUS + i : 1);
        }
    }
    int ok = waitpid(-1, &status, WNOHANG) == 0 && waitpid(children[1], &status, WNOHANG) == 0 &&
             waitpid(getpid(), &status, 0) == -1 && errno == ECHILD;
    ok = close(hold[1]) == 0 && ok;
    ok = status_of(children[1]) == STATUS + 1 && ok;
    ok = waitpid(children[1], &status, 0) == -1 && errno == ECHILD && ok;
    int seen = 0;
    for (int i = 0; i < CHILDREN - 1; ++i) {
        const pid_t child = wait(&status);
        for (int k = 0; k < CHILDREN; ++k)
            if (child == children[k] && WIFEXITED(status) && WEXITSTATUS(status) == STATUS + k)
                seen |= 1 << k;
    }
    return close(hold[0]) == 0 && ok && seen == 5 && wait(&status) == -1 && errno == ECHILD;
}

static int fault_is_told(void) {
    int status = 0;
    const pid_t child = fork();
    if (child == 0) {
        (void)signal(SIGSEGV, SIG_DFL);
        volatile int *volatile nowhere = NULL;
        *nowhere = 1;
        _exit(0);
    }
    return child > 0 && waitpid(child, &status, 0) == child && WIFSIGNALED(status) &&
           WTERMSIG(status) == SIGSEGV;
}

/* Only the thread that calls fork() is in the child, and any thread may wait for it */
static void *fork_here(void *argument) {
    const pid_t child = fork();
    if (child == 0) _exit(STATUS);
    *(pid_t *)argument = child;
    return NULL;
}

static int threads_fork(void) {
    pthread_t thread;
    pid_t child = 0;
    return pthread_create(&thread, NULL, fork_here, &child) == 0 &&
           pthread_join(thread, NULL) == 0 && status_of(child) == STATUS;
}

/* A program goes on when its parent has ended, and gets another one */
static int grandchild_goes_on(void) {
    int hold[2];
    int answer[2];
    char byte = 'x';
    if (pipe(hold) != 0 || pipe(answer) != 0) return 0;
    const pid_t child = fork();
    if (child == 0) {
        const pid_t parent = getpid();
        const pid_t grandchild = fork();
        if (grandchild != 0) _exit(grandchild > 0 ? STATUS : 1);
        (void)close(hold[1]);
        if (read(hold[0], &byte, 1) == 0 && getppid() != parent)
            (void)!write(answer[1], &byte, 1);
        _exit(0);
    }
    int ok = status_of(child) == STATUS;
    ok = close(answer[1]) == 0 && close(hold[1]) == 0 && ok;
    ok = read(answer[0], &byte, 1) == 1 && read(answer[0], &byte, 1) == 0 && ok;
    return close(answer[0]) == 0 && close(hold[0]) == 0 && ok;
}

/* At a limit fork() fails, and works again when the others have ended */
static int limit_is_no_end(void) {
    int hold[2];
    char byte;
    int started = 0;
    if (pipe(hold) != 0) return 0;
    while (started < MANY) {
        const pid_t child = fork();
        if (child == 0) {
            (void)close(hold[1]);
            _exit(read(hold[0], &byte, 1) == 0 ? STATUS : 1);
        }
        if (child < 0 && errno != EAGAIN && errno != ENOMEM) return 0;
        if (child < 0) break;
        ++started;
    }
    int ok = started > 0 && close(hold[1]) == 0 && close(hold[0]) == 0;
    for (int i = 0; i < started; ++i) {
        int status = 0;
        ok = wait(&status) > 0 && WIFEXITED(status) && WEXITSTATUS(status) == STATUS && ok;
    }
    /* Another program may just now have as many as there can be */
    pid_t child;
    for (int i = 0; (child = fork()) < 0 && i < 1000; ++i) {
        const struct timespec pause = {.tv_nsec = 5000000L};
        (void)nanosleep(&pause, NULL);
    }
    if (child == 0) _exit(STATUS);
    return status_of(child) == STATUS && ok;
}

const char *programs_failed_step(void) {
    if (!memory_is_copied()) return "the memory of a child";
    if (!locked_memory_is_copied()) return "memory without access in a child";
    if (!registers_are_copied()) return "the registers of a child";
    if (!pipe_between_programs()) return "a pipe between programs";
    if (!waits_choose_children()) return "waiting for children";
    if (!fault_is_told()) return "a fault in a child";
    if (!threads_fork()) return "fork from a thread";
    if (!grandchild_goes_on()) return "a child without parent";
    if (!limit_is_no_end()) return "as many children as possible";
    return NULL;
}

int programs_leave_child(void) {
    const pid_t parent = getpid();
    const pid_t child = fork();
    if (child == 0) {
        const struct timespec length = {.tv_nsec = 100000000L};
        while (getppid() == parent) (void)nanosleep(&length, NULL);
        _exit(0);
    }
    return child > 0;
}
