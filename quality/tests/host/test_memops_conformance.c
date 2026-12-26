#include "hal/hal_memops.h"

#include <stdint.h>
#include <stdio.h>

#define ARENA_SIZE 16480u
#define GUARD_SIZE 32u

/* The implementations that can run on the machine that runs the test */
typedef struct {
    const char *name;
    void *(*copy)(void *, const void *, size_t);
    void *(*set)(void *, int, size_t);
    void *(*move)(void *, const void *, size_t);
    int (*compare)(const void *, const void *, size_t);
} memops_t;

#if defined(__x86_64__)
void *hal_memcpy_fast_string(void *, const void *, size_t);
void *hal_memset_fast_string(void *, int, size_t);
void *hal_memmove_fast_string(void *, const void *, size_t);
int hal_memcmp_x86_gpr(const void *, const void *, size_t);
void *hal_memcpy_x86_gpr(void *, const void *, size_t);
void *hal_memset_x86_gpr(void *, int, size_t);
#endif

static const memops_t g_memops[] = {
    {"scalar", hal_memcpy_scalar, hal_memset_scalar, hal_memmove_scalar, hal_memcmp_scalar},
#if defined(__x86_64__)
    {"x86 words", hal_memcpy_x86_gpr, hal_memset_x86_gpr, hal_memmove_fast_string, hal_memcmp_x86_gpr},
    {"x86 fast string", hal_memcpy_fast_string, hal_memset_fast_string, hal_memmove_fast_string,
     hal_memcmp_x86_gpr},
#endif
};

static uint8_t actual[ARENA_SIZE];
static uint8_t expected[ARENA_SIZE];
static size_t fake_cpu;
static unsigned backend_calls;

static size_t current_cpu(void) { return fake_cpu; }
static void *marked_copy(void *d, const void *s, size_t n) {
    ++backend_calls;
    return hal_memcpy_scalar(d, s, n);
}
static void *marked_set(void *d, int c, size_t n) {
    ++backend_calls;
    return hal_memset_scalar(d, c, n);
}
static void *marked_move(void *d, const void *s, size_t n) {
    ++backend_calls;
    return hal_memmove_scalar(d, s, n);
}
static int marked_compare(const void *a, const void *b, size_t n) {
    ++backend_calls;
    return hal_memcmp_scalar(a, b, n);
}

static void model_move(uint8_t *dst, const uint8_t *src, size_t n) {
    const uintptr_t da = (uintptr_t)dst;
    const uintptr_t sa = (uintptr_t)src;

    if (n == 0u || da == sa) return;
    if (da < sa || da - sa >= n) {
        while (n-- != 0u) *dst++ = *src++;
    } else {
        dst += n;
        src += n;
        while (n-- != 0u) *--dst = *--src;
    }
}

static void reset(void) {
    for (size_t i = 0; i < ARENA_SIZE; ++i) {
        actual[i] = (uint8_t)((i * 37u + 11u) & 0xffu);
        expected[i] = actual[i];
    }
}

static int equal(void) {
    for (size_t i = 0; i < ARENA_SIZE; ++i) {
        if (actual[i] != expected[i]) return 0;
    }
    return 1;
}

static int check_length(const memops_t *ops, size_t n) {
    for (size_t sa = 0; sa < 16u; ++sa) {
        for (size_t da = 0; da < 16u; ++da) {
            const size_t src = GUARD_SIZE + sa;
            const size_t dst = GUARD_SIZE + 4128u + da;
            reset();
            model_move(expected + dst, expected + src, n);
            if (ops->copy(actual + dst, actual + src, n) != actual + dst || !equal()) return 1;

            reset();
            for (size_t i = 0; i < n; ++i) expected[dst + i] = 0xa5u;
            if (ops->set(actual + dst, 0xa5, n) != actual + dst || !equal()) return 2;
        }
    }
    return 0;
}

static int check_overlap(const memops_t *ops, size_t n) {
    const size_t base = GUARD_SIZE + 4097u;
    const size_t shifts[] = {0u, 1u, 7u, 8u, 9u, n == 0u ? 0u : n - 1u, n, n + 1u};

    for (size_t i = 0; i < sizeof(shifts) / sizeof(shifts[0]); ++i) {
        const size_t shift = shifts[i];
        reset();
        model_move(expected + base + shift, expected + base, n);
        if (ops->move(actual + base + shift, actual + base, n) != actual + base + shift || !equal()) return 3;

        reset();
        model_move(expected + base - shift, expected + base, n);
        if (ops->move(actual + base - shift, actual + base, n) != actual + base - shift || !equal()) return 4;
    }
    return 0;
}

