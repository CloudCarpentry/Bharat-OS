#define _POSIX_C_SOURCE 200809L
#define BHARAT_HOST_TEST 1

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../../../core/kernel/src/cap/cap_internal.h"
#include "../../kernel/include/bharat/cpu_local.h"
#include "../../kernel/include/cap_policy.h"
#include "../../kernel/include/capability.h"
#include "../../kernel/include/hal/hal.h"
#include "../../kernel/include/hal/hal_timer.h"
#include "../../kernel/include/ipc/mk_proto.h"
#include "../../kernel/include/mm.h"
#include "../../kernel/include/mm/mem_account.h"
#include "../../kernel/include/mm/memory_object.h"
#include "../../kernel/include/mm/pmm.h"
#include "../../kernel/include/process/executable_image.h"
#include "../../kernel/include/process/user_image_loader.h"
#include "../../kernel/include/syscall/usercopy.h"
#include "../../kernel/include/time/ktime.h"
#include "../../lib/cap/include/bharat/cap/cap_authz.h"
#include "../../lib/cap/include/bharat/cap/cap_validate.h"

/* Host stubs matching test_capability_ownership.c */
uint32_t g_active_core_count = 4;
static uint32_t g_current_cpu_id = 0;
uint64_t g_fake_ticks = 0;
cpu_local_t g_cpu_locals[MAX_CPUS];
bool g_pmm_initialized = true;
bh_process_t g_mock_processes[MAX_CPUS];
bh_thread_t g_mock_threads[MAX_CPUS];

void *kmalloc(size_t size) { return malloc(size); }
void kfree(void *ptr) { free(ptr); }
void kernel_panic(const char *m) { (void)m; abort(); }
hal_irq_state_t hal_irq_save_disable(void) { return 0U; }
void hal_irq_restore(hal_irq_state_t state) { (void)state; }
uint32_t hal_cpu_get_id(void) { return g_current_cpu_id; }
uint64_t hal_timer_read_freq(void) { return 1000; }
uint64_t hal_timer_monotonic_ticks(void) { return g_fake_ticks++; }
bh_ktime_t bh_ktime_now(void) { return (bh_ktime_t)g_fake_ticks * 1000000ULL; }
bh_kdeadline_t bh_deadline_after_ns(uint64_t d) { return bh_ktime_now() + d; }
bool bh_deadline_expired(bh_kdeadline_t d) { return bh_ktime_now() >= d; }
uint64_t bh_deadline_remaining_ns(bh_kdeadline_t d) {
    bh_ktime_t now = bh_ktime_now();
    return (now >= d) ? 0 : (d - now);
}
int mk_dispatch_legacy_adapter(const bh_mk_wire_message_t *m) { (void)m; return K_OK; }
bool sched_cpu_is_silent(uint32_t cpu) { (void)cpu; return false; }
kstatus_t sched_begin_kernel_work(void) { return K_OK; }
void console_log(int level, const char *fmt, ...) { (void)level; (void)fmt; }
void arch_cpu_relax(void) {
    g_fake_ticks++;
    uint32_t saved = g_current_cpu_id;
    for (uint32_t i = 0; i < g_active_core_count; i++) {
        if (i != saved) {
            g_current_cpu_id = i;
            (void)bh_mk_drain_local(8);
        }
    }
    g_current_cpu_id = saved;
}
void pmm_free_page(void *p) { (void)p; }
int hal_pt_map(void *as, virt_addr_t va, phys_addr_t pa, size_t sz, uint64_t f) {
    (void)as; (void)va; (void)pa; (void)sz; (void)f; return 0;
}
int hal_pt_unmap(void *as, virt_addr_t va, size_t sz) { (void)as; (void)va; (void)sz; return 0; }
int vmm_map_page(virt_addr_t v, phys_addr_t p, uint32_t f) { (void)v; (void)p; (void)f; return 0; }
int vmm_unmap_page(virt_addr_t v) { (void)v; return 0; }
void hal_tlb_flush_page(virt_addr_t v) { (void)v; }
void thread_wait_end_through(const void *table, uint32_t cap_id) { (void)table; (void)cap_id; }
bool thread_waits_through(const void *table, uint32_t cap_id) { (void)table; (void)cap_id; return false; }

static inline uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int cmp_u64(const void *a, const void *b) {
    uint64_t va = *(const uint64_t *)a, vb = *(const uint64_t *)b;
    return (va > vb) - (va < vb);
}

static void print_stats(const char *name, uint64_t *samples, size_t n) {
    qsort(samples, n, sizeof(uint64_t), cmp_u64);
    printf("%-28s p50=%5llu ns  p95=%5llu ns  p99=%5llu ns  max=%6llu ns\n",
           name,
           (unsigned long long)samples[n / 2],
           (unsigned long long)samples[(n * 95) / 100],
           (unsigned long long)samples[(n * 99) / 100],
           (unsigned long long)samples[n - 1]);
}

