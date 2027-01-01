/* SPDX-License-Identifier: MIT */
#include "linux_group.h"

#include "linux_compat.h"
#include "linux_errno.h"
#include "linux_family.h"

static linux_process_state_t *state_of(const bh_process_t *process) {
    return process->personality_data;
}

long linux_group_number(const bh_process_t *process) {
    const linux_process_state_t *state = state_of(process);
    return state ? state->group : 0;
}

bool linux_group_is_watched_by(const bh_process_t *parent, const bh_process_t *child) {
    const linux_process_state_t *above = state_of(parent), *below = state_of(child);
    return above && below && below->parent_id == parent->process_id &&
           above->session == below->session && above->group != below->group;
}

static bool has_ended(const bh_process_t *process) {
    int32_t status;
    return process_ended_by(process, &status) != PROCESS_RUNS;
}

/* The next program of this group, from *cursor on */
static bh_process_t *next_in_group(const bh_process_t *relative, long group, uint32_t *cursor) {
    bh_process_t *process;
    do {
        process = linux_family_next(relative, cursor);
    } while (process && state_of(process)->group != group);
    return process;
}

bool linux_group_is_orphaned(const bh_process_t *member) {
    const long group = state_of(member)->group;
    uint32_t cursor = 0U;
    const bh_process_t *process;
    while ((process = next_in_group(member, group, &cursor)) != NULL) {
        uint32_t next = 0U;
        const bh_process_t *parent;
        if (has_ended(process)) continue;
        while ((parent = linux_family_next(member, &next)) != NULL)
            if (linux_group_is_watched_by(parent, process)) return false;
    }
    return true;
}

void linux_group_release(bh_process_t *member) {
    static const int32_t signals[] = {LINUX_SIGHUP, LINUX_SIGCONT};
    const long group = state_of(member)->group;
    bool stopped = false;
    uint32_t cursor = 0U;
    bh_process_t *process;
    if (!linux_group_is_orphaned(member)) return;
    while ((process = next_in_group(member, group, &cursor)) != NULL)
        stopped = stopped || (!has_ended(process) && state_of(process)->signals.stop.number != 0);
    if (!stopped) return;
    for (uint32_t i = 0U; i < sizeof(signals) / sizeof(signals[0]); ++i) {
        const linux_signal_info_t info = {.number = signals[i], .code = LINUX_SI_KERNEL};
        cursor = 0U;
        while ((process = next_in_group(member, group, &cursor)) != NULL)
            if (!has_ended(process)) (void)linux_signal_send(process, NULL, &info);
    }
}

/* System calls */

static bh_operation_result_t result_of(long value) { return bh_op_result_value(value); }

/* The one with this number, or the caller for 0. NULL if there is none. */
static bh_process_t *find(const bh_syscall_ctx_t *ctx, long number) {
    return number == 0 ? ctx->process : linux_family_find(ctx->process, number);
}

/* If a program of this session is in the group */
static bool group_exists(const bh_process_t *relative, long group, long session) {
    uint32_t cursor = 0U;
    const bh_process_t *process = next_in_group(relative, group, &cursor);
    return process && state_of(process)->session == session;
}

bh_operation_result_t linux_sys_setpgid(bh_syscall_ctx_t *ctx) {
    long group = (long)(int32_t)ctx->regs.arg[1];
    const linux_process_state_t *own = linux_get_or_create_process_state(ctx->process);
    if (!own) return result_of(-LINUX_ENOMEM);
    if (group < 0) return result_of(-LINUX_EINVAL);
    bh_process_t *process = find(ctx, (long)(int32_t)ctx->regs.arg[0]);
    if (!process) return result_of(-LINUX_ESRCH);
    linux_process_state_t *state = state_of(process);
    if (process != ctx->process) {
        if (state->parent_id != ctx->process->process_id) return result_of(-LINUX_ESRCH);
        if (state->session != own->session) return result_of(-LINUX_EPERM);
        if (state->has_replaced) return result_of(-LINUX_EACCES);
    }
    const long number = linux_program_number(process);
    if (state->session == number) return result_of(-LINUX_EPERM);
    if (group == 0) group = number;
    if (group != number && !group_exists(process, group, own->session))
        return result_of(-LINUX_EPERM);
    state->group = (int32_t)group;
    return result_of(0);
}

static bh_operation_result_t number_of(bh_syscall_ctx_t *ctx, long program, bool session) {
    if (!linux_get_or_create_process_state(ctx->process)) return result_of(-LINUX_ENOMEM);
    const bh_process_t *process = find(ctx, program);
    if (!process) return result_of(-LINUX_ESRCH);
    return result_of(session ? state_of(process)->session : state_of(process)->group);
}

bh_operation_result_t linux_sys_getpgid(bh_syscall_ctx_t *ctx) {
    return number_of(ctx, (long)(int32_t)ctx->regs.arg[0], false);
}

bh_operation_result_t linux_sys_getpgrp(bh_syscall_ctx_t *ctx) { return number_of(ctx, 0, false); }

bh_operation_result_t linux_sys_getsid(bh_syscall_ctx_t *ctx) {
    return number_of(ctx, (long)(int32_t)ctx->regs.arg[0], true);
}

bh_operation_result_t linux_sys_setsid(bh_syscall_ctx_t *ctx) {
    linux_process_state_t *state = linux_get_or_create_process_state(ctx->process);
    if (!state) return result_of(-LINUX_ENOMEM);
    const long number = linux_program_number(ctx->process);
    uint32_t cursor = 0U;
    /* Its number must not be the one of a group that exists */
    if (next_in_group(ctx->process, number, &cursor)) return result_of(-LINUX_EPERM);
    state->session = state->group = (int32_t)number;
    return result_of(number);
}
