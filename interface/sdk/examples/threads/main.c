#include <bharat/thread.h>

/* Three threads count together. The first thread waits until all are ready, lets them start at
 * the same moment, and waits for their end. Returns 0, or the step that went wrong. */

#define WORKERS 3u
#define ROUNDS 200u

static bh_mutex_t g_mutex = BH_MUTEX_INIT;
static bh_condition_t g_changed = BH_CONDITION_INIT;
static uint32_t g_ready;
static uint32_t g_go;
static uint32_t g_total;
static _Thread_local uint32_t g_mine = 1000u; /* each thread has its own */

static void worker(void *context) {
    uint32_t *result = context;
    bh_mutex_lock(&g_mutex);
    g_ready++;
    bh_condition_broadcast(&g_changed);
    while (!g_go) bh_condition_wait(&g_changed, &g_mutex, BH_TIMEOUT_INFINITE);
    bh_mutex_unlock(&g_mutex);

    for (uint32_t i = 0u; i < ROUNDS; ++i) {
        bh_mutex_lock(&g_mutex);
        g_total++;
        bh_mutex_unlock(&g_mutex);
        g_mine++;
    }
    *result = g_mine;
}

int main(void) {
    bh_handle_t threads[WORKERS];
    uint32_t results[WORKERS] = {0u};
    g_ready = g_go = g_total = 0u;
    for (uint32_t i = 0u; i < WORKERS; ++i)
        if (bh_thread_create(worker, &results[i], NULL, &threads[i]) != BH_OK) return 1;

    bh_mutex_lock(&g_mutex);
    while (g_ready < WORKERS) bh_condition_wait(&g_changed, &g_mutex, BH_TIMEOUT_INFINITE);
    g_go = 1u;
    bh_condition_broadcast(&g_changed);
    bh_mutex_unlock(&g_mutex);

    for (uint32_t i = 0u; i < WORKERS; ++i)
        if (bh_thread_join(threads[i], BH_TIMEOUT_INFINITE) != BH_OK) return 2;
    for (uint32_t i = 0u; i < WORKERS; ++i)
        if (results[i] != 1000u + ROUNDS) return 3;
    if (g_mine != 1000u) return 4;
    return g_total == WORKERS * ROUNDS ? 0 : 5;
}
