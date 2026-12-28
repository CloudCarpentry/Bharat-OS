#ifndef BHARAT_LINUX_TIME_H
#define BHARAT_LINUX_TIME_H

#include <stdbool.h>
#include "linux_syscall_numbers_arm32.h"
#include "linux_types.h"
#include "syscall/usercopy.h"
#include "trap/syscall_context.h"

/* Programs for 32-bit ARM have two calls for everything with a time: the old one, in which
 * the seconds have 32 bits, and a new one. A C library uses the old one as long as the
 * value fits. */
typedef struct {
    int32_t tv_sec;
    int32_t tv_nsec;
} linux_old_timespec32_t;

static inline bool linux_call_has_old_time(const bh_syscall_ctx_t *ctx) {
#if defined(__arm__)
    switch (ctx->regs.nr) {
    case LINUX_ARM32_SYS_CLOCK_GETTIME:
    case LINUX_ARM32_SYS_FUTEX:
    case LINUX_ARM32_SYS_NANOSLEEP:
    case LINUX_ARM32_SYS_CLOCK_NANOSLEEP:
    case LINUX_ARM32_SYS_PPOLL:
    case LINUX_ARM32_SYS_TIMERFD_SETTIME:
    case LINUX_ARM32_SYS_TIMERFD_GETTIME:
    case LINUX_ARM32_SYS_RT_SIGTIMEDWAIT:
        return true;
    default:
        return false;
    }
#else
    (void)ctx;
    return false;
#endif
}

/* Reads or writes count times at a user address, as the call of ctx has them. */
static inline bh_status_t linux_times_from_user(const bh_syscall_ctx_t *ctx, linux_timespec_t *out,
                                                uintptr_t address, uint32_t count) {
    if (!linux_call_has_old_time(ctx)) {
        const bh_status_t status =
            bh_copy_from_user(out, (const void *)address, count * sizeof(*out));
#if defined(__arm__)
        /* Programs have 32 bits there, and leave anything in the rest */
        for (uint32_t i = 0; status == BH_OK && i < count; ++i)
            out[i].tv_nsec = (int32_t)out[i].tv_nsec;
#endif
        return status;
    }
    for (uint32_t i = 0; i < count; ++i) {
        linux_old_timespec32_t old;
        const bh_status_t status = bh_copy_from_user(
            &old, (const void *)(address + i * sizeof(old)), sizeof(old));
        if (status != BH_OK) return status;
        out[i] = (linux_timespec_t){.tv_sec = old.tv_sec, .tv_nsec = old.tv_nsec};
    }
    return BH_OK;
}

static inline bh_status_t linux_times_to_user(const bh_syscall_ctx_t *ctx, uintptr_t address,
                                              const linux_timespec_t *times, uint32_t count) {
    if (!linux_call_has_old_time(ctx))
        return bh_copy_to_user((void *)address, times, count * sizeof(*times));
    for (uint32_t i = 0; i < count; ++i) {
        const linux_old_timespec32_t old = {
            .tv_sec = times[i].tv_sec > INT32_MAX ? INT32_MAX : (int32_t)times[i].tv_sec,
            .tv_nsec = (int32_t)times[i].tv_nsec};
        const bh_status_t status =
            bh_copy_to_user((void *)(address + i * sizeof(old)), &old, sizeof(old));
        if (status != BH_OK) return status;
    }
    return BH_OK;
}

#endif /* BHARAT_LINUX_TIME_H */
