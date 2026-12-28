/* SPDX-License-Identifier: MIT */
#include "linux_copy.h"

#include <bharat/uapi/bootstrap/service_launch.h>

#include "lib/base/string.h"
#include "linux_errno.h"
#include "mm.h"
#include "mm/aspace.h"

#define MADV_DONTFORK 10
#define MADV_DOFORK 11
#define MADV_WIPEONFORK 18
#define MADV_KEEPONFORK 19

static const char *const g_names[] = {
    [BH_COPY_AUTOMATIC] = "auto\n",
    [BH_COPY_SHARED] = "shared\n",
    [BH_COPY_AT_ONCE] = "at-once\n",
};
#define STRATEGIES (sizeof(g_names) / sizeof(g_names[0]))

kstatus_t linux_set_copy_strategy(struct bh_process *process, uint32_t strategy, uint32_t choices) {
    const bool shares = strategy == BH_COPY_SHARED || (choices & BH_COPY_MAY(BH_COPY_SHARED)) != 0U;
    if (!demand_can_copy(process->addr_space, shares ? DEMAND_COPY_ON_WRITE : DEMAND_COPY_NOW))
        return K_ERR_UNSUPPORTED;
    linux_process_state_t *state = linux_get_or_create_process_state(process);
    if (!state) return K_ERR_NO_MEMORY;
    state->copy_strategy = (uint8_t)strategy;
    state->copy_choices = (uint8_t)choices;
    return K_OK;
}

demand_copy_t linux_copy_way(const linux_process_state_t *state) {
    /* Automatic is shared too, in builds that can do it. The others copy at once. */
    return state->copy_strategy == BH_COPY_AT_ONCE ? DEMAND_COPY_NOW : DEMAND_COPY_ON_WRITE;
}

const char *linux_copy_name(const struct bh_process *process) {
    const linux_process_state_t *state = process->personality_data;
    return g_names[state ? state->copy_strategy : BH_COPY_AUTOMATIC];
}

long linux_copy_choose(struct bh_process *process, const char *text) {
    linux_process_state_t *state = process->personality_data;
    const size_t length = strlen(text);
    for (uint32_t strategy = 0U; strategy < STRATEGIES; ++strategy) {
        const size_t whole = strlen(g_names[strategy]);
        /* With or without the end of the line */
        if ((length != whole && length + 1U != whole) ||
            strncmp(text, g_names[strategy], length) != 0) continue;
        if (!state || (state->copy_choices & BH_COPY_MAY(strategy)) == 0U) return -LINUX_EPERM;
        state->copy_strategy = (uint8_t)strategy;
        return 0;
    }
    return -LINUX_EINVAL;
}

bh_operation_result_t linux_sys_madvise(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process || !ctx->process->addr_space) return bh_op_result_value(-LINUX_EINVAL);
    const uintptr_t address = ctx->regs.arg[0];
    const size_t length = ctx->regs.arg[1];
    uint32_t set = 0U;
    uint32_t clear = 0U;
    switch ((int32_t)ctx->regs.arg[2]) {
    case MADV_DONTFORK: set = VM_REGION_FLAG_NOT_COPIED; break;
    case MADV_DOFORK: clear = VM_REGION_FLAG_NOT_COPIED; break;
    case MADV_WIPEONFORK: set = VM_REGION_FLAG_COPIED_EMPTY; break;
    case MADV_KEEPONFORK: clear = VM_REGION_FLAG_COPIED_EMPTY; break;
    default: return bh_op_result_value(-LINUX_EINVAL);
    }
    if ((address & (PAGE_SIZE - 1U)) != 0U) return bh_op_result_value(-LINUX_EINVAL);
    if (length == 0U) return bh_op_result_value(0);
    if (sched_begin_kernel_work() != K_OK) return bh_op_result_value(-LINUX_EAGAIN);
    switch (vm_choose_copied(ctx->process->addr_space, address, length, set, clear)) {
    case K_OK: return bh_op_result_value(0);
    case K_ERR_INVALID_ARG: return bh_op_result_value(-LINUX_EINVAL);
    default: return bh_op_result_value(-LINUX_ENOMEM); /* also for a part that is not mapped */
    }
}
