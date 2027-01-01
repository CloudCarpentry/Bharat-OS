#include <stdbool.h>
#include <bharat/thread.h>
#include "thread_backend.h"

/* ---- Threads ---- */

enum { PLACE_FREE = 0u, PLACE_TAKEN, PLACE_JOINED };

typedef struct {
    uint32_t state;
    uint32_t use;   /* counted on, so that an old handle names nothing */
    uint32_t ended; /* the thread touches nothing here after it sets this and wakes the word */
    bh_thread_entry_t entry;
    void *context;
} thread_place_t;

static thread_place_t g_places[BH_THREAD_BACKEND_THREADS];
static _Thread_local thread_place_t *g_self; /* NULL in the first thread */

static bh_status_t status_of(int backend) {
    switch (backend) {
    case BH_THREAD_BACKEND_OK: return BH_OK;
    case BH_THREAD_BACKEND_TIMEOUT: return BH_ERR_TIMEOUT;
    case BH_THREAD_BACKEND_NO_MEMORY: return BH_ERR_NO_MEMORY;
    case BH_THREAD_BACKEND_DENIED: return BH_ERR_ACCESS_DENIED;
    case BH_THREAD_BACKEND_NOT_AVAILABLE: return BH_ERR_UNSUPPORTED;
    case BH_THREAD_BACKEND_CIRCLE: return BH_ERR_BUSY;
    case BH_THREAD_BACKEND_ABANDONED: return BH_ERR_BAD_STATE;
    default: return BH_ERR_IO;
    }
}

static bh_handle_t handle_of(uint32_t place) {
    return (__atomic_load_n(&g_places[place].use, __ATOMIC_RELAXED) << 8) | (place + 1u);
}

/* What is left of the time, for a wait that may have to be repeated */
static uint64_t deadline_after(uint64_t timeout_ns) {
    const uint64_t now = timeout_ns == BH_TIMEOUT_INFINITE ? 0u : bh_thread_backend_now_ns();
    return timeout_ns > UINT64_MAX - now ? BH_TIMEOUT_INFINITE : now + timeout_ns;
}

static uint64_t time_until(uint64_t deadline) {
    if (deadline == BH_TIMEOUT_INFINITE) return BH_THREAD_BACKEND_FOREVER;
    const uint64_t now = bh_thread_backend_now_ns();
    return now < deadline ? deadline - now : 0u;
}

void bh_thread_exit(void) {
    if (g_self) {
        uint32_t *ended = &g_self->ended;
        __atomic_store_n(ended, 1u, __ATOMIC_RELEASE);
        (void)bh_thread_backend_wake(ended, UINT32_MAX);
    }
    bh_thread_backend_exit();
}

static void thread_main(void *argument) {
    g_self = argument;
    g_self->entry(g_self->context);
    bh_thread_exit();
}

bh_status_t bh_thread_create(bh_thread_entry_t entry, void *context,
                             const bh_thread_options_t *options, bh_handle_t *thread) {
    if (!entry || !thread) return BH_ERR_INVALID_ARGUMENT;
    if (options && (options->struct_size != sizeof(*options) || options->flags != 0u ||
                    options->reserved != 0u)) return BH_ERR_INVALID_ARGUMENT;
    const size_t stack_size = options ? options->stack_size : 0u;
    for (uint32_t i = 0u; i < BH_THREAD_BACKEND_THREADS; ++i) {
        thread_place_t *place = &g_places[i];
        uint32_t state = PLACE_FREE;
        if (!__atomic_compare_exchange_n(&place->state, &state, PLACE_JOINED, 0, __ATOMIC_ACQUIRE,
                                         __ATOMIC_RELAXED)) continue;
        (void)__atomic_add_fetch(&place->use, 1u, __ATOMIC_RELAXED);
        place->ended = 0u;
        place->entry = entry;
        place->context = context;
        *thread = handle_of(i);
        const int started = bh_thread_backend_start(i, thread_main, place, stack_size);
        if (started != BH_THREAD_BACKEND_OK) *thread = 0u;
        __atomic_store_n(&place->state, started == BH_THREAD_BACKEND_OK ? PLACE_TAKEN : PLACE_FREE,
                         __ATOMIC_RELEASE);
        return status_of(started);
    }
    return BH_ERR_BUSY;
}

