#ifndef BHARAT_THREAD_CHECK_H
#define BHARAT_THREAD_CHECK_H

#include <private_memory_check.h>
#include <thread_user.h>

/*
 * A program with several threads, each on another CPU if there are enough. They use the
 * kernel at the same time, wait at one endpoint, and use memory that is mapped while they
 * run. At the end all of them must end with the program, whatever they are doing, unless only
 * its first thread leaves. The parent must learn how it ended. Both sides are here, because
 * init and rt-supervisor each start another program for this.
 */

#define BH_THREADS 3U
#define BH_THREAD_STACK 0x3000U
#define BH_THREAD_ADDRESS 0x62000000U /* the state of the threads and their stacks */
#define BH_THREAD_LATE_ADDRESS 0x64000000U
#define BH_THREAD_LENGTH 0x10000U
#define BH_THREAD_CALLS 10U
#define BH_THREAD_ROUNDS 2U
#define BH_THREAD_TURNS 60U
#define BH_THREAD_NO_CPU (1U << 31) /* no build has so many */

/* The parent says how the program is to end */
enum {
    BH_THREAD_MSG_LEAVE = 41, /* its first thread ends, and the others go on */
    BH_THREAD_MSG_FAULT,      /* another thread faults */
    BH_THREAD_MSG_EXIT,       /* another thread ends the program */
    BH_THREAD_MSG_RETURN,     /* its main function returns */
    BH_THREAD_MSG_STAY,       /* the parent ends it */
    BH_THREAD_MSG_ENDING,     /* reported just before */
    BH_THREAD_MSG_WITHOUT_FIRST, /* reported by the others after they used the kernel */
};
#define BH_THREAD_WAYS_TO_END 5U
#define BH_THREAD_LEAVE_STATUS 77
#define BH_THREAD_EXIT_STATUS (-5)

struct bh_thread_state;

typedef struct {
    struct bh_thread_state *state;
    uint32_t index;
    uint32_t failed; /* the step, or 0 */
    uint64_t id;
} bh_thread_worker_t;

typedef struct bh_thread_state {
    uint32_t process_cap;
    uint32_t send;
    uint32_t receive;
    uint32_t calls;    /* made by all threads */
    uint32_t waiting;  /* threads that are past their calls */
    uint32_t received; /* sum of the messages */
    uint32_t written;
    uint32_t counter;
    uint32_t end; /* how the last workers are to end the program, or 0 */
    const bh_share_child_t *program;
    bh_thread_lock_t lock;
    uint32_t locked;   /* counted without atomics, under the lock */
    uint32_t never;    /* nobody wakes it */
    uint32_t go;
    uint32_t turn;     /* whose turn it is, counted on */
    uint32_t *late; /* memory that did not exist when the threads started */
    uint32_t turns[2]; /* see bh_thread_register_worker() and bh_thread_priority_worker() */
    uint32_t holder;   /* a lock that says who has it */
    bh_thread_worker_t workers[BH_THREADS + 1U];
} bh_thread_state_t;

_Static_assert(sizeof(bh_thread_state_t) + sizeof(bh_share_child_t) <= 0x1000U, "the stacks begin after one page");
_Static_assert(0x1000U + (BH_THREADS + 1U) * BH_THREAD_STACK <= BH_THREAD_LENGTH, "room for the stacks");

static inline uint32_t bh_thread_word(uint32_t index) {
    return 0x54485244U + index * 0x01010101U;
}

/* ---- Variables of which each thread has its own ---- */

typedef struct {
    uint32_t zero[5];
    const bh_thread_worker_t *self;
} __attribute__((aligned(64))) bh_thread_own_t;

static _Thread_local uint32_t bh_thread_own_first = 0x4F574E31U;
static _Thread_local bh_thread_own_t bh_thread_own;
/* The compiler reads the place of this one from a table, as it does for one that is defined in
 * another file */
static _Thread_local __attribute__((tls_model("initial-exec"))) uint32_t bh_thread_own_last = 0x4F574E32U;

/* Every thread starts with the values from the file, whatever others have done with theirs. */
static __attribute__((unused, noinline)) bool bh_thread_own_start(const bh_thread_worker_t *self) {
    const uintptr_t place = (uintptr_t)&bh_thread_own;
    if (place % sizeof(bh_thread_own_t) != 0U || bh_thread_own_first != 0x4F574E31U ||
        bh_thread_own_last != 0x4F574E32U || bh_thread_own.self) return false;
    for (uint32_t i = 0; i < 5U; ++i) if (bh_thread_own.zero[i] != 0U) return false;
    bh_thread_own.self = self;
    bh_thread_own_first = bh_thread_own_last = (uint32_t)place;
    return true;
}

