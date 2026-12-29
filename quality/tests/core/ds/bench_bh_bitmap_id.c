#define _POSIX_C_SOURCE 200809L
#include <bharat/kernel/ds/bh_bitmap.h>
#include <bharat/kernel/ds/bh_id_allocator.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static inline uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int cmp_u64(const void *a, const void *b) {
    uint64_t va = *(const uint64_t *)a;
    uint64_t vb = *(const uint64_t *)b;
    return (va > vb) - (va < vb);
}

static void report_stats(const char *op, size_t cap, int occ_pct, const char *pattern,
                         uint64_t *samples, size_t n_samples) {
    qsort(samples, n_samples, sizeof(uint64_t), cmp_u64);
    uint64_t p50 = samples[n_samples / 2];
    uint64_t p95 = samples[(n_samples * 95) / 100];
    uint64_t p99 = samples[(n_samples * 99) / 100];
    uint64_t maxv = samples[n_samples - 1];
    printf("%-20s cap=%5zu occ=%3d%% %-10s p50=%4llu ns p95=%4llu ns p99=%4llu ns max=%6llu ns\n",
           op, cap, occ_pct, pattern,
           (unsigned long long)p50, (unsigned long long)p95,
           (unsigned long long)p99, (unsigned long long)maxv);
}

static void fill_pattern(bh_bitmap_t *bm, size_t cap, int occ_pct, int fragmented) {
    bh_bitmap_clear_range(bm, 0, cap);
    size_t target = (cap * (size_t)occ_pct) / 100u;
    if (target == 0) return;
    if (target >= cap) {
        bh_bitmap_set_range(bm, 0, cap);
        return;
    }
    if (!fragmented) {
        bh_bitmap_set_range(bm, 0, target);
    } else {
        /* Deterministic fragmented occupancy */
        uint32_t rng = 0x12345678u ^ (uint32_t)cap ^ (uint32_t)occ_pct;
        size_t set_count = 0;
        while (set_count < target) {
            rng = rng * 1664525u + 1013904223u;
            size_t bit = (size_t)(rng % cap);
            if (!bh_bitmap_test(bm, bit)) {
                bh_bitmap_set(bm, bit);
                set_count++;
            }
        }
    }
}

int main(void) {
    const size_t caps[] = {16, 64, 256, 1024, 4096, 65536};
    const int occs[] = {0, 50, 90, 99, 100};
    const size_t samples_n = 200;
    uint64_t *samples = (uint64_t *)malloc(samples_n * sizeof(uint64_t));
    uint8_t *buf = (uint8_t *)malloc(65536 / 8 + 16);
    if (!samples || !buf) return 1;

    for (size_t ci = 0; ci < sizeof(caps) / sizeof(caps[0]); ci++) {
        size_t cap = caps[ci];
        for (size_t oi = 0; oi < sizeof(occs) / sizeof(occs[0]); oi++) {
            int occ = occs[oi];
            for (int frag = 0; frag <= 1; frag++) {
                if ((occ == 0 || occ == 100) && frag == 1) continue;
                const char *pat = frag ? "fragmented" : "contiguous";

                bh_bitmap_t bm;
                bh_bitmap_init(&bm, buf, cap);
                fill_pattern(&bm, cap, occ, frag);

                for (size_t s = 0; s < samples_n; s++) {
                    size_t out = 0;
                    uint64_t t0 = now_ns();
                    volatile kstatus_t st = bh_bitmap_find_first_clear(&bm, &out);
                    uint64_t t1 = now_ns();
                    (void)st;
                    samples[s] = t1 - t0;
                }
                report_stats("bm_find_first_clear", cap, occ, pat, samples, samples_n);

                /* Also benchmark ID allocator worst-case scan from next_hint=0 */
                bh_id_allocator_t alloc;
                bh_id_allocator_init(&alloc, buf, (uint32_t)cap);
                size_t target = (cap * (size_t)occ) / 100u;
                if (target > 0) {
                    /* Pre-populate bitmap directly via alloc up to target, then free a slot if fragmented */
                    for (size_t k = 0; k < target; k++) {
                        uint32_t id = 0;
                        bh_id_allocator_alloc(&alloc, &id);
                    }
                    if (frag && target < cap) {
                        bh_id_allocator_free(&alloc, (uint32_t)(target / 2));
                    }
                    alloc.next_hint = 0;
                }
                for (size_t s = 0; s < samples_n; s++) {
                    uint32_t id = 0;
                    uint32_t saved_hint = alloc.next_hint;
                    uint64_t t0 = now_ns();
                    kstatus_t st = bh_id_allocator_alloc(&alloc, &id);
                    uint64_t t1 = now_ns();
                    if (st == K_OK) {
                        bh_id_allocator_free(&alloc, id);
                        alloc.next_hint = saved_hint;
                    }
                    samples[s] = t1 - t0;
                }
                report_stats("id_alloc_scan", cap, occ, pat, samples, samples_n);
            }
        }
    }

    free(buf);
    free(samples);
    return 0;
}
