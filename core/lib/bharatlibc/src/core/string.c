#include <stdint.h>
#include <string.h>

size_t strlen(const char *s) {
    size_t length = 0;
    while (s[length] != '\0') ++length;
    return length;
}

size_t strnlen(const char *s, size_t limit) {
    size_t length = 0;
    while (length < limit && s[length] != '\0') ++length;
    return length;
}

int strcmp(const char *s1, const char *s2) {
    while (*s1 != '\0' && *s1 == *s2) {
        ++s1;
        ++s2;
    }
    return *(const unsigned char *)s1 - *(const unsigned char *)s2;
}

int strncmp(const char *s1, const char *s2, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        const unsigned char a = (unsigned char)s1[i];
        const unsigned char b = (unsigned char)s2[i];
        if (a != b) return a - b;
        if (a == 0U) break;
    }
    return 0;
}

void *memchr(const void *s, int c, size_t n) {
    const unsigned char *bytes = s;
    for (size_t i = 0; i < n; ++i) {
        if (bytes[i] == (unsigned char)c) return (void *)(uintptr_t)&bytes[i];
    }
    return NULL;
}

char *strcpy(char *restrict dest, const char *restrict src) {
    size_t i = 0;
    while ((dest[i] = src[i]) != '\0') ++i;
    return dest;
}

char *strncpy(char *restrict dest, const char *restrict src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i] != '\0'; ++i) dest[i] = src[i];
    for (; i < n; ++i) dest[i] = '\0';
    return dest;
}

char *strcat(char *restrict dest, const char *restrict src) {
    (void)strcpy(dest + strlen(dest), src);
    return dest;
}

char *strncat(char *restrict dest, const char *restrict src, size_t n) {
    char *end = dest + strlen(dest);
    const size_t length = strnlen(src, n);
    memcpy(end, src, length);
    end[length] = '\0';
    return dest;
}

size_t strlcpy(char *restrict dest, const char *restrict src, size_t size) {
    const size_t length = strlen(src);
    if (size != 0U) {
        const size_t copied = length < size ? length : size - 1U;
        memcpy(dest, src, copied);
        dest[copied] = '\0';
    }
    return length;
}

size_t strlcat(char *restrict dest, const char *restrict src, size_t size) {
    const size_t used = strnlen(dest, size);
    if (used == size) return size + strlen(src);
    return used + strlcpy(dest + used, src, size - used);
}

char *strchr(const char *s, int c) {
    for (;; ++s) {
        if (*s == (char)c) return (char *)(uintptr_t)s;
        if (*s == '\0') return NULL;
    }
}

char *strrchr(const char *s, int c) {
    for (size_t i = strlen(s) + 1U; i > 0U; --i) {
        if (s[i - 1U] == (char)c) return (char *)(uintptr_t)&s[i - 1U];
    }
    return NULL;
}

char *strstr(const char *text, const char *wanted) {
    const size_t length = strlen(wanted);
    for (;; ++text) {
        if (strncmp(text, wanted, length) == 0) return (char *)(uintptr_t)text;
        if (*text == '\0') return NULL;
    }
}

/* Length of the start of s in which each character is in set, or is not in it */
static size_t span(const char *s, const char *set, int in_set) {
    size_t i = 0;
    while (s[i] != '\0' && (strchr(set, s[i]) != NULL) == in_set) ++i;
    return i;
}

size_t strspn(const char *s, const char *accept) { return span(s, accept, 1); }
size_t strcspn(const char *s, const char *reject) { return span(s, reject, 0); }

char *strpbrk(const char *s, const char *accept) {
    s += strcspn(s, accept);
    return *s != '\0' ? (char *)(uintptr_t)s : NULL;
}

char *strtok_r(char *restrict s, const char *restrict separators, char **restrict state) {
    if (s == NULL) s = *state;
    s += strspn(s, separators);
    char *end = s + strcspn(s, separators);
    *state = *end != '\0' ? end + 1 : end;
    if (*s == '\0') return NULL;
    *end = '\0';
    return s;
}