static __attribute__((unused, noinline)) bool bh_thread_own_is(const bh_thread_worker_t *self) {
    const uint32_t place = (uint32_t)(uintptr_t)&bh_thread_own;
    return bh_thread_own.self == self && bh_thread_own_first == place && bh_thread_own_last == place;
}

/* ---- The other threads ---- */

/* Returns the step that failed, or 0 */
static inline uint32_t bh_thread_use_kernel(bh_thread_state_t *state, uint32_t index) {
    uint32_t on_stack[16];
    uint64_t last = 0;
    for (uint32_t i = 0; i < 16U; ++i) on_stack[i] = bh_thread_word(index) + i;
    for (uint32_t call = 0; call < BH_THREAD_CALLS; ++call) {
        uint64_t now = 0;
        uint32_t copy = 0;
        uint32_t message = index;
        uint32_t length = 0;
        bh_limit_endpoint_t endpoint = {0};
        /* On the CPU of the thread, and then on the home CPU of the program */
        if (bh_syscall(SYSCALL_TIME_GET, 1, (long)(uintptr_t)&now, 0, 0, 0, 0) != 0 || now < last)
            return 1;
        last = now;
        /* The limit may be reached by all threads together */
        if (ipc_endpoint_create(&endpoint.send, &endpoint.receive) == 0) {
            if (ipc_endpoint_send(endpoint.send, &message, sizeof(message), 0, 0, 0) != 0) return 2;
            message = 0;
            if (ipc_endpoint_receive(endpoint.receive, &message, sizeof(message), &length, 0,
                                     &copy) != 0 || message != index) return 3;
            if (ipc_endpoint_close(endpoint.receive) != 0 ||
                ipc_endpoint_close(endpoint.send) != 0) return 4;
            /* This CPU may have used copies of them */
            if (ipc_endpoint_send(endpoint.send, &message, sizeof(message), 0, 0, 0) == 0 ||
                ipc_endpoint_receive(endpoint.receive, &message, sizeof(message), &length, 0,
                                     &copy) == 0) return 10;
        }
        (void)__atomic_add_fetch(&state->calls, 1U, __ATOMIC_RELAXED);
        bh_thread_lock(state->process_cap, &state->lock);
        const uint32_t locked = *(volatile uint32_t *)&state->locked;
        /* The others now have to wait */
        if (call % 4U == 0U) bh_share_sleep();
        *(volatile uint32_t *)&state->locked = locked + 1U;
        bh_thread_unlock(state->process_cap, &state->lock);
        if (!bh_thread_own_is(&state->workers[index])) return 8;
        for (uint32_t i = 0; i < 16U; ++i) {
            if (((volatile uint32_t *)on_stack)[i] != bh_thread_word(index) + i) return 5;
        }
    }
    return 0;
}

/* One after the other, on different CPUs. A lost wake-up lets all of them wait forever. Some
 * waits are so short that they end just as the wake-up comes. */
static inline bool bh_thread_take_turns(bh_thread_state_t *state, uint32_t index) {
    for (uint32_t turn = 0; turn < BH_THREAD_TURNS; ++turn) {
        uint32_t now;
        while ((now = __atomic_load_n(&state->turn, __ATOMIC_ACQUIRE)) % BH_THREADS != index) {
            const long status = bh_thread_wait(state->process_cap, &state->turn, now,
                                               turn % 4U == 0U ? 1U : BH_WAIT_FOREVER);
            if (status != 0 && status != BH_ERR_TRY_AGAIN && status != BH_ERR_TIMEOUT) return false;
        }
        __atomic_store_n(&state->turn, now + 1U, __ATOMIC_RELEASE);
        if (bh_thread_wake(state->process_cap, &state->turn, UINT32_MAX) != 0) return false;
        /* A wake-up that comes late must not end this one */
        uint32_t message = 0, length = 0;
        if (turn % 16U == 0U && ipc_endpoint_receive(state->receive, &message, sizeof(message),
                                                     &length, 1U, 0) == 0) return false;
    }
    return true;
}

/* Writes there while the registers for the stack and the thread's own data lead nowhere. If that
 * faults, the kernel must find its own stack and data without them. */
