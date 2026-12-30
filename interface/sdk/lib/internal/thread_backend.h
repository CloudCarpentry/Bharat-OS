#ifndef BHARAT_SDK_INTERNAL_THREAD_BACKEND_H
#define BHARAT_SDK_INTERNAL_THREAD_BACKEND_H

#include <stddef.h>
#include <stdint.h>

/* What thread.c needs of the system. The native backend is compiled with the kernel's headers,
 * which have other error numbers, so these return one of the following. */
enum {
    BH_THREAD_BACKEND_OK = 0,
    BH_THREAD_BACKEND_FAILED,
    BH_THREAD_BACKEND_TIMEOUT,
    BH_THREAD_BACKEND_NO_MEMORY,
    BH_THREAD_BACKEND_DENIED,
    BH_THREAD_BACKEND_NOT_AVAILABLE,
    BH_THREAD_BACKEND_CIRCLE,    /* only for locks: the holder waits for the caller, or is it */
    BH_THREAD_BACKEND_ABANDONED, /* only for locks: the holder has ended */
    BH_THREAD_BACKEND_AGAIN,     /* only for locks: look at the word again */
};

#define BH_THREAD_BACKEND_THREADS 32u
#define BH_THREAD_BACKEND_FOREVER UINT64_MAX

/* place: below BH_THREAD_BACKEND_THREADS, and of no other thread until the join.
 * stack_size: 0 if the program does not care */
int bh_thread_backend_start(uint32_t place, void (*function)(void *), void *argument,
                            size_t stack_size);
/* After the thread has said that it is about to end. Its memory is free again. */
int bh_thread_backend_join(uint32_t place);
_Noreturn void bh_thread_backend_exit(void);

/* Returns BH_THREAD_BACKEND_OK if the word is not `expected`, or was woken, or for no reason */
int bh_thread_backend_wait(const uint32_t *word, uint32_t expected, uint64_t timeout_ns);
int bh_thread_backend_wake(const uint32_t *word, uint32_t threads);
uint64_t bh_thread_backend_now_ns(void);

/* A lock with the number of the thread that has it, and the first bit if others may wait. The
 * number is 0 if the system has no such locks. */
#define BH_THREAD_BACKEND_WAITERS 0x80000000u
#define BH_THREAD_BACKEND_HOLDER 0x3fffffffu
uint32_t bh_thread_backend_number(void);
/* BH_THREAD_BACKEND_OK: the caller has the lock now */
int bh_thread_backend_lock(uint32_t *word, uint32_t expected, uint64_t timeout_ns);
/* For a lock that the caller has and others may wait for */
int bh_thread_backend_unlock(uint32_t *word);

#endif
