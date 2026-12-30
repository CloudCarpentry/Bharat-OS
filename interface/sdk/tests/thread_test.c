#include <bharat/os.h>
#include <bharat/thread.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define MS UINT64_C(1000000)

static bh_mutex_t g_mutex = BH_MUTEX_INIT;
static bh_condition_t g_changed = BH_CONDITION_INIT;
static uint32_t g_open;
static uint32_t g_waiting;

static void wait_until_open(void *context) {
    (void)context;
    CHECK(bh_mutex_lock(&g_mutex) == BH_OK);
    g_waiting++;
    CHECK(bh_condition_broadcast(&g_changed) == BH_OK);
    while (!g_open) CHECK(bh_condition_wait(&g_changed, &g_mutex, BH_TIMEOUT_INFINITE) == BH_OK);
    g_waiting--;
    CHECK(bh_mutex_unlock(&g_mutex) == BH_OK);
    bh_thread_exit();
}

static void set_open(uint32_t open) {
    CHECK(bh_mutex_lock(&g_mutex) == BH_OK);
    g_open = open;
    CHECK(bh_condition_broadcast(&g_changed) == BH_OK);
    CHECK(bh_mutex_unlock(&g_mutex) == BH_OK);
}

static void test_bad_requests(void) {
    bh_handle_t thread = 0u;
    bh_thread_options_t options = {.struct_size = sizeof(options)};
    CHECK(bh_thread_create(NULL, NULL, NULL, &thread) == BH_ERR_INVALID_ARGUMENT);
    CHECK(bh_thread_create(wait_until_open, NULL, NULL, NULL) == BH_ERR_INVALID_ARGUMENT);
    options.flags = 1u;
    CHECK(bh_thread_create(wait_until_open, NULL, &options, &thread) == BH_ERR_INVALID_ARGUMENT);
    options = (bh_thread_options_t){.struct_size = sizeof(options) - 1u};
    CHECK(bh_thread_create(wait_until_open, NULL, &options, &thread) == BH_ERR_INVALID_ARGUMENT);
    CHECK(bh_thread_join(0u, 0u) == BH_ERR_INVALID_ARGUMENT);
    CHECK(bh_thread_join(5u, 0u) == BH_ERR_NOT_FOUND);
    CHECK(bh_mutex_lock(NULL) == BH_ERR_INVALID_ARGUMENT);
    CHECK(bh_mutex_unlock(&g_mutex) == BH_ERR_BAD_STATE);
    CHECK(bh_condition_wait(&g_changed, &g_mutex, 0u) == BH_ERR_BAD_STATE);
    CHECK(g_changed.waiting == 0u && g_mutex.state == 0u);
}

static void test_timeouts(void) {
    bh_handle_t thread = 0u;
    uint64_t before = 0u, after = 0u;
    g_open = 0u;
    CHECK(bh_thread_create(wait_until_open, NULL, NULL, &thread) == BH_OK);
    CHECK(bh_thread_join(thread, 0u) == BH_ERR_TIMEOUT);
    CHECK(bh_time_now(&before) == BH_OK);
    CHECK(bh_thread_join(thread, 20u * MS) == BH_ERR_TIMEOUT);
    CHECK(bh_time_now(&after) == BH_OK && after - before >= 20u * MS);

    CHECK(bh_mutex_lock(&g_mutex) == BH_OK);
    CHECK(bh_mutex_try_lock(&g_mutex) == BH_ERR_BUSY);
    while (g_waiting == 0u) CHECK(bh_condition_wait(&g_changed, &g_mutex, BH_TIMEOUT_INFINITE) == BH_OK);
    bh_condition_t nobody = BH_CONDITION_INIT;
    bh_status_t status;
    CHECK(bh_time_now(&before) == BH_OK);
    while ((status = bh_condition_wait(&nobody, &g_mutex, 20u * MS)) == BH_OK) {}
    CHECK(status == BH_ERR_TIMEOUT && bh_time_now(&after) == BH_OK && after - before >= 20u * MS);
    CHECK(bh_mutex_try_lock(&g_mutex) == BH_ERR_BUSY); /* it has the mutex again */
    CHECK(bh_mutex_unlock(&g_mutex) == BH_OK);

    set_open(1u);
    CHECK(bh_thread_join(thread, BH_TIMEOUT_INFINITE) == BH_OK);
    CHECK(bh_thread_join(thread, 0u) == BH_ERR_NOT_FOUND);
}

static void test_as_many_as_there_are_places(void) {
    enum { MOST = 64 };
    bh_handle_t threads[MOST];
    bh_handle_t old = 0u;
    for (uint32_t round = 0u; round < 20u; ++round) {
        uint32_t count = 0u;
        bh_status_t status = BH_OK;
        g_open = 0u;
        while (count < MOST &&
               (status = bh_thread_create(wait_until_open, NULL, NULL, &threads[count])) == BH_OK) ++count;
        CHECK(status == BH_ERR_BUSY && count >= 8u && count < MOST);
        CHECK(old == 0u || (old != threads[0] && bh_thread_join(old, 0u) == BH_ERR_NOT_FOUND));
        old = threads[0];
        set_open(1u);
        while (count > 0u) CHECK(bh_thread_join(threads[--count], BH_TIMEOUT_INFINITE) == BH_OK);
        CHECK(g_waiting == 0u);
    }
}