static inline void bh_thread_fault_without_registers(uint32_t *address) {
#if defined(__x86_64__)
    __asm__ volatile("movq %%rsp, %%rcx\n\txorl %%esp, %%esp\n\tmovl $1, (%0)\n\tmovq %%rcx, %%rsp"
                     :: "r"(address) : "rcx", "cc", "memory");
#elif defined(__aarch64__)
    __asm__ volatile("mov x9, sp\n\tmov x10, #0\n\tmov sp, x10\n\tstr w9, [%0]\n\tmov sp, x9"
                     :: "r"(address) : "x9", "x10", "memory");
#elif defined(__arm__)
    __asm__ volatile("mov r3, sp\n\tmov r12, #0\n\tmov sp, r12\n\tstr r3, [%0]\n\tmov sp, r3"
                     :: "r"(address) : "r3", "r12", "memory");
#elif defined(__riscv)
    __asm__ volatile("mv t0, sp\n\tmv t1, tp\n\tli sp, 0\n\tli tp, -2048\n\tsw t0, 0(%0)\n\t"
                     "mv sp, t0\n\tmv tp, t1"
                     :: "r"(address) : "t0", "t1", "memory");
#else
    *(volatile uint32_t *)address = 1U;
#endif
}

static inline uint32_t bh_thread_work(bh_thread_state_t *state, uint32_t index) {
    const uint32_t step = bh_thread_use_kernel(state, index);
    if (step != 0U) return step;
    if (!bh_thread_take_turns(state, index)) return 11;

    uint32_t message = 0;
    uint32_t length = 0;
    uint32_t none = 0;
    (void)__atomic_add_fetch(&state->waiting, 1U, __ATOMIC_RELEASE);
    if (ipc_endpoint_receive(state->receive, &message, sizeof(message), &length, BH_SHARE_TICKS,
                             &none) != 0) return 6;
    (void)__atomic_add_fetch(&state->received, message, __ATOMIC_RELEASE);

    /* Sleeps until the main thread has the address */
    while (__atomic_load_n(&state->go, __ATOMIC_ACQUIRE) == 0U && index == 0U)
        (void)bh_thread_wait(state->process_cap, &state->go, 0U, BH_WAIT_FOREVER);
    /* Without a system call, so the thread stays on its CPU while the memory appears */
    uint32_t *late;
    do {
        late = __atomic_load_n(&state->late, __ATOMIC_ACQUIRE);
        (void)__atomic_add_fetch(&state->counter, 1U, __ATOMIC_RELAXED);
    } while (!late);
    if (late[index] != 0U) return 7;
    late[index] = bh_thread_word(index);
    (void)__atomic_add_fetch(&state->written, 1U, __ATOMIC_RELEASE);
    return 0;
}

static __attribute__((unused)) void bh_thread_worker(void *argument) {
    bh_thread_worker_t *self = argument;
    self->failed = bh_thread_own_start(self) ? bh_thread_work(self->state, self->index) : 9U;
}

#if defined(__x86_64__)
#define BH_THREAD_IN_REGISTER "+x"
typedef double bh_thread_register_t;
#elif defined(__aarch64__)
#define BH_THREAD_IN_REGISTER "+w"
typedef double bh_thread_register_t;
#elif defined(__riscv) && __riscv_xlen == 64
#define BH_THREAD_IN_REGISTER "+f"
typedef double bh_thread_register_t;
#else
#define BH_THREAD_IN_REGISTER "+r"
typedef uint32_t bh_thread_register_t;
#endif

/* Two of these share a CPU. Each keeps its own values in floating point registers, where the
 * architecture has them, and makes no system call until the other one had several turns. So
 * the kernel must have switched between them, and must have kept the registers of both. */
static __attribute__((unused)) void bh_thread_register_worker(void *argument) {
    bh_thread_worker_t *self = argument;
    uint32_t *mine = &self->state->turns[self->index];
    const uint32_t *other = &self->state->turns[self->index ^ 1U];
    const bh_thread_register_t first = (bh_thread_register_t)(100U * (self->index + 1U));
    bh_thread_register_t a = first, b = first + 1, c = first + 2, d = first + 3;
    uint32_t seen = 0U;
    for (uint32_t turns = 0U; turns < 4U && seen != UINT32_MAX;) {
        __asm__ volatile("" : BH_THREAD_IN_REGISTER(a), BH_THREAD_IN_REGISTER(b),
                              BH_THREAD_IN_REGISTER(c), BH_THREAD_IN_REGISTER(d));
        (void)__atomic_add_fetch(mine, 1U, __ATOMIC_RELAXED);
        const uint32_t now = __atomic_load_n(other, __ATOMIC_RELAXED);
        if (now != seen) ++turns;
        seen = now;
    }
    __atomic_store_n(mine, UINT32_MAX, __ATOMIC_RELAXED); /* the other need not wait */
    self->failed = a == first && b == first + 1 && c == first + 2 && d == first + 3 ? 0U : 1U;
}

