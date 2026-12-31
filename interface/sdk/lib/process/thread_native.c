#include <bharat/runtime/runtime.h>
#include <bharat/uapi/init/bootstrap.h>
#include <thread_user.h>

#include "thread_backend.h"

/*
 * Threads of a program that runs on Bharat-OS. The program's own capability allows what is done
 * here, and the kernel checks it for every call.
 *
 * With an MMU each stack has a place of its own in the address space, with a page below it that
 * is never there. With only an MPU the smallest memory a program can get is 64 KiB, and each
 * takes one of few protection regions. So there small stacks share such a block, and nothing
 * notices if one grows into the next.
 */

#define PAGE ((uintptr_t)0x1000U)
#define STACKS_START ((uintptr_t)0x70000000U)
#define STACK_DISTANCE ((uintptr_t)0x100000U)
#define NS_PER_TICK 1000000U

#if defined(BHARAT_PROFILE_MPU_ONLY)
#define STACK_DEFAULT ((size_t)0x2000U)
#define BLOCK_STACKS 8U /* of the default size */
#else
#define STACK_DEFAULT ((size_t)0x10000U)
#define BLOCK_STACKS 1U
#endif
#define BLOCK_LENGTH (BLOCK_STACKS * STACK_DEFAULT)

typedef struct {
    bh_private_memory_t memory;
    uint32_t stacks; /* how many are in use. The memory is there while it is not 0 */
    uint32_t taken;  /* a bit for each */
} stack_block_t;

typedef struct {
    stack_block_t *block; /* which has the stack, or NULL if it has memory of its own */
    bh_private_memory_t memory;
    uint32_t in_block;
    uint64_t id;
} native_thread_t;

static native_thread_t g_threads[BH_THREAD_BACKEND_THREADS];
static stack_block_t g_blocks[BH_THREAD_BACKEND_THREADS / BLOCK_STACKS];
static bh_thread_lock_t g_blocks_lock;

static uint32_t self_cap(void) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    return startup ? (uint32_t)startup->bootstrap.self_process_cap : 0U;
}

static int result_of(long status) {
    switch (status) {
    case 0: return BH_THREAD_BACKEND_OK;
    case BH_ERR_TIMEOUT: return BH_THREAD_BACKEND_TIMEOUT;
    case BH_ERR_ACCESS_DENIED: return BH_THREAD_BACKEND_DENIED;
    case BH_ERR_NOT_SUPPORTED: return BH_THREAD_BACKEND_NOT_AVAILABLE;
    /* A limit of the program is reached, or the system has no more */
    case BH_ERR_NO_MEMORY:
    case BH_ERR_RESOURCE_EXHAUSTED: return BH_THREAD_BACKEND_NO_MEMORY;
    default: return BH_THREAD_BACKEND_FAILED;
    }
}

/* Memory of its own for a stack. place: below BH_THREAD_BACKEND_THREADS */
static long reserve(uint32_t place, uintptr_t size, bh_private_memory_t *out) {
    return bh_private_reserve(self_cap(), STACKS_START + (place + 1U) * STACK_DISTANCE - size, size,
                              BH_VM_PROT_READ | BH_VM_PROT_WRITE, out);
}

/* A stack of the default size from a block that has one left, or else from a new block */
static long take_from_block(native_thread_t *thread) {
    stack_block_t *block = NULL;
    for (uint32_t i = 0U; i < BH_THREAD_BACKEND_THREADS / BLOCK_STACKS; ++i) {
        stack_block_t *const candidate = &g_blocks[i];
        if (candidate->stacks != 0U && candidate->stacks < BLOCK_STACKS) {
            block = candidate;
            break;
        }
        if (candidate->stacks == 0U && !block) block = candidate;
    }
    if (!block) return BH_ERR_RESOURCE_EXHAUSTED; /* not reached: there is one for each thread */
    if (block->stacks == 0U) {
        const long status = reserve((uint32_t)(block - g_blocks), BLOCK_LENGTH, &block->memory);
        if (status != 0) return status;
        block->taken = 0U;
    }
    uint32_t i = 0U;
    while ((block->taken & (1U << i)) != 0U) ++i;
    block->taken |= 1U << i;
    block->stacks++;
    thread->block = block;
    thread->in_block = i;
    thread->memory = (bh_private_memory_t){
        .address = (uint8_t *)block->memory.address + i * STACK_DEFAULT, .length = STACK_DEFAULT};
    return 0;
}

