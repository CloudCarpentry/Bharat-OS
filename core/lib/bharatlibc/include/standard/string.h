#ifndef BHARATLIBC_STRING_H
#define BHARATLIBC_STRING_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#define restrict
#endif

void *memcpy(void *restrict dest, const void *restrict src, size_t n);
void *memmove(void *dest, const void *src, size_t n);
void *memset(void *s, int c, size_t n);
int memcmp(const void *s1, const void *s2, size_t n);
void *memchr(const void *s, int c, size_t n);

size_t strlen(const char *s);
size_t strnlen(const char *s, size_t limit);
int strcmp(const char *s1, const char *s2);
int strncmp(const char *s1, const char *s2, size_t n);

char *strcpy(char *restrict dest, const char *restrict src);
/* Writes exactly n bytes, and no end of string if src has n or more characters */
char *strncpy(char *restrict dest, const char *restrict src, size_t n);
char *strcat(char *restrict dest, const char *restrict src);
char *strncat(char *restrict dest, const char *restrict src, size_t n);
/* Always end the string if size is not 0. The result is the length that was wanted, so the
 * string was cut if that is size or more. */
size_t strlcpy(char *restrict dest, const char *restrict src, size_t size);
size_t strlcat(char *restrict dest, const char *restrict src, size_t size);

char *strchr(const char *s, int c);
char *strrchr(const char *s, int c);
char *strstr(const char *text, const char *wanted);
size_t strspn(const char *s, const char *accept);
size_t strcspn(const char *s, const char *reject);
char *strpbrk(const char *s, const char *accept);
char *strtok_r(char *restrict s, const char *restrict separators, char **restrict state);

/* From malloc() */
char *strdup(const char *s);
char *strndup(const char *s, size_t n);

/* A constant text, also for an unknown number */
char *strerror(int number);

#ifdef __cplusplus
#undef restrict
}
#endif

#endif /* BHARATLIBC_STRING_H */