/* Three on one CPU, with rising priority: the first one has a lock, the second one waits for it,
 * and the third one is between them. It computes until the second one had the lock, which can only
 * be if the first one got its priority. */
static __attribute__((unused)) void bh_thread_priority_worker(void *argument) {
    bh_thread_worker_t *self = argument;
    bh_thread_state_t *state = self->state;
    uint32_t *const computes = &state->turns[0], *const done = &state->turns[1];
    if (self->index == 2U) {
        __atomic_store_n(computes, 1U, __ATOMIC_RELEASE);
        while (__atomic_load_n(done, __ATOMIC_ACQUIRE) == 0U) {}
        self->failed = 0U;
        return;
    }
    const uint32_t number = bh_thread_number(state->process_cap);
    long status = 0;
    if (self->index == 0U) {
        __atomic_store_n(&state->holder, number, __ATOMIC_RELEASE);
        while (__atomic_load_n(&state->holder, __ATOMIC_ACQUIRE) == number ||
               __atomic_load_n(computes, __ATOMIC_ACQUIRE) == 0U) bh_share_sleep();
        bh_share_sleep();
    } else {
        const uint32_t word = __atomic_or_fetch(&state->holder, BH_LOCK_WAITERS, __ATOMIC_RELAXED);
        status = bh_thread_wait_lock(state->process_cap, &state->holder, word, BH_SHARE_TICKS);
    }
    if (status == 0 && (__atomic_load_n(&state->holder, __ATOMIC_ACQUIRE) & BH_LOCK_HOLDER) != number)
        status = 1;
    if (status == 0) status = bh_thread_pass_lock(state->process_cap, &state->holder);
    if (self->index == 1U) __atomic_store_n(done, 1U, __ATOMIC_RELEASE);
    self->failed = status == 0 ? 0U : 1U;
}

/* The first thread has left. The others use the kernel, and end one after the other. */
static __attribute__((unused)) void bh_thread_worker_without_first(void *argument) {
    bh_thread_worker_t *self = argument;
    bh_thread_state_t *state = self->state;
    bh_process_objects_t now = {0};
    uint32_t message = 0;
    uint32_t length = 0;
    (void)__atomic_add_fetch(&state->waiting, 1U, __ATOMIC_RELEASE);
    do {
        bh_share_sleep();
        if (!bh_limit_query_objects(state->process_cap, &now)) return;
    } while (now.threads > BH_THREADS);
    self->failed = bh_thread_own_start(self) ? bh_thread_use_kernel(state, self->index) : 9U;
    if (self->index != 0U) return;
    int32_t failed = 0;
    for (uint32_t i = 1U; i < BH_THREADS; ++i) {
        if (bh_thread_join(state->process_cap, state->workers[i].id) != 0) failed = 1;
    }
    for (uint32_t i = 0U; i < BH_THREADS; ++i) failed += (int32_t)state->workers[i].failed;
    (void)bh_share_report(state->program, failed == 0 ? BH_BOOTSTRAP_EVENT_READY
                                                      : BH_BOOTSTRAP_EVENT_FAILED,
                          failed == 0 ? BH_THREAD_MSG_WITHOUT_FIRST : 200 + failed);
    /* The parent has a look at the program before its last thread ends */
    (void)ipc_endpoint_receive(state->program->receive_cap, &message, sizeof(message), &length,
                               BH_SHARE_TICKS, 0);
}

/* One waits for a message, one computes and may end the program, and one waits for a word that
 * nobody wakes, until the program ends */
static __attribute__((unused)) void bh_thread_last_worker(void *argument) {
    const bh_thread_worker_t *self = argument;
    bh_thread_state_t *state = self->state;
    uint32_t message = 0;
    uint32_t length = 0;
    (void)__atomic_add_fetch(&state->waiting, 1U, __ATOMIC_RELEASE);
    for (;;) {
        if (self->index == 0U)
            (void)ipc_endpoint_receive(state->receive, &message, sizeof(message), &length,
                                       BH_SHARE_TICKS, 0);
        if (self->index == 2U)
            (void)bh_thread_wait(state->process_cap, &state->never, 0U, BH_WAIT_FOREVER);
        (void)__atomic_add_fetch(&state->counter, 1U, __ATOMIC_RELAXED);
        if (self->index != 1U) continue;
        const uint32_t end = __atomic_load_n(&state->end, __ATOMIC_ACQUIRE);
        if (end == BH_THREAD_MSG_FAULT) bh_thread_fault_without_registers(state->late); /* no longer mapped */
        if (end == BH_THREAD_MSG_EXIT) bh_process_exit(state->process_cap, BH_THREAD_EXIT_STATUS);
    }
}

