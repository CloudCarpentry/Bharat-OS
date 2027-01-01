/* SPDX-License-Identifier: MIT */
#include "linux_stop.h"

#include "linux_family.h"
#include "linux_group.h"
#include "linux_signal.h"
#include "linux_thread.h"
#include "process/user_thread.h"

/* Threads that still run get to linux_stop_here(), whatever they do now. A thread that was made
 * meanwhile is told here too. */
static void stop_others(bh_process_t *process, linux_stop_t *stop) {
    bool all = true;
    uint32_t cursor = 0U;
    bh_thread_t *thread;
    while ((thread = process_next_thread(process->process_id, &cursor)) != NULL) {
        if (thread->personality_data[LINUX_THREAD_STATE] != LINUX_THREAD_RUNS) continue;
        all = false;
        thread_notify(thread);
    }
    if (!all || stop->is_complete) return;
    stop->is_complete = true;
    stop->change = LINUX_WAS_STOPPED;
    linux_family_changed(process, LINUX_CLD_STOPPED, stop->number);
}

bool linux_stop_here(bh_thread_t *thread, linux_stop_t *stop) {
    bh_process_t *process = thread->process;
    if (sched_begin_kernel_work() != K_OK) {
        (void)thread_raise_fault(thread, THREAD_FAULT_SEGV);
        return false;
    }
    /* SIGCONT may have come meanwhile. Only SIGSTOP stops a program that nobody would continue. */
    const int32_t wanted = __atomic_exchange_n(&stop->wanted, 0, __ATOMIC_ACQ_REL);
    if (wanted != 0 && stop->number == 0 &&
        (wanted == LINUX_SIGSTOP || !linux_group_is_orphaned(process))) {
        stop->is_complete = false;
        stop->change = LINUX_NOT_CHANGED;
        __atomic_store_n(&stop->number, wanted, __ATOMIC_RELEASE);
    }
    if (stop->number == 0) return true;

    thread->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_STOPPED;
    stop_others(process, stop);
    while (stop->number != 0) {
        /* Signals wait until the program goes on, and would end each sleep here */
        __atomic_store_n(&thread->notice, false, __ATOMIC_SEQ_CST);
        wait_entry_t entry;
        wait_set_t set;
        wait_set_begin(&set, &entry, 1U);
        (void)wait_set_add(&set, &stop->resumed);
        (void)wait_set_finish(&set, WAIT_NO_END);
    }
    thread->personality_data[LINUX_THREAD_STATE] = LINUX_THREAD_RUNS;
    return true;
}

void linux_stop_end(bh_process_t *process, linux_stop_t *stop) {
    int32_t status;
    __atomic_store_n(&stop->wanted, 0, __ATOMIC_RELEASE);
    if (stop->number == 0) return;
    __atomic_store_n(&stop->number, 0, __ATOMIC_RELEASE);
    (void)wait_source_notify(&stop->resumed);
    if (!stop->is_complete || process_ended_by(process, &status) != PROCESS_RUNS) return;
    stop->change = LINUX_WAS_CONTINUED;
    linux_family_changed(process, LINUX_CLD_CONTINUED, LINUX_SIGCONT);
}

void linux_stop_without(bh_process_t *process, linux_stop_t *stop) {
    uint32_t cursor = 0U;
    const bh_thread_t *thread;
    if (stop->number == 0) return;
    /* The last thread ends the program, and the parent hears of that */
    while ((thread = process_next_thread(process->process_id, &cursor)) != NULL)
        if (thread->personality_data[LINUX_THREAD_STATE] != LINUX_THREAD_LEAVES) {
            stop_others(process, stop);
            return;
        }
}
