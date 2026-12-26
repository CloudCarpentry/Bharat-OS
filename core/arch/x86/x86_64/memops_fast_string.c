/*
 * kernel/src/arch/x86_64/memops_fast_string.c
 *
 * Integer-only memory operations. Most copies in the kernel are short, so those go by
 * words: starting a string instruction costs more than the whole copy. From
 * STRING_THRESHOLD bytes on, the string instructions win. They move single bytes only on
 * processors with Enhanced REP MOVSB (ERMS), and words on all others.
 */

#include "hal/hal_memops.h"

#define WORD ((size_t)8)
#define STRING_THRESHOLD ((size_t)256)

/* x86 allows unaligned access; the type tells the compiler so. */
typedef uint64_t __attribute__((aligned(1), may_alias)) word_t;

/* Reads each word before it writes it, and goes upwards: also right for a destination
 * that overlaps the source from below. */
static void copy_words_up(unsigned char *d, const unsigned char *s, size_t n) {
    for (; n >= WORD; n -= WORD, d += WORD, s += WORD) *(word_t *)d = *(const word_t *)s;
    while (n-- != 0u) *d++ = *s++;
}

static void set_words(unsigned char *d, uint64_t pattern, size_t n) {
    for (; n >= WORD; n -= WORD, d += WORD) *(word_t *)d = pattern;
    while (n-- != 0u) *d++ = (unsigned char)pattern;
}

static uint64_t repeat_byte(int c) {
    return (uint64_t)(unsigned char)c * UINT64_C(0x0101010101010101);
}

void *hal_memcpy_x86_gpr(void *dst, const void *src, size_t n) {
    unsigned char *d = dst;
    const unsigned char *s = src;
    if (n >= STRING_THRESHOLD) {
        size_t words = n / WORD;
        __asm__ __volatile__("rep movsq" : "+D"(d), "+S"(s), "+c"(words) : : "memory");
        n %= WORD;
    }
    copy_words_up(d, s, n);
    return dst;
}

void *hal_memset_x86_gpr(void *dst, int c, size_t n) {
    unsigned char *d = dst;
    const uint64_t pattern = repeat_byte(c);
    if (n >= STRING_THRESHOLD) {
        size_t words = n / WORD;
        __asm__ __volatile__("rep stosq" : "+D"(d), "+c"(words) : "a"(pattern) : "memory");
        n %= WORD;
    }
    set_words(d, pattern, n);
    return dst;
}

void *hal_memcpy_fast_string(void *dst, const void *src, size_t n) {
    if (n < STRING_THRESHOLD) {
        copy_words_up(dst, src, n);
        return dst;
    }
    void *d = dst;
    __asm__ __volatile__("rep movsb" : "+D"(d), "+S"(src), "+c"(n) : : "memory");
    return dst;
}

void *hal_memset_fast_string(void *dst, int c, size_t n) {
    if (n < STRING_THRESHOLD) {
        set_words(dst, repeat_byte(c), n);
        return dst;
    }
    void *d = dst;
    __asm__ __volatile__("rep stosb" : "+D"(d), "+c"(n) : "a"(c) : "memory");
    return dst;
}

void *hal_memmove_fast_string(void *dst, const void *src, size_t n) {
    const uintptr_t da = (uintptr_t)dst;
    const uintptr_t sa = (uintptr_t)src;

    if (n == 0u || da == sa) return dst;
    if (da < sa || da - sa >= n) return hal_memcpy_x86_gpr(dst, src, n);

    unsigned char *d = (unsigned char *)dst + n;
    const unsigned char *s = (const unsigned char *)src + n;
    /* Never expose DF=1 to an interrupt or exception handler. */
    for (; n >= WORD; n -= WORD) {
        d -= WORD;
        s -= WORD;
        *(word_t *)d = *(const word_t *)s;
    }
    while (n-- != 0u) *--d = *--s;
    return dst;
}

int hal_memcmp_x86_gpr(const void *lhs, const void *rhs, size_t n) {
    const unsigned char *a = lhs;
    const unsigned char *b = rhs;
    while (n-- != 0u) {
        const unsigned av = *a++;
        const unsigned bv = *b++;
        if (av != bv) return (int)av - (int)bv;
    }
    return 0;
}
