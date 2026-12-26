#ifndef BHARAT_THREAD_USER_H
#define BHARAT_THREAD_USER_H

#include <stdbool.h>
#include <stdint.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/vm/memory.h>

/* More threads for a program. They share its memory and its capabilities, and each may run
 * on another CPU. The program ends when its first thread ends, or when any thread faults.
 *
 * process_cap is the program's own bootstrap.self_process_cap. */

typedef void (*bh_thread_function_t)(void *argument);

typedef struct {
    bh_thread_function_t function;
    void *argument;
} bh_thread_start_t;

static inline __attribute__((noreturn)) void bh_thread_exit(int32_t status) {
    for (;;) (void)bh_syscall(SYSCALL_THREAD_EXIT, status, 0, 0, 0, 0, 0);
}

static __attribute__((noreturn, unused)) void bh_thread_main(void *start) {
    const bh_thread_start_t todo = *(const bh_thread_start_t *)start;
    todo.function(todo.argument);
    bh_thread_exit(0);
}

/* Runs function(argument) on the stack, which must stay until bh_thread_has_ended().
 * cpus: mask of the CPUs that may run it, or 0 for those of the caller.
 * priority: or 0 for that of the caller. Returns 0 or the kernel's status. */
static inline long bh_thread_run(uint32_t process_cap, bh_thread_function_t function,
                                 void *argument, void *stack, uint32_t stack_size, uint32_t cpus,
                                 uint32_t priority, uint64_t *out_thread_id) {
    const uintptr_t start = ((uintptr_t)stack + stack_size - sizeof(bh_thread_start_t)) &
                            ~(uintptr_t)(BH_THREAD_STACK_ALIGNMENT - 1U);
    *(bh_thread_start_t *)start = (bh_thread_start_t){.function = function, .argument = argument};
    const bh_thread_request_t request = {.version = BH_THREAD_ABI_VERSION,
        .struct_size = sizeof(request), .entry = (uintptr_t)bh_thread_main, .stack_top = start,
        .argument = start, .cpus = cpus, .priority = priority};
    bh_thread_result_t result = {0};
    const long status = bh_shared_invoke(process_cap, BH_PROCESS_OP_START_THREAD, &request,
                                         &result);
    if (status == 0) *out_thread_id = result.thread_id;
    return status;
}

/* True once nobody uses the stack of the thread any more */
static inline bool bh_thread_has_ended(uint32_t process_cap, uint64_t thread_id) {
    return bh_shared_invoke(process_cap, BH_PROCESS_OP_HAS_THREAD,
                            (const void *)(uintptr_t)(uint32_t)thread_id,
                            (void *)(uintptr_t)(uint32_t)(thread_id >> 32)) ==
           BH_ERR_NOT_FOUND;
}

#endif
