#include "process/process_replace.h"

#include "hal/hal.h"
#include "mm/aspace.h"
#include "mm/mm_aspace_switch.h"
#include "mm/mem_account.h"
#include "process/user_thread.h"

/* A CPU that idles in an address space leaves it at its next tick */
#define OLD_SPACE_TICKS 100U

static bool must_end(const bh_thread_t *self) {
    return __atomic_load_n(&self->process->ending, __ATOMIC_ACQUIRE) ||
           __atomic_load_n(&self->terminate_pending, __ATOMIC_ACQUIRE);
}

#if !defined(BHARAT_PROFILE_MPU_ONLY)
/* If this program replaced another one a moment ago, that memory may still wait for a CPU. */
static kstatus_t wait_for_old_space(bh_process_t *process) {
    for (uint32_t i = 0; process_free_old_space(process) != K_OK; ++i) {
        if (i == OLD_SPACE_TICKS) return K_ERR_BUSY;
        sched_sleep(1U);
    }
    return K_OK;
}

static kstatus_t new_space(const bh_process_t *process, address_space_t **out) {
    address_space_t *aspace = mm_create_address_space();
    if (!aspace) return K_ERR_NO_MEMORY;
    const kstatus_t status = aspace_set_account(aspace, process->account);
    if (status != K_OK) {
        (void)aspace_destroy(aspace);
        return status;
    }
    *out = aspace;
    return K_OK;
}

static kstatus_t new_thread(bh_process_t *process, process_replacement_t *next) {
    arch_user_entry_t entry = {0};
    const kstatus_t status = arch_user_entry_prepare(&entry, next->aspace, next->loaded.entry_point,
                                                     next->loaded.user_stack_top, 0U);
    if (status != K_OK) return status;
    /* As the personality wants it, not as for a call of a C function */
    entry.user_sp = next->loaded.user_stack_top;
    const bh_thread_t *thread = user_thread_create(process, &entry);
    if (!thread) return K_ERR_NO_RESOURCES;
    next->thread_id = thread->thread_id;
    return K_OK;
}

/* Others may start more threads until the last of them has ended. */
static kstatus_t end_other_threads(bh_process_t *process, const bh_thread_t *self,
                                   uint64_t next_id) {
    for (;;) {
        if (must_end(self)) return K_ERR_INTERRUPTED;
        uint64_t waits_for = 0U;
        uint32_t cursor = 0U;
        bh_thread_t *thread;
        while ((thread = process_next_thread(process->process_id, &cursor)) != NULL) {
            if (thread == self || thread->thread_id == next_id) continue;
            waits_for = thread->thread_id;
            (void)process_end_thread(thread); /* tried again below */
        }
        if (waits_for == 0U) return K_OK;
        thread_wait_begin(THREAD_WAIT_END, waits_for, UINT32_MAX);
        if (user_thread_exists(process, waits_for) == K_OK) (void)thread_wait_finish(1U);
        else (void)thread_wait_cancel();
    }
}

kstatus_t process_replace_prepare(const bh_user_image_t *image, process_replacement_t *out) {
    bh_thread_t *self = sched_current_thread();
    bh_process_t *process = self->process;
    *out = (process_replacement_t){0};
    /* From here on something would be lost if the thread ended in a wait */
    sched_finish_kernel_work_first();
    if (must_end(self)) return K_ERR_INTERRUPTED;
    kstatus_t status = wait_for_old_space(process);
    if (status == K_OK) status = new_space(process, &out->aspace);
    if (status == K_OK) {
        bh_user_image_t replaces = *image;
        replaces.flags = BH_USER_IMAGE_REPLACES;
        const uint32_t begun = sched_begin_long_work();
        status = bh_user_image_load(process, out->aspace, &replaces, &out->loaded);
        sched_end_long_work(begun);
    }
    if (status == K_OK) status = new_thread(process, out);
    if (status == K_OK) status = end_other_threads(process, self, out->thread_id);
    if (status != K_OK) process_replace_cancel(out);
    return status;
}
#else
/* Two programs cannot use one address, and the image would need another block of memory */
kstatus_t process_replace_prepare(const bh_user_image_t *image, process_replacement_t *out) {
    (void)image;
    *out = (process_replacement_t){0};
    return K_ERR_UNSUPPORTED;
}
#endif

bh_thread_t *process_replace_thread(const process_replacement_t *next) {
    return sched_find_thread_by_id(next->thread_id);
}

void process_replace_cancel(process_replacement_t *next) {
    /* It is gone already if the whole program was ended */
    bh_thread_t *thread = next->thread_id != 0U ? process_replace_thread(next) : NULL;
    if (thread) (void)thread_destroy(thread);
    if (next->aspace) {
        const uint32_t begun = sched_begin_long_work();
        (void)aspace_destroy(next->aspace); /* no CPU has used it */
        sched_end_long_work(begun);
    }
    *next = (process_replacement_t){0};
}

void process_replace_finish(process_replacement_t *next) {
    bh_thread_t *self = sched_current_thread();
    bh_process_t *process = self->process;
    bh_thread_t *thread = process_replace_thread(next);

    /* Nobody else runs in the program, and this thread needs none of its memory any more */
    hal_irq_state_t irq_state = hal_irq_save_disable();
    process->old_space = process->addr_space;
    process->addr_space = next->aspace;
    mm_switch_active_aspace(hal_cpu_get_id(), process->old_space, process->addr_space);
    hal_irq_restore(irq_state);
    process->brk_start = next->loaded.brk_start;
    process->brk_current = next->loaded.brk_start;
    process->entry_point = next->loaded.entry_point;
    process->main_thread = thread;
    process->first_thread_id = thread->thread_id;
    process->first_thread_status = 0;
    process->service_id = 0U; /* another program is not that service */

    /* The new program does not wait until the old memory is freed */
    if (user_thread_release(thread, 0U, 0U) != K_OK) {
        process_record_end(process, PROCESS_FAULTED, (int32_t)THREAD_FAULT_SEGV);
        (void)process_end_threads(process);
    }
    /* What cannot be freed yet is freed later, see sched_finish_ended_processes() */
    for (uint32_t i = 0; i < OLD_SPACE_TICKS && !must_end(self) &&
                         process_free_old_space(process) != K_OK; ++i) sched_sleep(1U);
    sched_leave_kernel_work_and_end();
}
