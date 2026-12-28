/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_LINUX_STOP_H
#define BHARAT_LINUX_STOP_H

#include <stdbool.h>
#include <stdint.h>

#include "sched/sched.h"
#include "sched/wait_source.h"

/*
 * Programs that a signal stops, and SIGCONT lets go on. Each thread stops itself before it goes
 * back to its program: it goes to the home CPU and sleeps there. So it holds nothing in the
 * kernel, and SIGKILL ends it like any other thread that waits. The parent hears of it when all
 * have stopped.
 *
 * All of this changes on the home CPU only, so it needs no lock. The other CPUs look at wanted
 * and number.
 */
struct linux_signals;

typedef enum {
    LINUX_NOT_CHANGED = 0,
    LINUX_WAS_STOPPED,
    LINUX_WAS_CONTINUED,
} linux_change_t;

typedef struct linux_stop {
    int32_t wanted; /* a thread took this signal, and is on its way home. Under the signals' lock. */
    int32_t number; /* the signal that stopped the program, or 0 if it may run */
    bool is_complete; /* all threads stopped, and the parent knows */
    linux_change_t change; /* that no wait4() has reported yet */
    wait_source_t resumed;
} linux_stop_t;

static inline bool linux_stop_is_due(const linux_stop_t *stop) {
    return __atomic_load_n(&stop->number, __ATOMIC_ACQUIRE) != 0 ||
           __atomic_load_n(&stop->wanted, __ATOMIC_ACQUIRE) != 0;
}

/* Called by a thread before it goes back to its program. Returns when the program may go on.
 * False if the home CPU does not answer: then the program ends. */
bool linux_stop_here(bh_thread_t *thread, linux_stop_t *stop);
/* SIGCONT, on the home CPU */
void linux_stop_end(bh_process_t *process, linux_stop_t *stop);
/* A thread leaves its program, on the home CPU. The others may all have stopped. */
void linux_stop_without(bh_process_t *process, linux_stop_t *stop);

#endif /* BHARAT_LINUX_STOP_H */
