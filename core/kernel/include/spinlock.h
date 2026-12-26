#ifndef BHARAT_SPINLOCK_H
#define BHARAT_SPINLOCK_H

#include <stdbool.h>
#include "atomic.h"
#include "arch/cpu_relax.h"
#include "lock_watch.h"
#include <hal/hal_cpu.h>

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
}

static inline bool spin_trylock(spinlock_t* lock) {
    return !__atomic_test_and_set(&lock->locked.value, __ATOMIC_ACQUIRE);
}

static inline void spin_unlock(spinlock_t* lock) {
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