/* Two sides that hand a number to each other. A lost signal would stop them forever. */
static uint32_t g_number;
static bh_condition_t g_odd = BH_CONDITION_INIT, g_even = BH_CONDITION_INIT;
#define TURNS 2000u

static void take_odd(void *context) {
    (void)context;
    CHECK(bh_mutex_lock(&g_mutex) == BH_OK);
    while (g_number < TURNS) {
        while (g_number % 2u == 0u && g_number < TURNS)
            CHECK(bh_condition_wait(&g_odd, &g_mutex, BH_TIMEOUT_INFINITE) == BH_OK);
        g_number++;
        CHECK(bh_condition_signal(&g_even) == BH_OK);
    }
    CHECK(bh_mutex_unlock(&g_mutex) == BH_OK);
}

static void test_signals(void) {
    bh_handle_t thread = 0u;
    g_number = 0u;
    CHECK(bh_thread_create(take_odd, NULL, NULL, &thread) == BH_OK);
    CHECK(bh_mutex_lock(&g_mutex) == BH_OK);
    while (g_number < TURNS) {
        g_number++;
        CHECK(bh_condition_signal(&g_odd) == BH_OK);
        while (g_number % 2u != 0u && g_number < TURNS)
            CHECK(bh_condition_wait(&g_even, &g_mutex, BH_TIMEOUT_INFINITE) == BH_OK);
    }
    CHECK(bh_mutex_unlock(&g_mutex) == BH_OK);
    CHECK(bh_thread_join(thread, BH_TIMEOUT_INFINITE) == BH_OK);
}

/* A lock that knows its holder */
static bh_rt_mutex_t g_rt = BH_RT_MUTEX_INIT;
static uint32_t g_counter;

static void count_with_lock(void *context) {
    for (uint32_t i = 0u; i < 20000u; ++i) {
        CHECK(bh_rt_mutex_lock(&g_rt, BH_TIMEOUT_INFINITE) == BH_OK);
        g_counter++;
        CHECK(bh_rt_mutex_unlock(&g_rt) == BH_OK);
    }
    (void)context;
}

static void find_it_taken(void *context) {
    uint64_t before = 0u, after = 0u;
    (void)context;
    CHECK(bh_rt_mutex_try_lock(&g_rt) == BH_ERR_BUSY);
    CHECK(bh_rt_mutex_unlock(&g_rt) == BH_ERR_BAD_STATE);
    CHECK(bh_rt_mutex_lock(&g_rt, 0u) == BH_ERR_TIMEOUT);
    CHECK(bh_time_now(&before) == BH_OK);
    CHECK(bh_rt_mutex_lock(&g_rt, 20u * MS) == BH_ERR_TIMEOUT);
    CHECK(bh_time_now(&after) == BH_OK && after - before >= 20u * MS);
}

static void test_rt_mutex(void) {
    bh_handle_t threads[4];
    CHECK(bh_rt_mutex_lock(NULL, 0u) == BH_ERR_INVALID_ARGUMENT);
    CHECK(bh_rt_mutex_unlock(NULL) == BH_ERR_INVALID_ARGUMENT);
    CHECK(bh_rt_mutex_unlock(&g_rt) == BH_ERR_BAD_STATE);
    CHECK(bh_rt_mutex_lock(&g_rt, BH_TIMEOUT_INFINITE) == BH_OK);
    CHECK(bh_rt_mutex_lock(&g_rt, BH_TIMEOUT_INFINITE) == BH_ERR_BUSY);
    CHECK(bh_thread_create(find_it_taken, NULL, NULL, &threads[0]) == BH_OK);
    CHECK(bh_thread_join(threads[0], BH_TIMEOUT_INFINITE) == BH_OK);
    CHECK(bh_rt_mutex_unlock(&g_rt) == BH_OK && g_rt.state == 0u);

    for (uint32_t i = 0u; i < 4u; ++i)
        CHECK(bh_thread_create(count_with_lock, NULL, NULL, &threads[i]) == BH_OK);
    for (uint32_t i = 0u; i < 4u; ++i)
        CHECK(bh_thread_join(threads[i], BH_TIMEOUT_INFINITE) == BH_OK);
    CHECK(g_counter == 80000u && g_rt.state == 0u);
}

int main(void) {
    test_bad_requests();
    test_timeouts();
    test_as_many_as_there_are_places();
    test_signals();
    test_rt_mutex();
    puts("SDK threads: OK");
    return 0;
}