/* ---- Their program ---- */

/* The nth CPU after home that runs programs, as a mask */
static inline uint32_t bh_thread_cpu(uint64_t online, uint32_t home, uint32_t n) {
    for (uint32_t i = 1;; ++i) {
        const uint32_t cpu = (home + i) % 32U;
        if ((online & (1ULL << cpu)) != 0U && n-- == 0U) return 1U << cpu;
    }
}

static inline long bh_thread_start_worker(bh_thread_state_t *state, uint32_t index,
                                          bh_thread_function_t function, uint64_t online,
                                          uint32_t home, uint32_t below) {
    bh_thread_worker_t *worker = &state->workers[index];
    worker->state = state;
    worker->index = index;
    worker->failed = 100U;
    uint8_t *stack = (uint8_t *)state + 0x1000U + index * BH_THREAD_STACK;
    const uint32_t priority = BH_PROGRAM_PRIORITY - below;
    long status = bh_thread_run(state->process_cap, function, worker, stack, BH_THREAD_STACK,
                                bh_thread_cpu(online, home, index), priority,
                                &worker->id);
    /* Where CPUs are partitioned, some refuse the thread */
    if (status != 0)
        status = bh_thread_run(state->process_cap, function, worker, stack, BH_THREAD_STACK, 0U,
                               priority, &worker->id);
    return status;
}

static inline int32_t bh_thread_join_all(bh_thread_state_t *state, uint32_t threads, int32_t step) {
    for (uint32_t i = 0; i < threads; ++i) {
        if (bh_thread_join(state->process_cap, state->workers[i].id) != 0) return step;
        if (state->workers[i].failed != 0U) return step + 1;
    }
    return 0;
}

static inline int32_t bh_thread_check_registers(bh_thread_state_t *state, uint64_t online,
                                                uint32_t home) {
    const uint64_t one_cpu = bh_thread_cpu(online, home, 0U);
    for (uint32_t i = 0; i < 2U; ++i) {
        if (bh_thread_start_worker(state, i, bh_thread_register_worker, one_cpu, home, 0U) != 0)
            return 128;
    }
    return bh_thread_join_all(state, 2U, 129);
}

static inline bool bh_thread_reaches(const uint32_t *word, uint32_t value) {
    for (uint32_t tick = 0; tick < 2U * BH_SHARE_TICKS; ++tick) {
        if (__atomic_load_n(word, __ATOMIC_ACQUIRE) == value) return true;
        bh_share_sleep();
    }
    return false;
}

static inline int32_t bh_thread_check_priorities(bh_thread_state_t *state, uint64_t online,
                                                 uint32_t home) {
    const uint64_t one_cpu = bh_thread_cpu(online, home, 0U);
    static const uint8_t below[BH_THREADS] = {2U, 0U, 1U};
    state->turns[0] = state->turns[1] = state->holder = 0U;
    for (uint32_t i = 0; i < BH_THREADS; ++i) {
        if (bh_thread_start_worker(state, i, bh_thread_priority_worker, one_cpu, home, below[i]) != 0)
            return 145;
        /* Until it has the lock. After the third start all may be over, and the lock free again. */
        while (i == 0U && __atomic_load_n(&state->holder, __ATOMIC_ACQUIRE) == 0U) bh_share_sleep();
    }
    return bh_thread_join_all(state, BH_THREADS, 146);
}

static inline bool bh_thread_count_is(uint32_t me, uint32_t threads) {
    bh_process_objects_t now = {0};
    return bh_limit_query_objects(me, &now) && now.threads == threads;
}

