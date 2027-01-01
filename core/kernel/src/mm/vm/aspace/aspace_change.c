#include "bharat_config.h"
#include "mm/aspace.h"
#include "sched/sched.h"

#if !defined(BHARAT_PROFILE_MPU_ONLY)

/* One thread at a time changes the regions of an address space. All of them are on its home CPU,
 * and run one after the other, except where one of them pauses or sleeps. */

#define CHANGE_BEGAN 0x100U /* beside the bits of sched_begin_long_work() */
/* Among the locks of the program that know their holder. No program has a word at this address. */
#define CHANGE_LOCK 1U

void aspace_wait_for_change(address_space_t *aspace) {
    const bh_thread_t *self = sched_current_thread();
    while (aspace && self && aspace->changer && aspace->changer != self) {
        const bh_thread_t *changer = aspace->changer;
        kstatus_t status = K_ERR_BAD_STATE;
        if (self->process && self->process == changer->process) {
            aspace->change_awaited = true;
            thread_lock_wait_begin(CHANGE_LOCK, changer->thread_id);
            status = thread_lock_wait_finish(THREAD_WAIT_FOREVER);
        }
        /* The thread has a signal, and no such wait lasts then */
        if (status != K_ERR_AGAIN && aspace->changer == changer) sched_sleep(1U);
    }
}

uint32_t aspace_begin_change(address_space_t *aspace) {
    bh_thread_t *thread = sched_current_thread();
    if (!aspace || !thread || aspace->changer == thread) return 0U;
    /* First, so that nobody ends the thread while it waits or pauses */
    const uint32_t begun = sched_begin_long_work() | CHANGE_BEGAN;
    if (aspace->changer) aspace_wait_for_change(aspace);
    aspace->changer = thread;
    return begun;
}

void aspace_end_change(address_space_t *aspace, uint32_t begun) {
    if ((begun & CHANGE_BEGAN) == 0U) return;
    aspace->changer = NULL;
    if (aspace->change_awaited) {
        aspace->change_awaited = false;
        thread_lock_release(sched_current_thread()->process, CHANGE_LOCK);
        thread_lock_released(); /* now the one with the highest priority goes on */
    }
    sched_end_long_work(begun & ~CHANGE_BEGAN);
}

#endif
