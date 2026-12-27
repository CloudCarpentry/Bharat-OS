#ifndef BHARAT_THREAD_USER_H
#define BHARAT_THREAD_USER_H

#include <stdbool.h>
#include <stdint.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/vm/memory.h>

/* More threads for a program. They share its memory and its capabilities, and each may run
 * on another CPU. The program ends when main() returns, with bh_process_exit(), when any
 * thread faults, or with its last thread. If the first thread calls bh_thread_exit(), the
 * others go on.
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

/* Ends all threads of the program. Its launcher can read the status. */
static inline __attribute__((noreturn)) void bh_process_exit(uint32_t process_cap, int32_t status) {
    (void)bh_shared_invoke(process_cap, BH_PROCESS_OP_EXIT, (const void *)(uintptr_t)(uint32_t)status, 0);
    bh_thread_exit(status); /* without a capability to itself it can end only this thread */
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

/* Waits until bh_thread_has_ended() */
static inline long bh_thread_join(uint32_t process_cap, uint64_t thread_id) {
    return bh_shared_invoke(process_cap, BH_PROCESS_OP_WAIT_THREAD,
                            (const void *)(uintptr_t)(uint32_t)thread_id,
                            (void *)(uintptr_t)(uint32_t)(thread_id >> 32));
}

/* Sleeps until another thread wakes the word. Returns 0, BH_ERR_TRY_AGAIN if it does not
 * have the expected value, or BH_ERR_TIMEOUT after so many ticks, 0 for never. Look at the
 * word again after any of them. */
static inline long bh_thread_wait(uint32_t process_cap, const uint32_t *word, uint32_t expected,
                                  uint32_t ticks) {
    const bh_wait_request_t request = {.version = BH_WAIT_ABI_VERSION,
        .struct_size = sizeof(request), .address = (uintptr_t)word, .expected = expected,
        .ticks = ticks};
    return bh_shared_invoke(process_cap, BH_PROCESS_OP_WAIT_WORD, &request, 0);
}

/* Change the word first */
static inline long bh_thread_wake(uint32_t process_cap, const uint32_t *word, uint32_t threads) {
    return bh_shared_invoke(process_cap, BH_PROCESS_OP_WAKE_WORD, word, (void *)(uintptr_t)threads);
}

/* A lock that needs the kernel only if a thread has to wait. Starts as {0}. */
typedef struct {
    uint32_t state; /* 0: free, 1: taken, 2: taken, and others may wait */
} bh_thread_lock_t;

static inline void bh_thread_lock(uint32_t process_cap, bh_thread_lock_t *lock) {
    uint32_t is_free = 0U;
    if (__atomic_compare_exchange_n(&lock->state, &is_free, 1U, false, __ATOMIC_ACQUIRE,
                                    __ATOMIC_RELAXED)) return;
    while (__atomic_exchange_n(&lock->state, 2U, __ATOMIC_ACQUIRE) != 0U)
        (void)bh_thread_wait(process_cap, &lock->state, 2U, BH_WAIT_FOREVER);
}

static inline void bh_thread_unlock(uint32_t process_cap, bh_thread_lock_t *lock) {
    if (__atomic_exchange_n(&lock->state, 0U, __ATOMIC_RELEASE) == 2U)
        (void)bh_thread_wake(process_cap, &lock->state, 1U);
}

/* Data of its own for each thread. Every thread sets it for itself before it reads it, and
 * keeps the block for as long as it reads it. */
typedef struct bh_thread_block {
    struct bh_thread_block *self; /* x86_64 reads the block only through this */
    void *data;
} bh_thread_block_t;

static inline long bh_thread_set_data(uint32_t process_cap, bh_thread_block_t *block, void *data) {
    *block = (bh_thread_block_t){.self = block, .data = data};
#if defined(__riscv)
    (void)process_cap;
    __asm__ volatile("mv tp, %0" : : "r"(block) : "memory");
    return 0;
#else
    return bh_shared_invoke(process_cap, BH_PROCESS_OP_SET_THREAD_POINTER, block, 0);
#endif
}

static inline void *bh_thread_data(void) {
    const bh_thread_block_t *block = 0;
#if defined(__riscv)
    __asm__ volatile("mv %0, tp" : "=r"(block));
#elif defined(__x86_64__)
    __asm__ volatile("movq %%fs:0, %0" : "=r"(block));
#elif defined(__aarch64__)
    __asm__ volatile("mrs %0, tpidr_el0" : "=r"(block));
#elif defined(__arm__)
    __asm__ volatile("mrc p15, 0, %0, c13, c0, 3" : "=r"(block));
#else
#error "bh_thread_data() needs the register of this architecture"
#endif
    return block->data;
}

#endif