/* None of these may start a thread */
static inline bool bh_thread_bad_starts_fail(uint32_t me, bh_thread_state_t *state) {
    const uintptr_t stack = (uintptr_t)state + 0x1000U + BH_THREAD_STACK;
    const bh_thread_request_t good = {.version = BH_THREAD_ABI_VERSION,
        .struct_size = sizeof(good), .entry = (uintptr_t)bh_thread_main, .stack_top = stack};
    for (uint32_t i = 0; i < 7U; ++i) {
        bh_thread_request_t request = good;
        bh_thread_result_t result = {0};
        switch (i) {
        case 0: request.version = 0U; break;
        case 1: request.entry = (uintptr_t)state; break; /* data */
        case 2: request.entry = 0U; break;
        case 3: request.stack_top = stack - 4U; break;
        case 4: request.stack_top = BH_THREAD_STACK_ALIGNMENT; break;
        case 5: request.priority = 31U; break; /* more than the program has */
        default: request.struct_size = 0U; break;
        }
        if (bh_shared_invoke(me, BH_PROCESS_OP_START_THREAD, &request, &result) == 0) return false;
    }
    /* The kernel makes this one and then finds no CPU for it. Its number must not stay. */
    bh_thread_request_t nowhere = good;
    nowhere.cpus = BH_THREAD_NO_CPU;
    bh_thread_result_t result = {0};
    if (bh_shared_invoke(me, BH_PROCESS_OP_START_THREAD, &nowhere, &result) == 0 ||
        result.thread_id != 0U) return false;
    return bh_shared_invoke(me, BH_PROCESS_OP_START_THREAD, &good, 0) != 0 &&
           bh_shared_invoke(state->send, BH_PROCESS_OP_START_THREAD, &good, &result) != 0 &&
           bh_thread_count_is(me, 1U);
}

/* All threads from their start to their end */
static inline int32_t bh_thread_round(bh_thread_state_t *state, uint64_t online, uint32_t home) {
    const uint32_t me = state->process_cap;
    bh_private_memory_t late = {0};
    state->calls = state->waiting = state->received = state->written = 0U;
    state->locked = state->go = state->turn = 0U;
    state->late = 0;
    for (uint32_t i = 0; i < BH_THREADS; ++i) {
        if (bh_thread_start_worker(state, i, bh_thread_worker, online, home, 0U) != 0) return 111;
    }
    if (!bh_thread_count_is(me, BH_THREADS + 1U)) return 112;
    if (bh_thread_start_worker(state, BH_THREADS, bh_thread_worker, online, home, 0U) == 0) return 113;

    if (!bh_thread_reaches(&state->waiting, BH_THREADS)) return 114;
    if (state->calls != BH_THREADS * BH_THREAD_CALLS || state->locked != state->calls ||
        state->lock.state != 0U || state->turn != BH_THREADS * BH_THREAD_TURNS) return 115;
    uint32_t sum = 0;
    for (uint32_t i = 1; i <= BH_THREADS; ++i) {
        const uint32_t message = 1U << (4U * i);
        sum += message;
        if (ipc_endpoint_send(state->send, &message, sizeof(message), BH_SHARE_TICKS, 0, 0) != 0)
            return 116;
    }
    if (!bh_thread_reaches(&state->received, sum)) return 117;

    if (bh_private_reserve(me, BH_THREAD_LATE_ADDRESS, BH_THREAD_LENGTH, BH_SHARE_RW, &late) != 0)
        return 118;
    __atomic_store_n(&state->late, (uint32_t *)late.address, __ATOMIC_RELEASE);
    __atomic_store_n(&state->go, 1U, __ATOMIC_RELEASE);
    if (bh_thread_wake(me, &state->go, UINT32_MAX) != 0) return 119;
    if (!bh_thread_reaches(&state->written, BH_THREADS)) return 119;
    for (uint32_t i = 0; i < BH_THREADS; ++i) {
        if (bh_thread_join(me, state->workers[i].id) != 0 ||
            !bh_thread_has_ended(me, state->workers[i].id)) return 120;
        if (state->workers[i].failed != 0U) return 130 + (int32_t)state->workers[i].failed;
        if (state->late[i] != bh_thread_word(i)) return 121;
    }
    if (!bh_thread_count_is(me, 1U)) return 122;
    return bh_private_release(me, &late) == 0 ? 0 : 123;
}

