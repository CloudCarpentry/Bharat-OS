#define _GNU_SOURCE
#include "reference.h"

#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

int ref_vsnprintf(char *buffer, size_t size, const char *format, va_list arguments) {
    return vsnprintf(buffer, size, format, arguments);
}

#define WITH_ERROR(type, call)  \
    errno = 0;                  \
    const type value = call;    \
    *error = errno;             \
    return value

long long ref_strtoll(const char *s, char **end, int base, int *error) {
    WITH_ERROR(long long, strtoll(s, end, base));
}
unsigned long long ref_strtoull(const char *s, char **end, int base, int *error) {
    WITH_ERROR(unsigned long long, strtoull(s, end, base));
}
long ref_strtol(const char *s, char **end, int base, int *error) {
    WITH_ERROR(long, strtol(s, end, base));
}

size_t ref_strspn(const char *s, const char *accept) { return strspn(s, accept); }
size_t ref_strcspn(const char *s, const char *reject) { return strcspn(s, reject); }
char *ref_strstr(const char *text, const char *wanted) { return strstr(text, wanted); }
int ref_strncmp(const char *a, const char *b, size_t n) { return strncmp(a, b, n); }

int ref_isctype(int which, int c) {
    switch (which) {
    case 0: return isalnum(c);
    case 1: return isalpha(c);
    case 2: return isblank(c);
    case 3: return iscntrl(c);
    case 4: return isdigit(c);
    case 5: return isgraph(c);
    case 6: return islower(c);
    case 7: return isprint(c);
    case 8: return ispunct(c);
    case 9: return isspace(c);
    case 10: return isupper(c);
    case 11: return isxdigit(c);
    case 12: return tolower(c);
    default: return toupper(c);
    }
}

typedef struct {
    void (*function)(void *, unsigned);
    void *argument;
    unsigned index;
} start_t;

static void *run(void *pointer) {
    const start_t *start = pointer;
    start->function(start->argument, start->index);
    return NULL;
}

void ref_run_threads(void (*function)(void *, unsigned), void *argument, unsigned count) {
    pthread_t threads[16];
    start_t starts[16];
    if (count > 16U) abort();
    for (unsigned i = 0; i < count; ++i) {
        starts[i] = (start_t){function, argument, i};
        if (pthread_create(&threads[i], NULL, run, &starts[i]) != 0) abort();
    }
    for (unsigned i = 0; i < count; ++i) pthread_join(threads[i], NULL);
}

int ref_run_process(void (*function)(void), char *errors, size_t size) {
    int ends[2];
    if (pipe(ends) != 0) abort();
    fflush(NULL);
    const pid_t child = fork();
    if (child < 0) abort();
    if (child == 0) {
        dup2(ends[1], 2);
        close(ends[0]);
        close(ends[1]);
        function();
        _exit(99);
    }
    close(ends[1]);
    size_t length = 0;
    ssize_t got;
    while (length < size - 1U && (got = read(ends[0], errors + length, size - 1U - length)) > 0) {
        length += (size_t)got;
    }
    errors[length] = '\0';
    close(ends[0]);
    int status = 0;
    waitpid(child, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : REF_FAULT;
}

int ref_map(uintptr_t address, size_t length) {
    return mmap((void *)address, length, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0) ==
           (void *)address;
}
void ref_unmap(uintptr_t address, size_t length) {
    if (munmap((void *)address, length) != 0) abort();
}