static void reset_env(void) {
    g_current_cpu_id = 0;
    g_fake_ticks = 0;
    memset(g_cpu_locals, 0, sizeof(g_cpu_locals));
    memset(g_cap_cspace_registry, 0, sizeof(g_cap_cspace_registry));
    memset(g_cap_arrivals, 0, sizeof(g_cap_arrivals));
    bh_mk_fabric_init(g_active_core_count);
    for (uint32_t i = 0; i < MAX_CPUS; i++) {
        g_mock_processes[i].process_id = 100 + i;
        g_mock_threads[i].process = &g_mock_processes[i];
        g_cpu_locals[i].cpu_id = i;
        g_cpu_locals[i].current = &g_mock_threads[i];
    }
}

int main(void) {
    enum { N = 100 };
    uint64_t samples[N];

    /* 1. Table create & expansion (20 -> 1020) */
    reset_env();
    for (size_t i = 0; i < N; i++) {
        uint64_t t0 = now_ns();
        capability_table_t *tbl = cap_table_create();
        uint64_t t1 = now_ns();
        assert(tbl != NULL);
        samples[i] = t1 - t0;
        cap_table_destroy(tbl);
    }
    print_stats("cap_table_create", samples, N);

    const cap_rights_mask_t ep_rights = CAP_RIGHT_ENDPOINT_SEND | CAP_RIGHT_ENDPOINT_RECEIVE | CAP_RIGHT_DELEGATE;
    const cap_rights_mask_t mem_rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_UNMAP | CAP_RIGHT_DELEGATE;

    /* 2. Grant at 0%, 50%, 90%, 99% occupancy (with next_hint wrapped to 0) */
    const int occs[] = {0, 50, 90, 99};
    uint32_t ids[BH_CAP_MAX_SLOTS];
    for (size_t oi = 0; oi < 4; oi++) {
        reset_env();
        capability_table_t *tbl = cap_table_create();
        assert(tbl != NULL);
        uint32_t fill = (BH_CAP_MAX_SLOTS * (uint32_t)occs[oi]) / 100U;
        for (uint32_t k = 0; k < fill; k++) {
            assert(cap_table_grant(tbl, CAP_TYPE_ENDPOINT, k + 1, ep_rights, &ids[k]) == 0);
        }
        /* Force worst-case circular scan by resetting next_hint to 0 */
        for (size_t s = 0; s < N; s++) {
            uint32_t out_id = 0;
            tbl->id_allocator.next_hint = 0;
            uint64_t t0 = now_ns();
            int rc = cap_table_grant(tbl, CAP_TYPE_ENDPOINT, 9999 + s, ep_rights, &out_id);
            uint64_t t1 = now_ns();
            assert(rc == 0);
            samples[s] = t1 - t0;
            assert(cap_table_revoke(tbl, out_id) == 0);
        }
        char label[48];
        snprintf(label, sizeof(label), "cap_grant_occ_%d%%", occs[oi]);
        print_stats(label, samples, N);
        cap_table_destroy(tbl);
    }

    /* 3. Local delegation + revoke + reuse */
    reset_env();
    capability_table_t *src = cap_table_create();
    capability_table_t *dst = cap_table_create();
    uint32_t root_cap = 0;
    assert(cap_table_grant(src, CAP_TYPE_MEMORY, 42, mem_rights, &root_cap) == 0);
    for (size_t s = 0; s < N; s++) {
        uint32_t dcap = 0;
        uint64_t t0 = now_ns();
        int rc = cap_table_delegate(src, dst, root_cap, CAP_RIGHT_MEMORY_MAP, &dcap);
        uint64_t t1 = now_ns();
        assert(rc == 0);
        samples[s] = t1 - t0;
        assert(cap_table_revoke(dst, dcap) == 0);
    }
    print_stats("cap_delegate_local", samples, N);

    /* 4. Slot reuse (revoke + grant) */
    for (size_t s = 0; s < N; s++) {
        uint32_t dcap = 0;
        assert(cap_table_delegate(src, dst, root_cap, CAP_RIGHT_MEMORY_MAP, &dcap) == 0);
        uint64_t t0 = now_ns();
        assert(cap_table_revoke(dst, dcap) == 0);
        assert(cap_table_grant(dst, CAP_TYPE_ENDPOINT, 100 + s, ep_rights, &dcap) == 0);
        uint64_t t1 = now_ns();
        samples[s] = t1 - t0;
        assert(cap_table_revoke(dst, dcap) == 0);
    }
    print_stats("cap_revoke_and_reuse", samples, N);

    /* 5. Cross-core delegation (core 0 -> core 1) */
    g_current_cpu_id = 1;
    capability_table_t *remote_dst = cap_table_create();
    g_current_cpu_id = 0;
    for (size_t s = 0; s < N; s++) {
        uint32_t rcap = 0;
        uint64_t t0 = now_ns();
        int rc = cap_table_delegate(src, remote_dst, root_cap, CAP_RIGHT_MEMORY_MAP, &rcap);
        uint64_t t1 = now_ns();
        if (rc != 0) {
            printf("cap_delegate_crosscore       skipped (rc=%d)\n", rc);
            break;
        }
        samples[s] = t1 - t0;
        g_current_cpu_id = 1;
        assert(cap_table_revoke(remote_dst, rcap) == 0);
        g_current_cpu_id = 0;
        if (s == N - 1) print_stats("cap_delegate_crosscore", samples, N);
    }

    cap_table_destroy(src);
    cap_table_destroy(dst);
    g_current_cpu_id = 1;
    cap_table_destroy(remote_dst);
    return 0;
}