bh_status_t bh_thread_join(bh_handle_t thread, uint64_t timeout_ns) {
    const uint32_t i = (thread & 0xffu) - 1u;
    if (i >= BH_THREAD_BACKEND_THREADS) return BH_ERR_INVALID_ARGUMENT;
    thread_place_t *place = &g_places[i];
    if (place == g_self) return BH_ERR_INVALID_ARGUMENT;
    uint32_t state = PLACE_TAKEN;
    if (!__atomic_compare_exchange_n(&place->state, &state, PLACE_JOINED, 0, __ATOMIC_ACQUIRE,
                                     __ATOMIC_RELAXED))
        return state == PLACE_FREE || handle_of(i) != thread ? BH_ERR_NOT_FOUND : BH_ERR_BUSY;

    const uint64_t deadline = deadline_after(timeout_ns);
    int waited = handle_of(i) == thread ? BH_THREAD_BACKEND_OK : BH_THREAD_BACKEND_FAILED;
    bh_status_t status = waited == BH_THREAD_BACKEND_OK ? BH_OK : BH_ERR_NOT_FOUND;
    while (status == BH_OK && __atomic_load_n(&place->ended, __ATOMIC_ACQUIRE) == 0u) {
        const uint64_t left = time_until(deadline);
        waited = left == 0u ? BH_THREAD_BACKEND_TIMEOUT
                            : bh_thread_backend_wait(&place->ended, 0u, left);
        if (waited != BH_THREAD_BACKEND_TIMEOUT || time_until(deadline) == 0u)
            status = status_of(waited);
    }
    if (status == BH_ERR_TIMEOUT && __atomic_load_n(&place->ended, __ATOMIC_ACQUIRE) != 0u)
        status = BH_OK;
    if (status == BH_OK) status = status_of(bh_thread_backend_join(i));
    __atomic_store_n(&place->state, status == BH_OK ? PLACE_FREE : PLACE_TAKEN, __ATOMIC_RELEASE);
    return status;
}

/* ---- Mutex ---- */

enum { MUTEX_FREE = 0u, MUTEX_TAKEN, MUTEX_AWAITED /* taken, and others may wait */ };

bh_status_t bh_mutex_try_lock(bh_mutex_t *mutex) {
    if (!mutex) return BH_ERR_INVALID_ARGUMENT;
    uint32_t state = MUTEX_FREE;
    return __atomic_compare_exchange_n(&mutex->state, &state, MUTEX_TAKEN, 0, __ATOMIC_ACQUIRE,
                                       __ATOMIC_RELAXED) ? BH_OK : BH_ERR_BUSY;
}

/* Also for a thread that waited: it cannot know whether others still do */
static bh_status_t lock_awaited(bh_mutex_t *mutex) {
    while (__atomic_exchange_n(&mutex->state, MUTEX_AWAITED, __ATOMIC_ACQUIRE) != MUTEX_FREE) {
        const int waited = bh_thread_backend_wait(&mutex->state, MUTEX_AWAITED,
                                                  BH_THREAD_BACKEND_FOREVER);
        if (waited != BH_THREAD_BACKEND_OK) return status_of(waited);
    }
    return BH_OK;
}

bh_status_t bh_mutex_lock(bh_mutex_t *mutex) {
    const bh_status_t status = bh_mutex_try_lock(mutex);
    return status == BH_ERR_BUSY ? lock_awaited(mutex) : status;
}

bh_status_t bh_mutex_unlock(bh_mutex_t *mutex) {
    if (!mutex) return BH_ERR_INVALID_ARGUMENT;
    const uint32_t state = __atomic_exchange_n(&mutex->state, MUTEX_FREE, __ATOMIC_RELEASE);
    if (state == MUTEX_FREE) return BH_ERR_BAD_STATE;
    return state == MUTEX_AWAITED ? status_of(bh_thread_backend_wake(&mutex->state, 1u)) : BH_OK;
}

/* ---- Mutex with priority inheritance ---- */

static _Thread_local uint32_t g_number;

static uint32_t own_number(void) {
    if (g_number == 0u) g_number = bh_thread_backend_number();
    return g_number;
}

/* Returns whether the caller has the lock now, and else what is in the word */
static bool rt_take(bh_rt_mutex_t *mutex, uint32_t *state) {
    *state = 0u;
    return __atomic_compare_exchange_n(&mutex->state, state, own_number(), 0, __ATOMIC_ACQUIRE,
                                       __ATOMIC_RELAXED);
}

