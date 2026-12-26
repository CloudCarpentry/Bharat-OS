#ifndef BHARATLIBC_LOCK_H
#define BHARATLIBC_LOCK_H

#include <bharat/bsys/backend.h>

/* Starts as {0}. Needs the kernel only if a thread has to wait. */
typedef struct {
    uint32_t state; /* 0: free, 1: taken, 2: taken, and others may wait */
} bh_libc_lock_t;

static inline void bh_libc_lock(bh_libc_lock_t *lock) {
    uint32_t is_free = 0U;
    if (__atomic_compare_exchange_n(&lock->state, &is_free, 1U, 0, __ATOMIC_ACQUIRE,
                                    __ATOMIC_RELAXED)) return;
    const bh_bsys_backend_ops_t *backend = bh_bsys_get_backend();
    while (__atomic_exchange_n(&lock->state, 2U, __ATOMIC_ACQUIRE) != 0U) {
        if (backend != NULL && backend->wait != NULL) backend->wait(&lock->state, 2U);
    }
}

static inline void bh_libc_unlock(bh_libc_lock_t *lock) {
    if (__atomic_exchange_n(&lock->state, 0U, __ATOMIC_RELEASE) != 2U) return;
    const bh_bsys_backend_ops_t *backend = bh_bsys_get_backend();
    if (backend != NULL && backend->wake != NULL) backend->wake(&lock->state);
}

#endif
