#include "process/user_thread.h"

#include <bharat/uapi/bootstrap/service_launch.h>

#include "arch/user_entry.h"
#include "hal/hal.h"
#include "syscall/usercopy.h"
#include "trap/syscall_status.h"

/*
 * More threads of a program that runs. All of them have the same home CPU, which owns the
 * address space and the CSpace. What they ask of the kernel is therefore done there, one
 * request at a time, wherever they compute.
 */

/* The first thing that the thread does, still in the kernel. It may move to another CPU
 * here, because it holds nothing yet. */
static void user_thread_enter(void *entry) {
    sched_end_kernel_work();
    sched_note_thread_start();
    arch_enter_user(entry);
}

static kstatus_t request_check(const bh_process_t *process, const bh_thread_request_t *req) {
    if (req->version != BH_THREAD_ABI_VERSION || req->struct_size != sizeof(*req) ||
        req->entry > UINTPTR_MAX || req->argument > UINTPTR_MAX ||
        req->stack_top > UINTPTR_MAX || req->stack_top < BH_THREAD_STACK_ALIGNMENT ||
        req->stack_top % BH_THREAD_STACK_ALIGNMENT != 0U ||
        req->priority > SCHED_MAX_PRIORITY) return K_ERR_INVALID_ARG;
    if (process->cpu_limit != 0U && (req->cpus & ~process->cpu_limit) != 0U)
        return K_ERR_CAP_DENIED;
    if (req->priority > process->priority_limit) return K_ERR_CAP_DENIED;

    /* The hardware checks every access. This finds mistakes while the caller can be told. */
    bh_status_t usable = bh_user_range_validate((const void *)(uintptr_t)req->entry, 1U,
                                                BH_USER_ACCESS_EXEC);
    if (usable == BH_OK)
        usable = bh_user_range_validate(
            (const void *)(uintptr_t)(req->stack_top - BH_THREAD_STACK_ALIGNMENT),
            BH_THREAD_STACK_ALIGNMENT, BH_USER_ACCESS_WRITE);
    return bh_status_to_kstatus(usable);
}

__attribute__((weak)) kstatus_t arch_user_entry_copy(arch_user_entry_t *out,
                                                     address_space_t *aspace,
                                                     const trap_frame_t *frame,
                                                     uintptr_t user_sp) {
    (void)out; (void)aspace; (void)frame; (void)user_sp;
    return K_ERR_UNSUPPORTED;
}

__attribute__((weak)) bool arch_user_entry_set_thread_pointer(arch_user_entry_t *entry,
                                                              const uintptr_t *value) {
    (void)entry; (void)value;
    return false;
}

bh_thread_t *user_thread_create(bh_process_t *process, const arch_user_entry_t *entry) {
    if (__atomic_load_n(&process->ending, __ATOMIC_ACQUIRE)) return NULL;
    bh_thread_t *thread = thread_create_detached_arg(process, user_thread_enter, entry);
    if (!thread) return NULL;
    const bh_thread_t *creator = sched_current_thread();
    thread->affinity_mask = creator->affinity_mask;
    /* A copy of a program has no budget of its own yet */
    const uint32_t priority =
        sched_budget_permits(process, thread->affinity_mask, creator->base_priority)
            ? creator->base_priority : SCHED_PRIORITY_WITHOUT_BUDGET;
    thread->priority = priority;
    thread->base_priority = priority;
    return thread;
}

kstatus_t user_thread_release(bh_thread_t *thread, uint32_t cpus, uint32_t priority) {
    kstatus_t status = K_OK;
    if (cpus != 0U || priority != 0U)
        status = sched_place_thread(thread, cpus != 0U ? cpus : thread->affinity_mask, priority);
    if (status == K_OK && sched_enqueue(thread, hal_cpu_get_id()) != 0) status = K_ERR_NO_RESOURCES;
    if (status == K_OK) sched_spread_new_thread(thread);
    else (void)thread_destroy(thread);
    return status;
}

