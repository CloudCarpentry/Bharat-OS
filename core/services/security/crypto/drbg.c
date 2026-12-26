#include <stddef.h>
#include <stdint.h>
#include "crypto_service.h"

/*
 * Fail-closed DRBG adapter.
 * No fake PRNG or hardcoded seed is used: targets must register a real
 * hardware/kernel entropy source via drbg_set_entropy_source(), otherwise
 * drbg_random_bytes() returns -1.
 */
static drbg_entropy_fn_t g_entropy_fn = NULL;
static void *g_entropy_ctx = NULL;
static int g_drbg_seeded = 0;

void drbg_init(void) {
    g_drbg_seeded = (g_entropy_fn != NULL) ? 1 : 0;
}

void drbg_set_entropy_source(drbg_entropy_fn_t fn, void *ctx) {
    g_entropy_fn = fn;
    g_entropy_ctx = ctx;
    g_drbg_seeded = (fn != NULL) ? 1 : 0;
}

int drbg_is_seeded(void) {
    return (g_drbg_seeded && g_entropy_fn != NULL) ? 1 : 0;
}

int drbg_random_bytes(uint8_t *out, size_t len) {
    if (!out || len == 0) {
        return -1;
    }
    if (!g_entropy_fn) {
        return -1; /* Fail closed: no entropy source registered */
    }
    return g_entropy_fn(out, len, g_entropy_ctx);
}
