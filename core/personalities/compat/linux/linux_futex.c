/* SPDX-License-Identifier: MIT */
#include "linux_futex.h"
#include "linux_errno.h"
#include "linux_signal.h"
#include "linux_thread.h"
#include "process/user_thread.h"
#include "sched/sched.h"
#include "syscall/usercopy.h"
#include "trap/user_word.h"
#include "time/ktime.h"

/* Only between the threads of one program, whatever FUTEX_PRIVATE_FLAG says. */

static long wait_for_ticks(uintptr_t address, uint32_t expected, uint32_t bits, uint64_t ticks) {
    switch (user_word_wait(address, expected, bits, ticks)) {
    case K_OK: return 0;
    case K_ERR_AGAIN: return -LINUX_EAGAIN;
    case K_ERR_TIMEOUT: return -LINUX_ETIMEDOUT;
    /* Programs look at the word again after a wake-up without a reason */
    case K_ERR_INTERRUPTED: return linux_signal_waits() ? -LINUX_EINTR : 0;
    default: return -LINUX_EFAULT;
    }
}

/* FUTEX_WAIT gives a length of time, and FUTEX_WAIT_BITSET a point in time. */
static long futex_wait(bh_syscall_ctx_t *ctx, uint32_t expected, uint32_t bits,
                       bool absolute, bool time_of_day) {
    const uintptr_t address = ctx->regs.arg[0];
    const uintptr_t timeout = ctx->regs.arg[3];
    if (timeout == 0U) {
        const long woken = wait_for_ticks(address, expected, bits, THREAD_WAIT_FOREVER);
        return woken == -LINUX_EINTR ? linux_interrupted(ctx, LINUX_REPEAT_BY_ACTION) : woken;
    }
    uint64_t time = 0U;
    const long failed = linux_read_time(ctx, timeout, &time);
    if (failed != 0) return failed;
    if (absolute && time_of_day) return -LINUX_ENOSYS; /* the kernel does not know it */
    const uint64_t now = bh_ktime_now();
    const uint64_t end = linux_call_end(
        ctx, absolute ? time : time > UINT64_MAX - now ? UINT64_MAX : now + time);
    const uint64_t left = end > now ? end - now : 0U;
    const long result =
        wait_for_ticks(address, expected, bits, left != 0U ? sched_ticks_for_ns(left) : 0U);
    /* Ticks that come late are close together, so the wait can end a little too early */
    const bool interrupted = result == -LINUX_EINTR ||
                             (result == -LINUX_ETIMEDOUT && linux_sleep_or_signal(end));
    return interrupted ? linux_interrupted_until(ctx, end) : result;
}

/* Wakes some and lets the others wait for another word, so that they do not all wake up only
 * to wait for the same lock. */
static long futex_requeue(const bh_process_t *process, uintptr_t from, uintptr_t to,
                          uint32_t wake, uint32_t move) {
    if (to % sizeof(uint32_t) != 0U || wake > INT32_MAX || move > INT32_MAX) return -LINUX_EINVAL;
    const uint32_t woken = thread_wake(process, THREAD_WAIT_WORD, from, UINT32_MAX, wake);
    return (long)(woken + thread_wait_move(process, from, to, move));
}

/* Locks with priority inheritance: see thread_lock_wait_begin(). The program takes and frees such a
 * lock without the kernel while nobody waits, so the kernel changes the word in one step too. */

#define TRIES 16U

/* A program that changes the word all the time must not keep this CPU to itself */
static bool gives_way(uint32_t *tries) {
    if (++*tries % TRIES != 0U) return true;
    bh_thread_yield();
    return !linux_signal_waits();
}

static long futex_lock(bh_syscall_ctx_t *ctx, bool waits) {
    const uintptr_t address = ctx->regs.arg[0];
    const uint32_t own = (uint32_t)linux_thread_number(ctx->thread);
    uint32_t value = 0U;
    uint32_t tries = 0U;
    /* A point in time of the day, which the kernel does not know */
    if (waits && ctx->regs.arg[3] != 0U) return -LINUX_ENOSYS;
    if (bh_copy_from_user(&value, (const void *)address, sizeof(value)) != BH_OK)
        return -LINUX_EFAULT;
    do {
        const uint32_t holder = value & FUTEX_TID_MASK;
        if (holder == own) return -LINUX_EDEADLK;
        const uint64_t thread_id = linux_find_thread(ctx->process, (long)holder);
        if (holder != 0U && !waits) {
            if (thread_id != 0U) return -LINUX_EAGAIN;
            /* It may have freed the lock before it ended */
            const uint32_t before = value;
            if (bh_copy_from_user(&value, (const void *)address, sizeof(value)) != BH_OK)
                return -LINUX_EFAULT;
            if (value == before) return -LINUX_ESRCH;
            continue;
        }
        const uint32_t next = holder == 0U ? (value & FUTEX_OWNER_DIED) | own : value | FUTEX_WAITERS;
        kstatus_t status = next == value ? K_OK : user_word_replace(address, &value, next);
        if (status == K_OK) {
            if (holder == 0U) return 0;
            status = user_lock_wait(address, next, thread_id, THREAD_WAIT_FOREVER);
            if (status == K_OK) return 0;
            if (status == K_ERR_BAD_STATE) {
                if (thread_id == 0U) return -LINUX_ESRCH;
                /* It ended meanwhile. One of those that waited gets the lock, as on Linux. */
                value = next;
                status = user_word_replace(address, &value, FUTEX_OWNER_DIED | FUTEX_WAITERS | own);
                if (status == K_OK) return 0;
            }
            if (status == K_ERR_INVALID_ARG) return -LINUX_EDEADLK;
            if (status == K_ERR_INTERRUPTED && linux_signal_waits()) break;
            if ((status == K_ERR_AGAIN || status == K_ERR_INTERRUPTED) &&
                bh_copy_from_user(&value, (const void *)address, sizeof(value)) == BH_OK) continue;
            return -LINUX_EFAULT;
        }
        if (status != K_ERR_AGAIN) return -LINUX_EFAULT;
    } while (gives_way(&tries));
    /* C libraries do not expect that a signal ends this call */
    return linux_interrupted(ctx, LINUX_REPEAT_ALWAYS);
}

