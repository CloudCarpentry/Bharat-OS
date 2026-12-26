#ifndef BHARAT_PROCESS_USER_THREAD_H
#define BHARAT_PROCESS_USER_THREAD_H

#include <stdint.h>

#include "kernel/status.h"
#include "sched/sched.h"

/* The operations of a program on its own threads, see service_launch.h */
kstatus_t user_thread_start(bh_process_t *process, uintptr_t request, uintptr_t result);
kstatus_t user_thread_exists(const bh_process_t *process, uint64_t thread_id);
kstatus_t user_thread_wait_for_end(const bh_process_t *process, uint64_t thread_id);
kstatus_t user_thread_wait_word(uintptr_t request);

/* Waits until another thread of the program wakes this word with one of the bits, or for so
 * many ticks. K_ERR_AGAIN if the word does not have the expected value. */
kstatus_t user_word_wait(uintptr_t address, uint32_t expected, uint32_t bits, uint64_t ticks);

#endif