/* Returns the step that failed, or 0. The program is to end with that */
static inline int32_t bh_thread_run_child(const bh_share_child_t *self, uint64_t online,
                                          uint32_t home) {
    const uint32_t me = self->process_cap;
    bh_private_memory_t memory = {0};
    bh_process_memory_t first = {0};
    bh_process_memory_t now = {0};
    bh_process_objects_t objects = {0};
    uint32_t end = 0;
    uint32_t length = 0;
    uint32_t none = 0;

    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, 0)) return 101;
    if (ipc_endpoint_receive(self->receive_cap, &end, sizeof(end), &length, BH_SHARE_TICKS,
                             &none) != 0 || length != sizeof(end)) return 102;
    if (!bh_limit_query_objects(me, &objects) || objects.threads != 1U ||
        objects.thread_limit != BH_THREADS + 1U) return 103;
    if (bh_private_reserve(me, BH_THREAD_ADDRESS, BH_THREAD_LENGTH, BH_SHARE_RW, &memory) != 0)
        return 104;
    bh_thread_state_t *state = memory.address;
    state->process_cap = me;
    if (ipc_endpoint_create(&state->send, &state->receive) != 0) return 105;
    if (!bh_thread_bad_starts_fail(me, state)) return 106;
    /* A wait ends without being woken only for these reasons */
    if (bh_thread_wait(me, &state->never, 1U, BH_WAIT_FOREVER) != BH_ERR_TRY_AGAIN ||
        bh_thread_wait(me, &state->never, 0U, 2U) != BH_ERR_TIMEOUT ||
        bh_thread_wait(me, (const uint32_t *)((uintptr_t)&state->never + 1U), 0U, 2U) == 0 ||
        bh_thread_wait(me, (const uint32_t *)0x1000U, 0U, 2U) == 0) return 109;
    const bh_thread_worker_t *const first_thread = &state->workers[BH_THREADS];
    if (!bh_thread_own_start(first_thread)) return 110;

    const int32_t registers = bh_thread_check_registers(state, online, home);
    if (registers != 0) return registers;
    const int32_t priorities = bh_thread_check_priorities(state, online, home);
    if (priorities != 0) return priorities;

    for (uint32_t round = 0; round < BH_THREAD_ROUNDS; ++round) {
        const int32_t step = bh_thread_round(state, online, home);
        if (step != 0) return step;
        if (!bh_limit_query(me, &now)) return 107;
        if (round == 0U) first = now; /* now the page tables are there */
        if (now.used != first.used) return 108;
    }

    state->waiting = 0U;
    /* This thread's stack may be gone when they read it */
    bh_share_child_t *const program = (bh_share_child_t *)(state + 1);
    *program = *self;
    state->program = program;
    for (uint32_t i = 0; i < BH_THREADS; ++i) {
        if (bh_thread_start_worker(state, i, end == BH_THREAD_MSG_LEAVE
                                                 ? bh_thread_worker_without_first
                                                 : bh_thread_last_worker, online, home, 0U) != 0) return 124;
    }
    if (!bh_thread_reaches(&state->waiting, BH_THREADS)) return 125;
    if (!bh_thread_own_is(first_thread)) return 110; /* the others have their own */
    if (!bh_share_report(self, BH_BOOTSTRAP_EVENT_READY, BH_THREAD_MSG_ENDING)) return 126;
    if (end == BH_THREAD_MSG_RETURN) return 0;
    if (end == BH_THREAD_MSG_LEAVE) bh_thread_exit(BH_THREAD_LEAVE_STATUS);
    __atomic_store_n(&state->end, end, __ATOMIC_RELEASE);
    for (uint32_t tick = 0; tick < BH_SHARE_TICKS; ++tick) bh_share_sleep();
    return 127;
}

/* ---- The program that starts it ---- */

static inline bool bh_thread_ended(const bh_share_parent_t *p, bh_process_exit_t *out) {
    return bh_shared_invoke(p->process_cap, BH_PROCESS_OP_QUERY_EXIT, 0, out) == 0 &&
           out->version == BH_PROCESS_EXIT_ABI_VERSION && out->struct_size == sizeof(*out);
}

/* Waits until the kernel says that the program has ended. It may have ended before that. */
static inline int32_t bh_thread_wait_for_exit(const bh_share_parent_t *p, bh_process_exit_t *out) {
    const void *const endpoint = (const void *)(uintptr_t)p->event_cap;
    uint8_t message[BHARAT_IPC_ENDPOINT_PAYLOAD_MAX];
    uint32_t length = 0U;

    /* Only an endpoint from which the caller receives */
    if (bh_shared_invoke(p->process_cap, BH_PROCESS_OP_NOTIFY_EXIT,
                         (const void *)(uintptr_t)p->send_cap, 0) == 0) return 78;
    if (bh_shared_invoke(p->process_cap, BH_PROCESS_OP_NOTIFY_EXIT, endpoint, 0) != 0) return 79;
    if (ipc_endpoint_receive(p->event_cap, message, sizeof(message), &length, BH_SHARE_TICKS, 0) !=
        BH_ERR_INTERRUPTED) return 88;
    if (!bh_thread_ended(p, out)) return 94;
    if (out->reason == BH_PROCESS_RUNS) return 80;
    /* Once, and again for whoever asks later */
    const long nothing = ipc_endpoint_receive(p->event_cap, message, sizeof(message), &length, 1U, 0);
    if (nothing != BH_ERR_TRY_AGAIN && nothing != BH_ERR_TIMEOUT) return 76;
    if (bh_shared_invoke(p->process_cap, BH_PROCESS_OP_NOTIFY_EXIT, endpoint, 0) != 0 ||
        ipc_endpoint_receive(p->event_cap, message, sizeof(message), &length, 1U, 0) !=
            BH_ERR_INTERRUPTED) return 77;
    return 0;
}