/* Only the holder may do this. Others can still set FUTEX_WAITERS. K_ERR_AGAIN: the program has
 * changed more than that. */
static kstatus_t pass_lock(uintptr_t address, uint32_t own, uint32_t *value, uint32_t next) {
    kstatus_t status = K_ERR_AGAIN;
    for (uint32_t i = 0U; status == K_ERR_AGAIN && i < TRIES; ++i) {
        if ((*value & FUTEX_TID_MASK) != own) return K_ERR_AGAIN;
        status = user_word_replace(address, value, next);
    }
    if (status == K_OK) *value = next;
    return status;
}

static long futex_unlock(const bh_syscall_ctx_t *ctx) {
    const bh_process_t *process = ctx->process;
    const uintptr_t address = ctx->regs.arg[0];
    uint32_t own = (uint32_t)linux_thread_number(ctx->thread);
    uint32_t value = 0U;
    if (bh_copy_from_user(&value, (const void *)address, sizeof(value)) != BH_OK)
        return -LINUX_EFAULT;
    if ((value & FUTEX_TID_MASK) != own) return -LINUX_EPERM;

    kstatus_t status;
    uint64_t next;
    do {
        next = thread_lock_choose(process, address);
        const uint32_t number = next != 0U ? (uint32_t)linux_number_of(process, next) : 0U;
        status = pass_lock(address, own, &value, number != 0U ? number | FUTEX_WAITERS : 0U);
        if (next == 0U) {
            if (status == K_OK) thread_lock_release(process, address);
            break;
        }
        own = number;
        /* If the word cannot be written, nobody gets the lock, and the chosen one is told */
    } while (!thread_lock_give(process, address, next, status) && status == K_OK);
    thread_lock_released();
    return status == K_OK ? 0 : status == K_ERR_AGAIN ? -LINUX_EINVAL : -LINUX_EFAULT;
}

bh_operation_result_t linux_futex_dispatch(bh_syscall_ctx_t *ctx) {
    if (!ctx || !ctx->process) return bh_op_result_value(-LINUX_EINVAL);
    const uintptr_t address = ctx->regs.arg[0];
    const uint32_t operation = (uint32_t)ctx->regs.arg[1];
    const bool time_of_day = (operation & FUTEX_CLOCK_REALTIME) != 0U;
    const uint32_t value = (uint32_t)ctx->regs.arg[2];
    const uint32_t last = (uint32_t)ctx->regs.arg[5];
    if (address % sizeof(uint32_t) != 0U) return bh_op_result_value(-LINUX_EINVAL);

    switch (operation & (uint32_t)FUTEX_CMD_MASK) {
    case FUTEX_WAIT:
        return bh_op_result_value(futex_wait(ctx, value, UINT32_MAX, false, false));
    case FUTEX_WAIT_BITSET:
        if (last == 0U) return bh_op_result_value(-LINUX_EINVAL);
        return bh_op_result_value(futex_wait(ctx, value, last, true, time_of_day));
    case FUTEX_WAKE:
        return bh_op_result_value(
            (long)thread_wake(ctx->process, THREAD_WAIT_WORD, address, UINT32_MAX, value));
    case FUTEX_WAKE_BITSET:
        if (last == 0U) return bh_op_result_value(-LINUX_EINVAL);
        return bh_op_result_value(
            (long)thread_wake(ctx->process, THREAD_WAIT_WORD, address, last, value));
    case FUTEX_CMP_REQUEUE: {
        uint32_t now = 0U;
        if (bh_copy_from_user(&now, (const void *)address, sizeof(now)) != BH_OK)
            return bh_op_result_value(-LINUX_EFAULT);
        if (now != last) return bh_op_result_value(-LINUX_EAGAIN);
        return bh_op_result_value(futex_requeue(ctx->process, address, ctx->regs.arg[4], value,
                                                (uint32_t)ctx->regs.arg[3]));
    }
    case FUTEX_REQUEUE:
        return bh_op_result_value(futex_requeue(ctx->process, address, ctx->regs.arg[4], value,
                                                (uint32_t)ctx->regs.arg[3]));
    case FUTEX_LOCK_PI:
        return bh_op_result_value(futex_lock(ctx, true));
    case FUTEX_TRYLOCK_PI:
        return bh_op_result_value(futex_lock(ctx, false));
    case FUTEX_UNLOCK_PI:
        return bh_op_result_value(futex_unlock(ctx));
    default:
        return bh_op_result_value(-LINUX_ENOSYS);
    }
}
