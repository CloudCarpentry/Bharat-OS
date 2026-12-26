#include <bharat/libc/config.h>
#include "memory_backend.h"

typedef uintptr_t __attribute__((may_alias)) word_t;
#define WORD sizeof(word_t)

/* Bytes until dst is at the start of a word, but at most n */
static size_t bytes_to_word(const void *dst, size_t n) {
    const size_t bytes = (0U - (uintptr_t)dst) % WORD;
    return bytes < n ? bytes : n;
}

static void *gpr_copy(void *dst, const void *src, size_t n) {
    unsigned char *d = dst;
    const unsigned char *s = src;
    if (((uintptr_t)d - (uintptr_t)s) % WORD == 0U) {
        for (size_t i = bytes_to_word(d, n); i != 0U; --i, --n) *d++ = *s++;
        for (; n >= WORD; d += WORD, s += WORD, n -= WORD) *(word_t *)d = *(const word_t *)s;
    }
    while (n-- != 0u) *d++ = *s++;
    return dst;
}

static void *gpr_move(void *dst, const void *src, size_t n) {
    const uintptr_t da = (uintptr_t)dst;
    const uintptr_t sa = (uintptr_t)src;
    if (n == 0u || da == sa) return dst;
    if (da < sa || da - sa >= n) return gpr_copy(dst, src, n);
    unsigned char *d = (unsigned char *)dst + n;
    const unsigned char *s = (const unsigned char *)src + n;
    while (n-- != 0u) *--d = *--s;
    return dst;
}

static void *gpr_set(void *dst, int c, size_t n) {
    unsigned char *d = dst;
    const unsigned char v = (unsigned char)c;
    const word_t word = (word_t)-1 / 0xFFU * v;
    for (size_t i = bytes_to_word(d, n); i != 0U; --i, --n) *d++ = v;
    for (; n >= WORD; d += WORD, n -= WORD) *(word_t *)d = word;
    while (n-- != 0u) *d++ = v;
    return dst;
}

static int gpr_compare(const void *lhs, const void *rhs, size_t n) {
    const unsigned char *a = lhs;
    const unsigned char *b = rhs;
    while (n-- != 0u) {
        const unsigned av = *a++;
        const unsigned bv = *b++;
        if (av != bv) return (int)av - (int)bv;
    }
    return 0;
}

const bh_libc_memops_backend_t bh_libc_portable_memops = {
    gpr_copy, gpr_move, gpr_set, gpr_compare
};

#if defined(BH_LIBC_ARCH_X86_64)
static void *erms_copy(void *dst, const void *src, size_t n) {
    void *ret = dst;
    __asm__ __volatile__("rep movsb" : "+D"(dst), "+S"(src), "+c"(n) : : "memory");
    return ret;
}
static void *erms_set(void *dst, int c, size_t n) {
    void *ret = dst;
    __asm__ __volatile__("rep stosb" : "+D"(dst), "+c"(n) : "a"(c) : "memory");
    return ret;
}
static const bh_libc_memops_backend_t erms_backend = {
    erms_copy, gpr_move, erms_set, gpr_compare
};
#endif

const bh_libc_memops_backend_t *
bh_libc_arch_memops_select(const bharat_cpu_features_v1_t *features) {
#if defined(BH_LIBC_ARCH_X86_64)
    if ((features->feature_words[0] &
         (1ULL << BHARAT_CPU_FEATURE_FAST_STRING)) != 0u) {
        return &erms_backend;
    }
#else
    (void)features;
#endif
    return &bh_libc_portable_memops;
}