static long take_stack(uint32_t place, size_t size) {
    native_thread_t *thread = &g_threads[place];
    if (BLOCK_STACKS > 1U && size <= STACK_DEFAULT) {
        bh_thread_lock(self_cap(), &g_blocks_lock);
        const long status = take_from_block(thread);
        bh_thread_unlock(self_cap(), &g_blocks_lock);
        return status;
    }
    thread->block = NULL;
    return reserve(place, (size + PAGE - 1U) & ~(PAGE - 1U), &thread->memory);
}

static long give_stack(uint32_t place) {
    const native_thread_t *thread = &g_threads[place];
    stack_block_t *block = thread->block;
    if (!block) return bh_private_release(self_cap(), &thread->memory);
    long status = 0;
    bh_thread_lock(self_cap(), &g_blocks_lock);
    if (block->stacks == 1U) status = bh_private_release(self_cap(), &block->memory);
    if (status == 0) {
        block->taken &= ~(1U << thread->in_block);
        block->stacks--;
    }
    bh_thread_unlock(self_cap(), &g_blocks_lock);
    return status;
}

int bh_thread_backend_start(uint32_t place, void (*function)(void *), void *argument,
                            size_t stack_size) {
    native_thread_t *thread = &g_threads[place];
    if (stack_size == 0U) stack_size = STACK_DEFAULT;
    if (stack_size > STACK_DISTANCE - PAGE) return BH_THREAD_BACKEND_NO_MEMORY;
    long status = take_stack(place, stack_size);
    if (status != 0) return result_of(status);
    status = bh_thread_run(self_cap(), function, argument, thread->memory.address,
                           (uint32_t)thread->memory.length, 0U, 0U, &thread->id);
    if (status != 0) (void)give_stack(place);
    return result_of(status);
}

int bh_thread_backend_join(uint32_t place) {
    const long status = bh_thread_join(self_cap(), g_threads[place].id);
    return result_of(status != 0 ? status : give_stack(place));
}

void bh_thread_backend_exit(void) { bh_thread_exit(0); }

static uint32_t ticks_of(uint64_t timeout_ns) {
    if (timeout_ns == BH_THREAD_BACKEND_FOREVER) return BH_WAIT_FOREVER;
    /* Without a 64-bit division. A long wait ends early, and the caller looks at the clock. */
    return timeout_ns >= 4000000000U ? 4000U
                                     : ((uint32_t)timeout_ns + NS_PER_TICK - 1U) / NS_PER_TICK;
}

int bh_thread_backend_wait(const uint32_t *word, uint32_t expected, uint64_t timeout_ns) {
    const long status = bh_thread_wait(self_cap(), word, expected, ticks_of(timeout_ns));
    return status == BH_ERR_TRY_AGAIN ? BH_THREAD_BACKEND_OK : result_of(status);
}

_Static_assert(BH_THREAD_BACKEND_WAITERS == BH_LOCK_WAITERS &&
               BH_THREAD_BACKEND_HOLDER == BH_LOCK_HOLDER, "the lock word is the kernel's");

uint32_t bh_thread_backend_number(void) { return bh_thread_number(self_cap()); }

int bh_thread_backend_lock(uint32_t *word, uint32_t expected, uint64_t timeout_ns) {
    const long status = bh_thread_wait_lock(self_cap(), word, expected, ticks_of(timeout_ns));
    switch (status) {
    case BH_ERR_TRY_AGAIN:
    case BH_ERR_INTERRUPTED: return BH_THREAD_BACKEND_AGAIN;
    case BH_ERR_BAD_STATE: return BH_THREAD_BACKEND_ABANDONED;
    case BH_ERR_INVALID_ARGUMENT: return BH_THREAD_BACKEND_CIRCLE;
    default: return result_of(status);
    }
}

int bh_thread_backend_unlock(uint32_t *word) {
    return result_of(bh_thread_pass_lock(self_cap(), word));
}

int bh_thread_backend_wake(const uint32_t *word, uint32_t threads) {
    return result_of(bh_thread_wake(self_cap(), word, threads));
}

uint64_t bh_thread_backend_now_ns(void) {
    uint64_t now = 0U;
    /* The only reason to fail is an address that is not the program's */
    return bharat_runtime_now_ns(&now) == 0 ? now : 0U;
}
