#ifndef BHARAT_PROCESS_USER_THREAD_H
#define BHARAT_PROCESS_USER_THREAD_H

#include <stdint.h>

#include "kernel/status.h"
#include "sched/sched.h"

/* A thread that enters the program at entry, but not before user_thread_release(). It inherits
 * CPUs and priority from the calling thread. NULL if the program may have no more threads. */
bh_thread_t *user_thread_create(bh_process_t *process, const arch_user_entry_t *entry);
/* cpus and priority: 0 keeps what the thread inherited. On a failure it is destroyed. */
kstatus_t user_thread_release(bh_thread_t *thread, uint32_t cpus, uint32_t priority);

/* Ends the program of the calling thread with all its threads. Call it on its home CPU. */
void user_process_exit(bh_process_t *process, int32_t status) __attribute__((noreturn));

/* The operations of a program on its own threads, see service_launch.h */
kstatus_t user_thread_start(bh_process_t *process, uintptr_t request, uintptr_t result);
kstatus_t user_thread_exists(const bh_process_t *process, uint64_t thread_id);
kstatus_t user_thread_wait_for_end(const bh_process_t *process, uint64_t thread_id);
kstatus_t user_thread_wait_word(uintptr_t request);
kstatus_t user_thread_lock_word(const bh_process_t *process, uintptr_t request);
kstatus_t user_thread_unlock_word(const bh_process_t *process, uintptr_t address);

/* Waits until another thread of the program wakes this word with one of the bits, or until
 * a time of sched_sleep_until(). K_ERR_AGAIN if the word does not have the expected value. */
kstatus_t user_word_wait(uintptr_t address, uint32_t expected, uint32_t bits, uint64_t until);

/* The same for a lock that this thread holds, see thread_lock_wait_finish(). The word has to say
 * already that somebody waits. */
kstatus_t user_lock_wait(uintptr_t address, uint32_t expected, uint64_t holder, uint64_t ticks);

#endif