bh_status_t bh_rt_mutex_try_lock(bh_rt_mutex_t *mutex) {
    uint32_t state;
    if (!mutex) return BH_ERR_INVALID_ARGUMENT;
    if (own_number() == 0u) return BH_ERR_UNSUPPORTED;
    return rt_take(mutex, &state) ? BH_OK : BH_ERR_BUSY;
}

bh_status_t bh_rt_mutex_lock(bh_rt_mutex_t *mutex, uint64_t timeout_ns) {
    uint32_t state;
    bh_status_t status = bh_rt_mutex_try_lock(mutex);
    if (status != BH_ERR_BUSY) return status;
    const uint64_t deadline = deadline_after(timeout_ns);
    while (!rt_take(mutex, &state)) {
        if ((state & BH_THREAD_BACKEND_HOLDER) == own_number()) return BH_ERR_BUSY;
        const uint64_t left = time_until(deadline);
        if (left == 0u) return BH_ERR_TIMEOUT;
        /* So that the holder calls the kernel when it unlocks */
        const uint32_t awaited = state | BH_THREAD_BACKEND_WAITERS;
        if (state != awaited &&
            !__atomic_compare_exchange_n(&mutex->state, &state, awaited, 0, __ATOMIC_RELAXED,
                                         __ATOMIC_RELAXED)) continue;
        const int waited = bh_thread_backend_lock(&mutex->state, awaited, left);
        if (waited == BH_THREAD_BACKEND_OK) break;
        if (waited != BH_THREAD_BACKEND_AGAIN && waited != BH_THREAD_BACKEND_TIMEOUT)
            return status_of(waited);
    }
    __atomic_thread_fence(__ATOMIC_ACQUIRE); /* the system may have put the number there */
    return BH_OK;
}

bh_status_t bh_rt_mutex_unlock(bh_rt_mutex_t *mutex) {
    if (!mutex) return BH_ERR_INVALID_ARGUMENT;
    const uint32_t number = own_number();
    uint32_t state = number;
    if (number == 0u) return BH_ERR_UNSUPPORTED;
    if (__atomic_compare_exchange_n(&mutex->state, &state, 0u, 0, __ATOMIC_RELEASE,
                                    __ATOMIC_RELAXED)) return BH_OK;
    if ((state & BH_THREAD_BACKEND_HOLDER) != number) return BH_ERR_BAD_STATE;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    return status_of(bh_thread_backend_unlock(&mutex->state));
}

/* ---- Condition ---- */

bh_status_t bh_condition_wait(bh_condition_t *condition, bh_mutex_t *mutex, uint64_t timeout_ns) {
    if (!condition || !mutex) return BH_ERR_INVALID_ARGUMENT;
    const uint64_t deadline = deadline_after(timeout_ns);
    /* Before the mutex is free, so that whoever changes something next sees this thread */
    (void)__atomic_add_fetch(&condition->waiting, 1u, __ATOMIC_SEQ_CST);
    const uint32_t sequence = __atomic_load_n(&condition->sequence, __ATOMIC_SEQ_CST);
    bh_status_t status = bh_mutex_unlock(mutex);
    const bool had_mutex = status != BH_ERR_BAD_STATE;
    while (status == BH_OK && __atomic_load_n(&condition->sequence, __ATOMIC_SEQ_CST) == sequence) {
        const uint64_t left = time_until(deadline);
        const int waited = left == 0u ? BH_THREAD_BACKEND_TIMEOUT
                                      : bh_thread_backend_wait(&condition->sequence, sequence, left);
        if (waited == BH_THREAD_BACKEND_OK) break;
        if (waited != BH_THREAD_BACKEND_TIMEOUT || time_until(deadline) == 0u)
            status = status_of(waited);
    }
    (void)__atomic_sub_fetch(&condition->waiting, 1u, __ATOMIC_SEQ_CST);
    if (!had_mutex) return status;
    const bh_status_t locked = lock_awaited(mutex);
    return locked != BH_OK ? locked : status;
}

static bh_status_t condition_wake(bh_condition_t *condition, uint32_t threads) {
    if (!condition) return BH_ERR_INVALID_ARGUMENT;
    (void)__atomic_add_fetch(&condition->sequence, 1u, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&condition->waiting, __ATOMIC_SEQ_CST) == 0u) return BH_OK;
    return status_of(bh_thread_backend_wake(&condition->sequence, threads));
}

bh_status_t bh_condition_signal(bh_condition_t *condition) { return condition_wake(condition, 1u); }
bh_status_t bh_condition_broadcast(bh_condition_t *condition) {
    return condition_wake(condition, UINT32_MAX);
}
