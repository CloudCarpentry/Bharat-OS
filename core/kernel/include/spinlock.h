#ifndef BHARAT_SPINLOCK_H
#define BHARAT_SPINLOCK_H

#include <stdbool.h>
#include "atomic.h"
#include "arch/cpu_relax.h"
#include "lock_watch.h"
#include <hal/hal_cpu.h>
#if defined(BHARAT_RESPONSE_BENCHMARK)
#include "hold_times.h"
#endif

typedef struct {
    atomic_t locked;
} spinlock_t;

static inline void spin_lock_init(spinlock_t* lock) {
    atomic_set(&lock->locked, 0);
}

static inline void spin_lock(spinlock_t* lock) {
    uint32_t polls = 0U;
    uint64_t since = 0U;
    while (__atomic_test_and_set(&lock->locked.value, __ATOMIC_ACQUIRE)) {
        bh_lock_waited(&polls, &since);
        // Architecture-specific wait hint to reduce contention/power.
        arch_cpu_relax();
    }
#if defined(BHARAT_RESPONSE_BENCHMARK)
    if (bh_hold_locked) bh_hold_locked(lock);
#endif
}

static inline bool spin_trylock(spinlock_t* lock) {
#if defined(BHARAT_RESPONSE_BENCHMARK)
    if (__atomic_test_and_set(&lock->locked.value, __ATOMIC_ACQUIRE)) return false;
    if (bh_hold_locked) bh_hold_locked(lock);
    return true;
#else
    return !__atomic_test_and_set(&lock->locked.value, __ATOMIC_ACQUIRE);
#endif
}

static inline void spin_unlock(spinlock_t* lock) {
#if defined(BHARAT_RESPONSE_BENCHMARK)
    if (bh_hold_unlocked) bh_hold_unlocked(lock);
#endif
    __atomic_clear(&lock->locked.value, __ATOMIC_RELEASE);
}

static inline void spin_lock_irqsave(spinlock_t* lock, hal_irq_state_t* state) {
    *state = hal_irq_save_disable();
    spin_lock(lock);
}

static inline void spin_unlock_irqrestore(spinlock_t* lock, hal_irq_state_t state) {
    spin_unlock(lock);
    hal_irq_restore(state);
}

#endif // BHARAT_SPINLOCK_H
