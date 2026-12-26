#include <stdlib.h>
#include <string.h>

char *strndup(const char *s, size_t n) {
    const size_t length = strnlen(s, n);
    char *copy = malloc(length + 1U);
    if (copy != NULL) {
        memcpy(copy, s, length);
        copy[length] = '\0';
    }
    return copy;
}

char *strdup(const char *s) { return strndup(s, strlen(s)); }
