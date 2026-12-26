/* SPDX-License-Identifier: MIT */
#include "linux_futex.h"
#include "linux_errno.h"
#include "linux_types.h"
#include "process/user_thread.h"
#include "sched/sched.h"
#include "syscall/usercopy.h"

/* Only between the threads of one program, whatever FUTEX_PRIVATE_FLAG says. */

/* The timeout in ticks. One that has a part of a tick left waits for the whole one. */
static long futex_ticks(uintptr_t timeout, uint64_t *ticks) {
    linux_timespec_t ts = {0};
    *ticks = THREAD_WAIT_FOREVER;
    if (timeout == 0U) return 0;
    if (bh_copy_from_user(&ts, (const void *)timeout, sizeof(ts)) != BH_OK) return -LINUX_EFAULT;
    if (ts.tv_sec < 0 || ts.tv_nsec < 0 || ts.tv_nsec >= 1000000000L) return -LINUX_EINVAL;
    *ticks = (uint64_t)ts.tv_sec * 1000U + ((uint64_t)ts.tv_nsec + 999999U) / 1000000U;
    return 0;
}

static long futex_wait(uintptr_t address, uint32_t expected, uint32_t bits, uintptr_t timeout) {
    uint64_t ticks;
    const long failed = futex_ticks(timeout, &ticks);
    if (failed != 0) return failed;
    switch (user_word_wait(address, expected, bits, ticks)) {
    case K_OK: return 0;
    case K_ERR_AGAIN: return -LINUX_EAGAIN;
    case K_ERR_TIMEOUT: return -LINUX_ETIMEDOUT;
    default: return -LINUX_EFAULT;
    }
}

bh_operation_result_t linux_futex_dispatch(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) return bh_op_result_value(-LINUX_EINVAL);
    const uintptr_t address = ctx->regs.arg[0];
    const int command = (int)ctx->regs.arg[1] & (int)FUTEX_CMD_MASK;
    const uint32_t value = (uint32_t)ctx->regs.arg[2];
    const bool has_bits = command == FUTEX_WAIT_BITSET || command == FUTEX_WAKE_BITSET;
    const uint32_t bits = has_bits ? (uint32_t)ctx->regs.arg[5] : UINT32_MAX;
    if (address % sizeof(uint32_t) != 0U || bits == 0U) return bh_op_result_value(-LINUX_EINVAL);

    switch (command) {
    case FUTEX_WAIT:
    case FUTEX_WAIT_BITSET:
        return bh_op_result_value(futex_wait(address, value, bits, ctx->regs.arg[3]));
    case FUTEX_WAKE:
    case FUTEX_WAKE_BITSET:
        return bh_op_result_value(
            (long)thread_wake(ctx->process, THREAD_WAIT_WORD, address, bits, value));
    default:
        return bh_op_result_value(-LINUX_ENOSYS);
    }
}
