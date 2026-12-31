#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* The host configuration has no MPU window, so give the code under test one */
#include "bharat_config.h"
#undef BHARAT_USER_IMAGE_BASE
#undef BHARAT_MPU_USER_SIZE
#define BHARAT_USER_IMAGE_BASE 0x84000000
#define BHARAT_MPU_USER_SIZE 0x100000
#include "../../../../core/kernel/src/mm/mpu_user_window.c"

#define KIB 1024U

static void check_block(const address_space_t *as, uint64_t size, bool pow2_aligned) {
    uint64_t base = as->user_base;
    assert(as->user_limit - base + 1U == size);
    assert(base % WINDOW_GRANULE == 0U);
    if (pow2_aligned) {
        assert(base % size == 0U);
    }
    assert(base >= BHARAT_USER_IMAGE_BASE);
    assert(as->user_limit < (uint64_t)BHARAT_USER_IMAGE_BASE + BHARAT_MPU_USER_SIZE);
}

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int cmp_u64(const void *a, const void *b) {
    uint64_t va = *(const uint64_t *)a;
    uint64_t vb = *(const uint64_t *)b;
    return (va > vb) - (va < vb);
}

void *kmalloc(size_t size) { return malloc(size); }
void kfree(void *p) { free(p); }

typedef struct {
    uint32_t tid;
    mem_account_t *acct;
} smp_worker_arg_t;

static void *smp_worker(void *raw) {
    smp_worker_arg_t *arg = (smp_worker_arg_t *)raw;
    for (int iter = 0; iter < 500; ++iter) {
        address_space_t local_as;
        memset(&local_as, 0, sizeof(local_as));
        local_as.account = arg->acct;
        if (mpu_user_window_claim(&local_as, 32U * KIB) == K_OK) {
            assert(local_as.user_base >= BHARAT_USER_IMAGE_BASE);
            assert(local_as.user_limit - local_as.user_base + 1U == 32U * KIB);
            mpu_user_window_release(&local_as);
        }
        uintptr_t sh = 0;
        if (mpu_user_window_alloc_shared(arg->acct, 16U * KIB, &sh) == K_OK) {
            mpu_user_window_get_shared(sh);
            mpu_user_window_put_shared(sh);
            mpu_user_window_put_shared(sh);
        }
    }
    return NULL;
}