kstatus_t user_thread_start(bh_process_t *process, uintptr_t request, uintptr_t result) {
    bh_thread_request_t req;
    bh_status_t copied = bh_copy_from_user(&req, (const void *)request, sizeof(req));
    if (copied != BH_OK) return bh_status_to_kstatus(copied);
    kstatus_t status = request_check(process, &req);
    if (status != K_OK) return status;
    if (__atomic_load_n(&process->ending, __ATOMIC_ACQUIRE)) return K_ERR_BAD_STATE;

    arch_user_entry_t entry = {0};
    status = arch_user_entry_prepare(&entry, process->addr_space, (uintptr_t)req.entry,
                                     (uintptr_t)req.stack_top, (uintptr_t)req.argument);
    if (status != K_OK) return status;
    bh_thread_t *thread = user_thread_create(process, &entry);
    if (!thread) return K_ERR_NO_RESOURCES;

    const bh_thread_result_t created = {.version = BH_THREAD_ABI_VERSION,
        .struct_size = sizeof(created), .thread_id = thread->thread_id};
    /* The caller knows the thread before it can run */
    status = bh_status_to_kstatus(bh_copy_to_user((void *)result, &created, sizeof(created)));
    if (status != K_OK) {
        (void)thread_destroy(thread);
        return status;
    }
    status = user_thread_release(thread, req.cpus, req.priority);
    if (status != K_OK) {
        /* That thread never ran, so its number must not stay with the caller */
        const bh_thread_result_t none = {.version = BH_THREAD_ABI_VERSION,
                                         .struct_size = sizeof(none)};
        (void)bh_copy_to_user((void *)result, &none, sizeof(none));
    }
    return status;
}

void user_process_exit(bh_process_t *process, int32_t status) {
    process_record_end(process, PROCESS_EXITED, status);
    /* If a CPU does not answer now, this one tries again until all threads are gone */
    (void)process_end_threads(process);
    (void)sched_mark_thread_terminated(sched_current_thread());
    for (;;) bh_thread_yield();
}

kstatus_t user_thread_exists(const bh_process_t *process, uint64_t thread_id) {
    const bh_thread_t *thread = sched_find_thread_by_id(thread_id);
    return thread && thread->process == process ? K_OK : K_ERR_NOT_FOUND;
}

kstatus_t user_thread_wait_for_end(const bh_process_t *process, uint64_t thread_id) {
    if (thread_id == sched_current_thread()->thread_id) return K_ERR_INVALID_ARG;
    if (user_thread_exists(process, thread_id) != K_OK) return K_OK;
    thread_wait_begin(THREAD_WAIT_END, thread_id, UINT32_MAX);
    return thread_wait_finish(THREAD_WAIT_FOREVER);
}

kstatus_t user_word_wait(uintptr_t address, uint32_t expected, uint32_t bits, uint64_t until) {
    /* Another thread changes the word first and then asks to wake us. It finds us, or we see
     * the new value here: both sides take the lock of the same bucket in between. */
    thread_wait_begin(THREAD_WAIT_WORD, address, bits);
    uint32_t value = 0U;
    bh_status_t copied = bh_copy_from_user(&value, (const void *)address, sizeof(value));
    if (copied == BH_OK && value == expected) return thread_wait_finish_until(until);
    const bool woken = thread_wait_cancel();
    if (copied != BH_OK) return bh_status_to_kstatus(copied);
    return woken ? K_OK : K_ERR_AGAIN;
}

kstatus_t user_thread_wait_word(uintptr_t request) {
    bh_wait_request_t req;
    bh_status_t copied = bh_copy_from_user(&req, (const void *)request, sizeof(req));
    if (copied != BH_OK) return bh_status_to_kstatus(copied);
    if (req.version != BH_WAIT_ABI_VERSION || req.struct_size != sizeof(req) ||
        req.address > UINTPTR_MAX || req.address % sizeof(uint32_t) != 0U)
        return K_ERR_INVALID_ARG;
    return user_word_wait((uintptr_t)req.address, req.expected, UINT32_MAX,
                          req.ticks == BH_WAIT_FOREVER ? THREAD_WAIT_FOREVER
                                                       : sched_time_after_ticks(req.ticks));
}

