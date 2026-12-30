#ifndef BHARAT_SDK_THREAD_H
#define BHARAT_SDK_THREAD_H

#include <bharat/process.h>

#if defined(__cplusplus)
extern "C" {
#endif

/*
 * Threads of one program, and what they use to wait for each other. bh_thread_create() is in
 * bharat/process.h. All of them return BH_OK or an error.
 *
 * Every thread has its own variables marked _Thread_local, which start with their initial
 * values. The program ends when main() returns or any thread calls bh_exit(), also if other
 * threads still run.
 */

/* Waits until the thread has ended, and gives back what it used. Each thread has to be joined
 * once, by any other thread. After BH_ERR_TIMEOUT the thread still runs and can be joined
 * later. BH_ERR_BUSY: another thread already waits for it. */
bh_status_t bh_thread_join(bh_handle_t thread, uint64_t timeout_ns);

/* Ends the calling thread, as returning from its function does. */
#if defined(__cplusplus)
[[noreturn]]
#else
_Noreturn
#endif
void bh_thread_exit(void);

/* A lock that needs the kernel only if a thread has to wait. Start with BH_MUTEX_INIT, or all
 * zero. The thread that has it unlocks it, and must not lock it again before. */
typedef struct bh_mutex {
    uint32_t state;
} bh_mutex_t;
#define BH_MUTEX_INIT {0u}

bh_status_t bh_mutex_lock(bh_mutex_t *mutex);
bh_status_t bh_mutex_try_lock(bh_mutex_t *mutex); /* BH_ERR_BUSY if it is taken */
bh_status_t bh_mutex_unlock(bh_mutex_t *mutex);

/* The same for threads of different priority, on Bharat-OS: while a thread waits for the lock, the
 * one that has it runs with at least the same priority, and so does the one that this one waits
 * for. So threads of a priority in between cannot make the wait longer. The next one to get the
 * lock is the one with the highest priority. Start with BH_RT_MUTEX_INIT, or all zero.
 *
 * bh_rt_mutex_lock(): BH_ERR_BUSY if the caller has the lock already, or if whoever has it waits
 * for the caller. BH_ERR_BAD_STATE if a thread ended while it had the lock: what the lock
 * protects may be half changed, and nobody gets the lock any more. */
typedef struct bh_rt_mutex {
    uint32_t state;
} bh_rt_mutex_t;
#define BH_RT_MUTEX_INIT {0u}

bh_status_t bh_rt_mutex_lock(bh_rt_mutex_t *mutex, uint64_t timeout_ns);
bh_status_t bh_rt_mutex_try_lock(bh_rt_mutex_t *mutex); /* BH_ERR_BUSY if it is taken */
bh_status_t bh_rt_mutex_unlock(bh_rt_mutex_t *mutex);   /* BH_ERR_BAD_STATE if others have it */

/* Where threads wait for a change of what a mutex protects. Start with BH_CONDITION_INIT, or
 * all zero.
 *
 * bh_condition_wait() unlocks the mutex while it waits, and has it again when it returns,
 * whatever it returns. It may also return BH_OK without a signal, so always look again:
 *
 *     while (!ready) status = bh_condition_wait(&changed, &mutex, BH_TIMEOUT_INFINITE);
 */
typedef struct bh_condition {
    uint32_t sequence;
    uint32_t waiting;
} bh_condition_t;
#define BH_CONDITION_INIT {0u, 0u}

bh_status_t bh_condition_wait(bh_condition_t *condition, bh_mutex_t *mutex, uint64_t timeout_ns);
/* Wake at least one of the threads that wait, or all. Change what they wait for first, with
 * the mutex locked. */
bh_status_t bh_condition_signal(bh_condition_t *condition);
bh_status_t bh_condition_broadcast(bh_condition_t *condition);

#if defined(__cplusplus)
}
#endif

#endif
