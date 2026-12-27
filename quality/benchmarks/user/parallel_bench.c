#include <bharat/thread.h>
#include <compute_check.h>
#include "parallel_bench.h"

/* Uses the public interface for threads, and so places none of them itself: what this measures
 * is also how soon the kernel spreads them over the CPUs. */

#define PARTS 48U /* 1, 2, 3 and 4 threads can share them equally */

static uint32_t g_parts_each;
static uint32_t g_wrong;

/* An emulator is slower where a loop crosses a page */
static __attribute__((aligned(1024))) void work(void *context) {
    const uint64_t expected = *(const uint64_t *)context;
    for (uint32_t i = 0U; i < g_parts_each; ++i)
        if (bh_compute_checksum() != expected) __atomic_store_n(&g_wrong, 1U, __ATOMIC_RELAXED);
}

bool bench_compute_with_threads(uint32_t threads) {
    static uint64_t expected;
    bh_handle_t handles[BENCH_PARALLEL_MAX];
    if (threads == 0U || threads > BENCH_PARALLEL_MAX) return false;
    if (expected == 0U) expected = bh_compute_checksum();
    g_parts_each = PARTS / threads;
    for (uint32_t i = 0U; i < threads; ++i)
        if (bh_thread_create(work, &expected, NULL, &handles[i]) != BH_OK) return false;
    for (uint32_t i = 0U; i < threads; ++i)
        if (bh_thread_join(handles[i], BH_TIMEOUT_INFINITE) != BH_OK) return false;
    return g_wrong == 0U;
}