kstatus_t user_lock_wait(uintptr_t address, uint32_t expected, uint64_t holder, uint64_t ticks) {
    /* As in user_word_wait(): the holder finds us, or we see here that it changed the word */
    thread_lock_wait_begin(address, holder);
    uint32_t value = 0U;
    const bh_status_t copied = bh_copy_from_user(&value, (const void *)address, sizeof(value));
    if (copied == BH_OK && value == expected) return thread_lock_wait_finish(ticks);
    if (thread_lock_wait_cancel()) return thread_lock_wait_finish(ticks);
    return copied == BH_OK ? K_ERR_AGAIN : bh_status_to_kstatus(copied);
}

kstatus_t user_thread_lock_word(const bh_process_t *process, uintptr_t request) {
    bh_lock_request_t req;
    bh_status_t copied = bh_copy_from_user(&req, (const void *)request, sizeof(req));
    if (copied != BH_OK) return bh_status_to_kstatus(copied);
    if (req.version != BH_LOCK_ABI_VERSION || req.struct_size != sizeof(req) ||
        req.address > UINTPTR_MAX || req.address % sizeof(uint32_t) != 0U || req.reserved != 0U)
        return K_ERR_INVALID_ARG;
    if (req.address == 0U) {
        if (req.expected != 0U || req.ticks != 0U) return K_ERR_INVALID_ARG;
        req.number = sched_thread_number(sched_current_thread()->thread_id);
        return bh_status_to_kstatus(bh_copy_to_user((void *)request, &req, sizeof(req)));
    }
    if (req.number != 0U || (req.expected & BH_LOCK_WAITERS) == 0U) return K_ERR_INVALID_ARG;
    /* 0 is no thread. The wait then ends at once, but only if the word still says this. */
    const uint64_t holder = sched_find_thread_number(process, req.expected & BH_LOCK_HOLDER);
    return user_lock_wait((uintptr_t)req.address, req.expected, holder,
                          req.ticks == BH_WAIT_FOREVER ? THREAD_WAIT_FOREVER : req.ticks);
}

static kstatus_t write_lock(uintptr_t address, uint32_t value) {
    return bh_status_to_kstatus(bh_copy_to_user((void *)address, &value, sizeof(value)));
}

/* The word changes with a plain write, because no other thread changes it now: BH_LOCK_WAITERS is
 * set, so for a program it is neither free nor its own to free. If a thread sets the bit again,
 * and that gets lost, it still has to call the kernel and finds another value there. */
kstatus_t user_thread_unlock_word(const bh_process_t *process, uintptr_t address) {
    uint32_t value = 0U;
    if (address == 0U) return K_ERR_INVALID_ARG;
    bh_status_t copied = bh_copy_from_user(&value, (const void *)address, sizeof(value));
    if (copied != BH_OK) return bh_status_to_kstatus(copied);
    if ((value & BH_LOCK_HOLDER) != sched_thread_number(sched_current_thread()->thread_id))
        return K_ERR_BAD_STATE;

    kstatus_t status = K_OK;
    uint64_t next;
    do {
        next = thread_lock_choose(process, address);
        if (next == 0U) {
            status = write_lock(address, 0U);
            if (status == K_OK) thread_lock_release(process, address);
            break;
        }
        /* Others may have come to wait since. If not, the next unlock finds that out. */
        status = write_lock(address, sched_thread_number(next) | BH_LOCK_WAITERS);
        /* If the word cannot be written, nobody gets the lock, and the chosen one is told */
    } while (!thread_lock_give(process, address, next, status) && status == K_OK);
    thread_lock_released();
    return status;
}