int main(void) {
    address_space_t as[65];
    memset(as, 0, sizeof(as));

    assert(mpu_user_window_claim(NULL, 1) == K_ERR_INVALID_ARG);
    assert(mpu_user_window_claim(&as[0], 0) == K_ERR_INVALID_ARG);
    assert(mpu_user_window_claim(&as[0], BHARAT_MPU_USER_SIZE + 1U) == K_ERR_NO_RESOURCES);

    /* Non-power-of-two sizes pack at 16 KiB granularity; power-of-two sizes align naturally */
    assert(mpu_user_window_claim(&as[0], 80U * KIB) == K_OK);
    assert(mpu_user_window_claim(&as[1], 1U) == K_OK);
    assert(mpu_user_window_claim(&as[2], 256U * KIB) == K_OK);
    check_block(&as[0], 80U * KIB, false);
    check_block(&as[1], 16U * KIB, true);
    check_block(&as[2], 256U * KIB, true);
    for (int i = 0; i < 3; ++i) {
        for (int j = i + 1; j < 3; ++j) {
            assert(as[i].user_limit < as[j].user_base || as[j].user_limit < as[i].user_base);
        }
    }

    /* One block for each address space */
    assert(mpu_user_window_claim(&as[1], 1U) == K_ERR_BAD_STATE);

    /* A released block is empty for its old owner and free for another */
    uint64_t base = as[0].user_base;
    mpu_user_window_release(&as[0]);
    mpu_user_window_release(&as[0]);
    assert(as[0].user_limit < as[0].user_base);
    assert(mpu_user_window_claim(&as[3], 80U * KIB) == K_OK);
    assert(as[3].user_base == base);
    for (int i = 1; i < 4; ++i) mpu_user_window_release(&as[i]);

    /* 64 x 16 KiB granules fill the 1 MiB window completely, then coalesce on release */
    for (int i = 0; i < 64; ++i) assert(mpu_user_window_claim(&as[i], 16U * KIB) == K_OK);
    assert(mpu_user_window_claim(&as[64], 1U) == K_ERR_NO_RESOURCES);
    for (int i = 0; i < 64; ++i) mpu_user_window_release(&as[i]);
    assert(mpu_user_window_claim(&as[64], BHARAT_MPU_USER_SIZE) == K_OK);
    check_block(&as[64], BHARAT_MPU_USER_SIZE, true);
    mpu_user_window_release(&as[64]);

    /* Fragmentation: alternating 16 KiB holes allow 16 KiB / 108 KiB? 108 KiB needs 7 contiguous */
    for (int i = 0; i < 8; ++i) assert(mpu_user_window_claim(&as[i], 16U * KIB) == K_OK);
    mpu_user_window_release(&as[1]);
    mpu_user_window_release(&as[3]);
    assert(mpu_user_window_claim(&as[8], 32U * KIB) == K_OK);
    assert(as[8].user_base == BHARAT_USER_IMAGE_BASE + 8U * 16U * KIB);
    mpu_user_window_release(&as[8]);
    for (int i = 0; i < 8; ++i) {
        if (i != 1 && i != 3) mpu_user_window_release(&as[i]);
    }

    /* Shared blocks come from the same window and go back with the last reference */
    uintptr_t shared = 0;
    uintptr_t second = 0;
    assert(mpu_user_window_alloc_shared(NULL, 0, &shared) == K_ERR_INVALID_ARG);
    assert(mpu_user_window_alloc_shared(NULL, BHARAT_MPU_USER_SIZE + 1U, &shared) == K_ERR_NO_RESOURCES);
    assert(mpu_user_window_alloc_shared(NULL, 100U * KIB, &shared) == K_OK);
    assert(mpu_user_window_alloc_shared(NULL, 1U, &second) == K_OK);
    assert(shared % WINDOW_GRANULE == 0U && second >= shared + 112U * KIB);
    mpu_user_window_get_shared(shared);
    mpu_user_window_put_shared(shared);
    /* Not the start of a shared block, or not in the window at all */
    mpu_user_window_put_shared(shared + 16U * KIB);
    mpu_user_window_put_shared(shared + 4U * KIB);
    mpu_user_window_put_shared(0U);
    mpu_user_window_put_shared((uint64_t)BHARAT_USER_IMAGE_BASE + BHARAT_MPU_USER_SIZE);
    mpu_user_window_put_shared(second);
    assert(mpu_user_window_claim(&as[64], BHARAT_MPU_USER_SIZE) == K_ERR_NO_RESOURCES);
    mpu_user_window_put_shared(shared);
    assert(mpu_user_window_claim(&as[64], BHARAT_MPU_USER_SIZE) == K_OK);
    mpu_user_window_get_shared(shared); /* a program's block now: not counted */
    mpu_user_window_put_shared(shared);
    assert(mpu_user_window_claim(&as[0], 1U) == K_ERR_NO_RESOURCES);
    mpu_user_window_release(&as[64]);

    /* Parent and child independent memory accounting: whoever takes a block pays for reserved bytes */
    mem_account_t *parent_acct = mem_account_create(256U * KIB);
    mem_account_t *child_acct = mem_account_create(192U * KIB);
    as[0].account = parent_acct;
    as[1].account = child_acct;
    assert(mpu_user_window_claim(&as[0], 108U * KIB) == K_OK && parent_acct->used == 112U * KIB);
    assert(mpu_user_window_claim(&as[1], 108U * KIB) == K_OK && child_acct->used == 112U * KIB);
    assert(mpu_user_window_alloc_shared(child_acct, 64U * KIB, &shared) == K_OK);
    assert(child_acct->used == 176U * KIB);
    assert(mpu_user_window_alloc_shared(child_acct, 32U * KIB, &second) == K_ERR_QUOTA_EXCEEDED);
    /* Parent can still allocate within its own quota while child is at limit */
    assert(mpu_user_window_alloc_shared(parent_acct, 64U * KIB, &second) == K_OK);
    assert(parent_acct->used == 176U * KIB);
    mpu_user_window_put_shared(second);
    mpu_user_window_put_shared(shared);
    mpu_user_window_release(&as[1]);
    mpu_user_window_release(&as[0]);
    assert(parent_acct->used == 0U && child_acct->used == 0U);
    /* Nothing is charged when the window is full */
    assert(mpu_user_window_claim(&as[64], BHARAT_MPU_USER_SIZE) == K_OK);
    assert(mpu_user_window_claim(&as[0], 1U) == K_ERR_NO_RESOURCES && parent_acct->used == 0U);
    mpu_user_window_release(&as[64]);
    mem_account_put(child_acct);
    mem_account_put(parent_acct);

    assert(mpu_user_window_holds(BHARAT_USER_IMAGE_BASE, BHARAT_MPU_USER_SIZE));
    assert(!mpu_user_window_holds(BHARAT_USER_IMAGE_BASE - 1ULL, 1U));
    assert(!mpu_user_window_holds(BHARAT_USER_IMAGE_BASE + 1ULL, BHARAT_MPU_USER_SIZE));
    assert(!mpu_user_window_holds(UINT64_MAX, 1U));

    /* Allocation + release latency micro-benchmark */
    enum { N_BENCH = 200 };
    uint64_t lat[N_BENCH];
    memset(as, 0, sizeof(as));
    for (int i = 0; i < N_BENCH; ++i) {
        uint64_t t0 = now_ns();
        assert(mpu_user_window_claim(&as[0], 108U * KIB) == K_OK);
        mpu_user_window_release(&as[0]);
        lat[i] = now_ns() - t0;
    }
    qsort(lat, N_BENCH, sizeof(uint64_t), cmp_u64);
    printf("mpu_window_claim_release_ns: p50=%llu p95=%llu p99=%llu max=%llu\n",
           (unsigned long long)lat[N_BENCH / 2],
           (unsigned long long)lat[(N_BENCH * 95) / 100],
           (unsigned long long)lat[(N_BENCH * 99) / 100],
           (unsigned long long)lat[N_BENCH - 1]);

    /* 4-thread SMP concurrent claim/release + shared refcount stress test */
    mem_account_t *smp_acct = mem_account_create(BHARAT_MPU_USER_SIZE);
    pthread_t threads[4];
    smp_worker_arg_t args[4];
    for (uint32_t t = 0; t < 4U; ++t) {
        args[t].tid = t;
        args[t].acct = smp_acct;
        assert(pthread_create(&threads[t], NULL, smp_worker, &args[t]) == 0);
    }
    for (uint32_t t = 0; t < 4U; ++t) {
        assert(pthread_join(threads[t], NULL) == 0);
    }
    assert(smp_acct->used == 0U && smp_acct->refs == 1U);
    assert(g_window_used == 0ULL);
    mem_account_put(smp_acct);

    printf("MPU user window tests passed\n");
    return 0;
}
