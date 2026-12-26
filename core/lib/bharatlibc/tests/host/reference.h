#ifndef BHARATLIBC_REFERENCE_H
#define BHARATLIBC_REFERENCE_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

/* The C library of Linux, to compare with. reference.c is compiled without host_names.h. */
int ref_vsnprintf(char *buffer, size_t size, const char *format, va_list arguments);
long long ref_strtoll(const char *s, char **end, int base, int *error);
unsigned long long ref_strtoull(const char *s, char **end, int base, int *error);
long ref_strtol(const char *s, char **end, int base, int *error);
size_t ref_strspn(const char *s, const char *accept);
size_t ref_strcspn(const char *s, const char *reject);
char *ref_strstr(const char *text, const char *wanted);
int ref_strncmp(const char *a, const char *b, size_t n);
int ref_isctype(int which, int c);

/* Runs function(argument, index) in that many threads and waits for them */
void ref_run_threads(void (*function)(void *, unsigned), void *argument, unsigned count);
/* Runs the function in another process and returns the exit status, or -1 after a signal.
 * What it writes to stderr is returned as a string. */
#define REF_FAULT (-1) /* a signal ended it */
int ref_run_process(void (*function)(void), char *errors, size_t size);

/* Memory at that address of the test itself. False if something is there. */
int ref_map(uintptr_t address, size_t length);
void ref_unmap(uintptr_t address, size_t length);

#endif
