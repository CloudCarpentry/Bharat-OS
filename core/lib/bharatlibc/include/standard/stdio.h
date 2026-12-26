#ifndef BHARATLIBC_STDIO_H
#define BHARATLIBC_STDIO_H

#include <stdarg.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EOF (-1)

/* Output only: there is nothing yet that a native program could open or read. Nothing is
 * kept in a buffer after a call. One call is written without output of other threads in
 * between. */
typedef struct bh_file FILE;
extern FILE *const stdout;
extern FILE *const stderr;
#ifndef stdout /* host_names.h has its own */
#define stdout stdout
#define stderr stderr
#endif

#define BH_PRINTF_LIKE(string, first) __attribute__((__format__(__printf__, string, first)))

/* Formats: d i u o x X c s p f F e E g G and %, with flags, width, precision and the sizes
 * hh h l ll j z t. Others (a, n, L, wide characters) fail with EINVAL. */
int printf(const char *format, ...) BH_PRINTF_LIKE(1, 2);
int fprintf(FILE *file, const char *format, ...) BH_PRINTF_LIKE(2, 3);
int snprintf(char *buffer, size_t size, const char *format, ...) BH_PRINTF_LIKE(3, 4);
int sprintf(char *buffer, const char *format, ...) BH_PRINTF_LIKE(2, 3);
int vprintf(const char *format, va_list arguments) BH_PRINTF_LIKE(1, 0);
int vfprintf(FILE *file, const char *format, va_list arguments) BH_PRINTF_LIKE(2, 0);
int vsnprintf(char *buffer, size_t size, const char *format, va_list arguments)
    BH_PRINTF_LIKE(3, 0);
int vsprintf(char *buffer, const char *format, va_list arguments) BH_PRINTF_LIKE(2, 0);

int putchar(int c);
int putc(int c, FILE *file);
int fputc(int c, FILE *file);
int puts(const char *s);
int fputs(const char *s, FILE *file);
size_t fwrite(const void *data, size_t size, size_t count, FILE *file);
void perror(const char *prefix);

int fflush(FILE *file);
int ferror(FILE *file);
void clearerr(FILE *file);

#ifdef __cplusplus
}
#endif

#endif /* BHARATLIBC_STDIO_H */