/* Returns 0, or the step that failed. The caller then reaps the other program, which the
 * kernel allows only after all its threads have ended. */
static inline int32_t bh_thread_run_parent(const bh_share_parent_t *p) {
    static uint32_t count;
    const uint32_t end = BH_THREAD_MSG_LEAVE + count++ % BH_THREAD_WAYS_TO_END;
    bh_process_exit_t ended = {0};
    bh_process_objects_t objects = {0};
    bh_process_image_result_t info = {0};

    if (!bh_share_child_says(p, 0U)) return 81;
    if (!bh_limit_query_objects(p->process_cap, &objects) || objects.threads != 1U ||
        objects.thread_limit > 64U) return 82;
    if (!bh_limit_set_objects(p->process_cap, objects.endpoint_limit, objects.process_limit,
                              BH_THREADS + 1U)) return 83;
    /* Nobody but the program itself may start threads in it */
    const bh_thread_request_t request = {.version = BH_THREAD_ABI_VERSION,
        .struct_size = sizeof(request), .entry = (uintptr_t)bh_thread_main,
        .stack_top = BH_THREAD_ADDRESS};
    bh_thread_result_t result = {0};
    if (bh_shared_invoke(p->process_cap, BH_PROCESS_OP_START_THREAD, &request, &result) == 0 ||
        bh_shared_invoke(p->process_cap, BH_PROCESS_OP_EXIT, 0, 0) == 0) return 84;
    if (!bh_thread_ended(p, &ended) || ended.reason != BH_PROCESS_RUNS || ended.threads == 0U)
        return 89;
    if (!bh_share_tell(p, end, 0U)) return 85;
    /* While it starts its threads: they can still go everywhere */
    if (bh_shared_invoke(p->process_cap, BH_PROCESS_OP_PLACE,
                         (const void *)(uintptr_t)(uint32_t)p->online,
                         (void *)(uintptr_t)BH_PROGRAM_PRIORITY) != 0) return 86;
    if (!bh_share_child_says(p, BH_THREAD_MSG_ENDING)) return 87;
    if (end == BH_THREAD_MSG_LEAVE) {
        if (!bh_share_child_says(p, BH_THREAD_MSG_WITHOUT_FIRST)) return 90;
        if (!bh_thread_ended(p, &ended) || ended.reason != BH_PROCESS_RUNS || ended.threads != 1U ||
            bh_shared_invoke(p->process_cap, BH_PROCESS_OP_QUERY, 0, &info) != 0 ||
            info.thread_id == 0U || info.entry_point == 0U ||
            bh_shared_invoke(p->process_cap, BH_PROCESS_OP_REAP, 0, 0) == 0) return 91;
        if (!bh_share_tell(p, end, 0U)) return 92;
    }
    if (end == BH_THREAD_MSG_STAY &&
        bh_shared_invoke(p->process_cap, BH_PROCESS_OP_TERMINATE, 0, 0) != 0) return 93;
    const int32_t waited = bh_thread_wait_for_exit(p, &ended);
    if (waited != 0) return waited;
    if (ended.threads != 0U ||
        bh_shared_invoke(p->process_cap, BH_PROCESS_OP_QUERY, 0, &info) == 0) return 95;
    switch (end) {
    case BH_THREAD_MSG_LEAVE:
        return ended.reason == BH_PROCESS_EXITED && ended.status == BH_THREAD_LEAVE_STATUS ? 0 : 96;
    case BH_THREAD_MSG_FAULT: return ended.reason == BH_PROCESS_FAULTED ? 0 : 97;
    case BH_THREAD_MSG_EXIT:
        return ended.reason == BH_PROCESS_EXITED && ended.status == BH_THREAD_EXIT_STATUS ? 0 : 98;
    case BH_THREAD_MSG_RETURN:
        return ended.reason == BH_PROCESS_EXITED && ended.status == 0 ? 0 : 99;
    default: return ended.reason == BH_PROCESS_TERMINATED ? 0 : 100;
    }
}

#endif
