#ifndef BHARATLIBC_STDLIB_H
#define BHARATLIBC_STDLIB_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1

/* Any thread may call these. The memory is aligned for every type (16 bytes). If there is
 * none, they return NULL and errno is ENOMEM. A pointer that was already freed, or that did
 * not come from here, ends the program. */
void *malloc(size_t size);
void *calloc(size_t count, size_t size);
void *realloc(void *pointer, size_t size); /* size 0 is like size 1 */
void *aligned_alloc(size_t alignment, size_t size);
void free(void *pointer);

/* The program ends when its first thread ends. In another thread, exit() runs the functions
 * of atexit() and then ends only that thread, see docs/architecture.md. abort() ends the
 * whole program from any thread. */
void exit(int status) __attribute__((noreturn));
void _Exit(int status) __attribute__((noreturn));
void abort(void) __attribute__((noreturn));
int atexit(void (*function)(void));

/* A native program has no environment, so this is always NULL */
char *getenv(const char *name);

int atoi(const char *s);
long atol(const char *s);
long long atoll(const char *s);
long strtol(const char *s, char **end, int base);
long long strtoll(const char *s, char **end, int base);
unsigned long strtoul(const char *s, char **end, int base);
unsigned long long strtoull(const char *s, char **end, int base);

typedef struct { int quot, rem; } div_t;
typedef struct { long quot, rem; } ldiv_t;
typedef struct { long long quot, rem; } lldiv_t;

int abs(int value);
long labs(long value);
long long llabs(long long value);
div_t div(int dividend, int divisor);
ldiv_t ldiv(long dividend, long divisor);
lldiv_t lldiv(long long dividend, long long divisor);

/* Sorts in place, without more memory or recursion, in n log n steps for every input */
void qsort(void *base, size_t count, size_t size, int (*compare)(const void *, const void *));
void *bsearch(const void *key, const void *base, size_t count, size_t size,
              int (*compare)(const void *, const void *));

#ifdef __cplusplus
}
#endif

#endif /* BHARATLIBC_STDLIB_H */
