/* SPDX-License-Identifier: MIT */
#include "linux_family.h"

#include "linux_copy.h"
#include "linux_errno.h"
#include "linux_exec.h"
#include "linux_group.h"
#include "linux_schedule.h"
#include "linux_thread.h"
#include "process/process_copy.h"
#include "process/user_thread.h"
#include "syscall/usercopy.h"

#define WAIT_NO_HANG 1U
#define WAIT_UNTRACED 2U /* also report children that were stopped */
#define WAIT_CONTINUED 8U /* and those that went on */
#define WAIT_ALL 0x40000000U /* whatever signal a child sends at its end */
#define WAIT_OPTIONS (WAIT_NO_HANG | WAIT_UNTRACED | WAIT_CONTINUED | WAIT_ALL)

long linux_program_number(const bh_process_t *process) {
    return (long)(process->process_id & 0x7FFFFFFFU);
}

static linux_process_state_t *state_of(const bh_process_t *process) {
    return process->personality.kind == BH_PERSONALITY_LINUX ? process->personality_data : NULL;
}

static bool is_child(const bh_process_t *child, const bh_process_t *parent) {
    const linux_process_state_t *state = state_of(child);
    return state && state->parent_id == parent->process_id;
}

/* The number that wait4() gets: one child, -1 for all, 0 for those in the own group, or a
 * group */
static bool is_wanted(const bh_process_t *child, const bh_process_t *parent, long number) {
    if (!is_child(child, parent)) return false;
    if (number > 0) return linux_program_number(child) == number;
    return number == -1 ||
           linux_group_number(child) == (number == 0 ? linux_group_number(parent) : -number);
}

/* As WIFEXITED() and WIFSIGNALED() read it */
static bool wait_status(const bh_process_t *child, int32_t *out) {
    int32_t status = 0;
    switch (process_ended_by(child, &status)) {
    case PROCESS_RUNS: return false;
    /* See linux_status_of_signal() */
    case PROCESS_EXITED: *out = status < 0 ? -status : (status & 0xFF) << 8; return true;
    case PROCESS_FAULTED: {
        const int32_t fault = state_of(child)->signals.fault;
        *out = fault != 0 ? fault : LINUX_SIGSEGV;
        return true;
    }
    default: *out = LINUX_SIGKILL; return true;
    }
}

/* As WIFSTOPPED() and WIFCONTINUED() read it. False if there is nothing new to tell. */
static bool change_status(const bh_process_t *child, uint32_t options, int32_t *out) {
    const linux_stop_t *stop = &state_of(child)->signals.stop;
    if (stop->change == LINUX_WAS_STOPPED && (options & WAIT_UNTRACED) != 0U) {
        *out = stop->number << 8 | 0x7F;
        return true;
    }
    *out = 0xFFFF;
    return stop->change == LINUX_WAS_CONTINUED && (options & WAIT_CONTINUED) != 0U;
}

/* The number of a child that ended, or changed if that is asked for. 0 if there is none yet, or
 * -LINUX_ECHILD. */
static long find_changed(const bh_process_t *parent, long number, uint32_t options,
                         bh_process_t **out, int32_t *status, bool *ended) {
    long found = -LINUX_ECHILD;
    uint32_t cursor = 0U;
    bh_process_t *child;
    while ((child = process_next(&cursor)) != NULL) {
        if (!is_wanted(child, parent, number)) continue;
        *ended = wait_status(child, status);
        if (*ended || change_status(child, options, status)) {
            *out = child;
            return linux_program_number(child);
        }
        found = 0;
    }
    return found;
}

void linux_family_usage(const bh_process_t *process, sched_usage_t *out) {
    const linux_process_state_t *state = state_of(process);
    process_usage(process, out);
    if (state) sched_usage_add(out, &state->children_usage);
}

