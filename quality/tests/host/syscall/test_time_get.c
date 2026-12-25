#include <assert.h>
#include <bharat/uapi/time/time.h>
#include <stdio.h>

#include "kernel/status.h"
#include "sched/sched.h"
#include "syscall/usercopy.h"
#include "time/ktime.h"
#include "trap/syscall_context.h"
#include "trap/syscall_status.h"

/* The clock of a thread that moves between CPUs whose counters differ. */

static uint64_t g_now;

bh_ktime_t bh_ktime_now(void) { return g_now; }
bh_status_t bh_copy_to_user(void *dst, const void *src, size_t len) {
    assert(len == sizeof(uint64_t));
    *(uint64_t *)dst = *(const uint64_t *)src;
    return BH_OK;
}

bh_operation_result_t bh_sys_time_get(bh_syscall_ctx_t *ctx);

static uint64_t read_clock(bh_thread_t *thread, uint64_t counter) {
    uint64_t out = 0;
    bh_syscall_ctx_t ctx = {.thread = thread};
    ctx.regs.arg[0] = BH_CLOCK_MONOTONIC;
    ctx.regs.arg[1] = (uintptr_t)&out;
    g_now = counter;
    assert(bh_sys_time_get(&ctx).value == K_OK);
    return out;
}

int main(void) {
    bh_thread_t a = {0};
    bh_thread_t b = {0};
    assert(read_clock(&a, 1000U) == 1000U);
    assert(read_clock(&a, 900U) == 1000U); /* this CPU is behind the last one */
    assert(read_clock(&a, 1001U) == 1001U);
    assert(read_clock(&b, 900U) == 900U); /* one thread does not change another's clock */
    printf("test_time_get passed\n");
    return 0;
}