static int check_compare(const memops_t *ops) {
    reset();
    for (size_t n = 0; n <= 40u; ++n) {
        if (ops->compare(actual, expected, n) != 0) return 5;
        actual[n] ^= 0x80u; /* also decides the sign: bytes compare without one */
        if (ops->compare(actual, expected, n) != 0) return 6;
        const int order = ops->compare(actual, expected, n + 1u);
        if (order == 0 || (order < 0) != (actual[n] < expected[n])) return 7;
        actual[n] = expected[n];
    }
    return 0;
}

static int check_memops(const memops_t *ops) {
    static const size_t edges[] = {511u, 512u, 513u, 1023u, 1024u, 1025u, 4095u, 4096u, 4097u};
    int rc = check_compare(ops);
    for (size_t n = 0; rc == 0 && n <= 272u; ++n) {
        rc = check_length(ops, n);
        if (rc == 0) rc = check_overlap(ops, n);
    }
    for (size_t i = 0; rc == 0 && i < sizeof(edges) / sizeof(edges[0]); ++i) {
        rc = check_length(ops, edges[i]);
        if (rc == 0) rc = check_overlap(ops, edges[i]);
    }
    return rc;
}

int main(void) {
    const hal_memops_backend_t backend = {
        .copy = marked_copy,
        .set = marked_set,
        .move = marked_move,
        .compare = marked_compare,
        .context_flags = BH_MEMCTX_F_DEFAULT | BH_MEMCTX_F_NO_SIMD,
        .implementation_flags = HAL_MEMOPS_IMPL_F_GPR_ONLY,
    };
    uint8_t probe[8] = {0};
    if (hal_memops_freeze()) return 21; /* nobody could tell which CPU asks */
    if (!hal_memops_begin(current_cpu) || !hal_memops_register(1u, &backend)) return 10;
    fake_cpu = 1u;
    (void)hal_memset(probe, 1, sizeof(probe), BH_MEMCTX_F_DEFAULT);
    if (backend_calls != 0u) return 11; /* never dispatch before freeze */
    if (!hal_memops_freeze() || hal_memops_register(0u, &backend)) return 12;
    (void)hal_memset(probe, 2, sizeof(probe), BH_MEMCTX_F_DEFAULT);
    if (backend_calls != 1u) return 13;
    if (hal_memcmp(probe, probe, sizeof(probe), BH_MEMCTX_F_DEFAULT) != 0 ||
        backend_calls != 2u) return 16;
    (void)hal_memset(probe, 3, sizeof(probe), BH_MEMCTX_F_IRQ_SAFE);
    (void)hal_memcpy(probe, probe, 0u, BH_MEMCTX_F_EARLY_BOOT);
    if (backend_calls != 2u) return 14; /* emergency contexts are always scalar */
    fake_cpu = 0u;
    (void)hal_memmove(probe, probe, 0u, BH_MEMCTX_F_DEFAULT);
    if (backend_calls != 2u) return 15; /* unregistered core is scalar */
    /* A CPU that starts after the freeze: only itself, and only once */
    if (hal_memops_register(2u, &backend) || hal_memops_is_registered(2u)) return 17;
    fake_cpu = 2u;
    if (!hal_memops_register(2u, &backend) || !hal_memops_is_registered(2u)) return 18;
    if (hal_memops_register(2u, &backend) || hal_memops_is_registered(0u) ||
        hal_memops_is_registered(HAL_MEMOPS_MAX_CPUS)) return 19;
    (void)hal_memset(probe, 4, sizeof(probe), BH_MEMCTX_F_DEFAULT);
    if (backend_calls != 3u) return 20;
    for (size_t i = 0; i < sizeof(g_memops) / sizeof(g_memops[0]); ++i) {
        const int rc = check_memops(&g_memops[i]);
        if (rc != 0) {
            printf("%s failed: %d\n", g_memops[i].name, rc);
            return rc;
        }
    }
    puts("memops conformance passed");
    return 0;
}