static long wait_for_child(bh_syscall_ctx_t *ctx, long number, uintptr_t status_address,
                           uint32_t options) {
    linux_process_state_t *state = linux_get_or_create_process_state(ctx->process);
    if (!state) return -LINUX_ENOMEM;
    bool interrupted = false;
    for (;;) {
        bh_process_t *child = NULL;
        int32_t status = 0;
        bool ended = false;
        wait_entry_t entry;
        wait_set_t set;
        wait_set_begin(&set, &entry, 1U);
        (void)wait_set_add(&set, &state->children);
        const long found = find_changed(ctx->process, number, options, &child, &status, &ended);
        if (found == 0 && (options & WAIT_NO_HANG) == 0U && !interrupted) {
            /* The end of a child sends a signal too, so look once more */
            interrupted = wait_set_finish(&set, WAIT_NO_END) == K_ERR_INTERRUPTED &&
                          linux_signal_waits();
            continue;
        }
        wait_set_cancel(&set);
        if (found == 0 && interrupted) return linux_interrupted(ctx, LINUX_REPEAT_BY_ACTION);
        if (found <= 0) return found;
        if (status_address != 0U &&
            bh_copy_to_user((void *)status_address, &status, sizeof(status)) != BH_OK)
            return -LINUX_EFAULT;
        if (!ended) {
            state_of(child)->signals.stop.change = LINUX_NOT_CHANGED;
            return found;
        }
        sched_usage_t usage;
        linux_family_usage(child, &usage);
        /* From now on nobody finds it. If a CPU does not answer, the kernel frees the rest
         * later. */
        const uint32_t begun = sched_begin_long_work();
        const kstatus_t destroyed = process_destroy(child);
        sched_end_long_work(begun);
        if (destroyed != K_OK) continue;
        sched_usage_add(&state->children_usage, &usage);
        /* Another thread may wait for the same child, which is gone now */
        (void)wait_source_notify(&state->children);
        return found;
    }
}

bh_operation_result_t linux_sys_wait4(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) return bh_op_result_value(-LINUX_EINVAL);
    const long number = (long)(int32_t)ctx->regs.arg[0];
    const uint32_t options = (uint32_t)ctx->regs.arg[2];
    if ((options & ~WAIT_OPTIONS) != 0U) return bh_op_result_value(-LINUX_EINVAL);
    /* What a child used is not told here */
    if (ctx->regs.arg[3] != 0U) return bh_op_result_value(-LINUX_ENOSYS);
    if (number == INT32_MIN) return bh_op_result_value(-LINUX_ESRCH); /* it has no opposite */
    return bh_op_result_value(wait_for_child(ctx, number, ctx->regs.arg[1], options));
}

bh_operation_result_t linux_sys_getppid(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) return bh_op_result_value(-LINUX_EINVAL);
    const linux_process_state_t *state = state_of(ctx->process);
    return bh_op_result_value(state ? (long)(state->parent_id & 0x7FFFFFFFU) : 0);
}

static long error_of_copy(kstatus_t status) {
    switch (status) {
    case K_ERR_UNSUPPORTED: return -LINUX_ENOSYS;
    case K_ERR_NO_MEMORY: return -LINUX_ENOMEM;
    case K_ERR_DENIED: return -LINUX_EPERM;
    case K_ERR_INVALID_ARG: return -LINUX_EINVAL;
    default: return -LINUX_EAGAIN; /* a limit */
    }
}

long linux_fork(bh_syscall_ctx_t *ctx, uintptr_t flags, uintptr_t stack, uintptr_t parent_tid,
                uintptr_t child_tid, const uintptr_t *thread_pointer) {
    if (!ctx->frame) return -LINUX_ENOSYS; /* no registers to copy */
    linux_process_state_t *state = linux_get_or_create_process_state(ctx->process);
    if (!state) return -LINUX_ENOMEM;
    bh_process_t *child = NULL;
    const kstatus_t status = process_copy_current(
        ctx->frame, stack != 0U ? stack : ctx->frame->sp, thread_pointer,
        linux_copy_way(state), &child);
    if (status != K_OK) return error_of_copy(status);

    linux_process_state_t *copy = linux_copy_process_state(state);
    if (!copy) {
        process_copy_discard(child);
        return -LINUX_ENOMEM;
    }
    copy->parent_id = ctx->process->process_id;
    copy->first_id = state->first_id;
    /* This may wait for another CPU. Nobody finds the child before it has its data. */
    const kstatus_t offered = linux_copy_offers(ctx->process, copy, child);
    child->personality_data = copy;
    child->exit_source = &state->children;

    if (offered != K_OK || __atomic_load_n(&ctx->process->ending, __ATOMIC_ACQUIRE)) {
        process_copy_discard(child);
        return -LINUX_EAGAIN;
    }

    const long number = linux_program_number(child);
    const int32_t value = (int32_t)number;
    bh_thread_t *thread = child->main_thread;
    linux_signals_new_thread(thread);
    linux_schedule_new_thread(thread);
    thread->personality_data[LINUX_THREAD_STACK] = ctx->thread->personality_data[LINUX_THREAD_STACK];
    thread->personality_data[LINUX_THREAD_STACK_SIZE] =
        ctx->thread->personality_data[LINUX_THREAD_STACK_SIZE];
    if ((flags & LINUX_CLONE_CHILD_CLEARTID) != 0U)
        thread->personality_data[LINUX_THREAD_CLEAR_TID] = child_tid;
    if (((flags & LINUX_CLONE_CHILD_SETTID) != 0U &&
         process_copy_write(child, child_tid, &value, sizeof(value)) != K_OK) ||
        ((flags & LINUX_CLONE_PARENT_SETTID) != 0U &&
         bh_copy_to_user((void *)parent_tid, &value, sizeof(value)) != BH_OK)) {
        process_copy_discard(child);
        return -LINUX_EFAULT;
    }
    if (user_thread_release(thread, 0U, 0U) != K_OK) {
        child->main_thread = NULL; /* destroyed already */
        process_copy_discard(child);
        return -LINUX_EAGAIN;
    }
    /* A thread that waits for any child waits for this one too. It looks again. */
    (void)wait_source_notify(&state->children);
    return number;
}

