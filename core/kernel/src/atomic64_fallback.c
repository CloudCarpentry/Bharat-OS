#include "atomic.h"
#include "spinlock.h"
#include <stdbool.h>

#if ARCH_WORD_BITS == 32
/* Temporary shared compatibility backend for genuinely required atomic64
 * operations on 32-bit SMP targets.  Static zero initialization is valid for
 * spinlock_t and makes the lock usable before secondary CPUs start. */
static spinlock_t g_atomic64_lock = { .locked = { .value = 0 } };
static hal_irq_state_t g_atomic64_irq_state; /* belongs to the CPU that holds the lock */

/* Interrupt handlers use 64-bit atomics too: one that found the lock held by the code
 * it interrupted would wait for ever. */
void arch_atomic64_lock(void) {
    hal_irq_state_t state;
    spin_lock_irqsave(&g_atomic64_lock, &state);
    g_atomic64_irq_state = state;
}

void arch_atomic64_unlock(void) {
    spin_unlock_irqrestore(&g_atomic64_lock, g_atomic64_irq_state);
}

uint64_t __atomic_fetch_add_8(volatile void *ptr, uint64_t val, int memorder) {
    (void)memorder;
    arch_atomic64_lock();
    volatile uint64_t *p = (volatile uint64_t *)ptr;
    uint64_t old = *p;
    *p = old + val;
    arch_atomic64_unlock();
    return old;
}

uint64_t __atomic_load_8(const volatile void *ptr, int memorder) {
    (void)memorder;
    arch_atomic64_lock();
    const volatile uint64_t *p = (const volatile uint64_t *)ptr;
    uint64_t v = *p;
    arch_atomic64_unlock();
    return v;
}

uint64_t __atomic_fetch_or_8(volatile void *ptr, uint64_t val, int memorder) {
    (void)memorder;
    arch_atomic64_lock();
    volatile uint64_t *p = (volatile uint64_t *)ptr;
    uint64_t old = *p;
    *p = old | val;
    arch_atomic64_unlock();
    return old;
}

uint64_t __atomic_fetch_and_8(volatile void *ptr, uint64_t val, int memorder) {
    (void)memorder;
    arch_atomic64_lock();
    volatile uint64_t *p = (volatile uint64_t *)ptr;
    uint64_t old = *p;
    *p = old & val;
    arch_atomic64_unlock();
    return old;
}

uint64_t __umoddi3(uint64_t n, uint64_t d) {
    if (d == 0) return 0;
    uint64_t r = 0;
    for (int i = 63; i >= 0; --i) {
        r = (r << 1) | ((n >> i) & 1ULL);
        if (r >= d) {
            r -= d;
        }
    }
    return r;
}

void __atomic_store_8(volatile void *ptr, uint64_t val, int memorder) {
    (void)memorder;
    arch_atomic64_lock();
    volatile uint64_t *p = (volatile uint64_t *)ptr;
    *p = val;
    arch_atomic64_unlock();
}

uint64_t __atomic_exchange_8(volatile void *ptr, uint64_t newval, int memorder) {
    (void)memorder;
    arch_atomic64_lock();
    volatile uint64_t *p = (volatile uint64_t *)ptr;
    uint64_t old = *p;
    *p = newval;
    arch_atomic64_unlock();
    return old;
}

bool __atomic_compare_exchange_8(volatile void *ptr,
                                  void *expected,
                                  uint64_t desired,
                                  bool weak,
                                  int success_model,
                                  int failure_model) {
    (void)weak;
    (void)success_model;
    (void)failure_model;
    arch_atomic64_lock();
    volatile uint64_t *p = (volatile uint64_t *)ptr;
    uint64_t cur = *p;
    uint64_t exp;
    __builtin_memcpy(&exp, expected, sizeof(uint64_t));
    bool ok = (cur == exp);
    if (ok) {
        *p = desired;
    } else {
        __builtin_memcpy(expected, &cur, sizeof(uint64_t));
    }
    arch_atomic64_unlock();
    return ok;
}

uint64_t __atomic_add_fetch_8(volatile void *ptr, uint64_t val, int memorder) {
    (void)memorder;
    arch_atomic64_lock();
    volatile uint64_t *p = (volatile uint64_t *)ptr;
    uint64_t newval = *p + val;
    *p = newval;
    arch_atomic64_unlock();
    return newval;
}
#endif
