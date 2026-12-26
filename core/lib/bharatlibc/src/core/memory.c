#include <bharat/libc/memops.h>
#include <string.h>

#include "memory_backend.h"

static const bh_libc_memops_backend_t *selected_backend = &bh_libc_portable_memops;
/* CRT owns 0 -> 1 -> 2 publication; readers acquire the immutable pointer. */
static int resolver_state;

bool bh_libc_memops_init(const bharat_cpu_features_v1_t *features) {
    if (features == NULL || features->abi_version != BHARAT_CPU_FEATURES_ABI_V1 ||
        features->size < sizeof(*features)) return false;
    int expected = 0;
    if (!__atomic_compare_exchange_n(&resolver_state, &expected, 1, false,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return false;
    const bh_libc_memops_backend_t *candidate = bh_libc_arch_memops_select(features);
    if (candidate != NULL) __atomic_store_n(&selected_backend, candidate, __ATOMIC_RELEASE);
    __atomic_store_n(&resolver_state, 2, __ATOMIC_RELEASE);
    return true;
}

void *memcpy(void *restrict dest, const void *restrict src, size_t n) {
    return __atomic_load_n(&selected_backend, __ATOMIC_ACQUIRE)->copy(dest, src, n);
}
void *memmove(void *dest, const void *src, size_t n) {
    return __atomic_load_n(&selected_backend, __ATOMIC_ACQUIRE)->move(dest, src, n);
}
void *memset(void *dest, int c, size_t n) {
    return __atomic_load_n(&selected_backend, __ATOMIC_ACQUIRE)->set(dest, c, n);
}
int memcmp(const void *lhs, const void *rhs, size_t n) {
    return __atomic_load_n(&selected_backend, __ATOMIC_ACQUIRE)->compare(lhs, rhs, n);
}