/* From now on it has no parent that waits. Linux shows 0 for a parent that is outside. */
static void leave_alone(bh_process_t *child) {
    state_of(child)->parent_id = 0U;
    child->exit_source = NULL;
    child->unattended = true;
}

bh_process_t *linux_family_next(const bh_process_t *member, uint32_t *cursor) {
    const linux_process_state_t *own = state_of(member);
    bh_process_t *process;
    while ((process = process_next(cursor)) != NULL) {
        const linux_process_state_t *state = state_of(process);
        if (own && state && state->first_id == own->first_id) return process;
    }
    return NULL;
}

bh_process_t *linux_family_find(const bh_process_t *member, long number) {
    uint32_t cursor = 0U;
    bh_process_t *process;
    do {
        process = linux_family_next(member, &cursor);
    } while (process && linux_program_number(process) != number);
    return process;
}

static bh_process_t *parent_of(const bh_process_t *child) {
    uint32_t cursor = 0U;
    bh_process_t *parent;
    while ((parent = process_next(&cursor)) != NULL && !is_child(child, parent)) {}
    return parent;
}

void linux_family_changed(const bh_process_t *child, int code, int32_t status) {
    bh_process_t *parent = parent_of(child);
    if (!parent) return;
    const linux_signal_info_t info = {.number = LINUX_SIGCHLD, .code = code,
                                      .sender = (int32_t)linux_program_number(child),
                                      .status = status};
    linux_signal_child_changed(parent, &info);
    (void)wait_source_notify(&state_of(parent)->children);
}

static void tell_parent(bh_process_t *child, bh_process_t *parent) {
    int32_t status = 0;
    if (!parent || !wait_status(child, &status)) return;
    const int32_t signal = status & 0x7F;
    const linux_signal_info_t info = {
        .number = LINUX_SIGCHLD,
        .code = signal != 0 ? LINUX_CLD_KILLED : LINUX_CLD_EXITED,
        .sender = (int32_t)linux_program_number(child),
        .status = signal != 0 ? signal : status >> 8,
    };
    if (linux_signal_child_ended(parent, &info)) return;
    /* The parent ignores its children. It may still wait until there is none. */
    leave_alone(child);
    (void)wait_source_notify(&state_of(parent)->children);
}

void linux_family_threads_ended(bh_process_t *process) {
    uint32_t cursor = 0U;
    bh_process_t *child;
    bh_process_t *parent = parent_of(process);
    const bool watched = parent && linux_group_is_watched_by(parent, process);
    while ((child = process_next(&cursor)) != NULL) {
        if (!is_child(child, process)) continue;
        const bool watches = linux_group_is_watched_by(process, child);
        leave_alone(child);
        if (watches) linux_group_release(child);
    }
    if (watched) linux_group_release(process);
    tell_parent(process, parent);
}

void linux_family_end(const bh_process_t *process) {
    const linux_process_state_t *own = process->personality_data;
    if (own->first_id != process->process_id) return;
    uint32_t cursor = 0U;
    bh_process_t *other;
    while ((other = process_next(&cursor)) != NULL) {
        const linux_process_state_t *state = state_of(other);
        if (other == process || !state || state->first_id != process->process_id) continue;
        leave_alone(other);
        process_record_end(other, PROCESS_TERMINATED, 0);
        (void)process_end_threads(other);
    }
}
