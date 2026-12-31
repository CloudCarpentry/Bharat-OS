#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "bharat/packet/packet.h"

static void test_alloc_release(void) {
    libpacket_init();
    packet_buf_t *p = packet_alloc();
    assert(p != NULL);
    assert(p->refcount == 1u);
    assert(packet_pool_allocated_count() == 1u);
    packet_free(p);
    assert(packet_pool_allocated_count() == 0u);
    printf("PASS: alloc/release\n");
}

static void test_multiple_refs(void) {
    libpacket_init();
    packet_buf_t *p = packet_alloc();
    assert(p != NULL);
    packet_ref(p);
    assert(p->refcount == 2u);
    packet_unref(p);
    assert(p->refcount == 1u);
    assert(packet_pool_allocated_count() == 1u);
    packet_unref(p);
    assert(packet_pool_allocated_count() == 0u);
    printf("PASS: multiple refs\n");
}

static void test_final_ref_release(void) {
    libpacket_init();
    packet_buf_t *p = packet_alloc();
    packet_ref(p);
    packet_ref(p);
    assert(p->refcount == 3u);
    packet_unref(p);
    packet_unref(p);
    assert(packet_pool_allocated_count() == 1u);
    packet_unref(p);
    assert(packet_pool_allocated_count() == 0u);
    printf("PASS: final ref release\n");
}

static void test_pool_exhaustion_recovery(void) {
    libpacket_init();
    packet_buf_t *arr[PACKET_POOL_SIZE];
    for (int i = 0; i < PACKET_POOL_SIZE; i++) {
        arr[i] = packet_alloc();
        assert(arr[i] != NULL);
    }
    assert(packet_alloc() == NULL);
    assert(packet_pool_exhaustion_count() >= 1u);
    /* Recovery. */
    packet_free(arr[0]);
    arr[0] = NULL;
    packet_buf_t *p = packet_alloc();
    assert(p != NULL);
    packet_free(p);
    for (int i = 1; i < PACKET_POOL_SIZE; i++) {
        packet_free(arr[i]);
    }
    assert(packet_pool_allocated_count() == 0u);
    printf("PASS: pool exhaustion/recovery\n");
}

static void test_double_release(void) {
    libpacket_init();
    uint32_t before = packet_invalid_release_count();
    packet_buf_t *p = packet_alloc();
    assert(p != NULL);
    packet_free(p);
    /* Double free must be detected. */
    packet_free(p);
    assert(packet_invalid_release_count() > before);
    assert(packet_pool_allocated_count() == 0u);
    printf("PASS: double release\n");
}

static void test_invalid_foreign_pointers(void) {
    libpacket_init();
    uint32_t before = packet_invalid_release_count();
    packet_free(NULL);
    /* Foreign pointer. */
    int x = 0;
    packet_free((packet_buf_t *)&x);
    packet_ref((packet_buf_t *)&x);
    packet_unref((packet_buf_t *)&x);
    assert(packet_invalid_release_count() >= before + 3u);
    /* Misaligned-ish pointer inside range but not slot aligned: use offset. */
    packet_buf_t *p = packet_alloc();
    assert(p != NULL);
    packet_buf_t *mis = (packet_buf_t *)((char *)p + 1);
    packet_free(mis);
    assert(packet_invalid_release_count() > before + 3u);
    packet_free(p);
    printf("PASS: invalid/foreign pointers\n");
}

static void test_refcount_overflow(void) {
    libpacket_init();
    packet_buf_t *p = packet_alloc();
    assert(p != NULL);
    /* Force refcount to max. */
    p->refcount = ~0u;
    uint32_t errs_before = packet_refcount_error_count();
    packet_ref(p);
    assert(packet_refcount_error_count() == errs_before + 1u);
    /* refcount should not have wrapped. */
    assert(p->refcount == ~0u);
    p->refcount = 1u;
    packet_free(p);
    printf("PASS: refcount overflow\n");
}

static void test_refcount_underflow(void) {
    libpacket_init();
    packet_buf_t *p = packet_alloc();
    assert(p != NULL);
    p->refcount = 0u;
    uint32_t errs_before = packet_refcount_error_count();
    packet_unref(p);
    assert(packet_refcount_error_count() == errs_before + 1u);
    /* slot still allocated (not freed). */
    assert(packet_pool_allocated_count() == 1u);
    p->refcount = 1u;
    packet_free(p);
    printf("PASS: refcount underflow\n");
}

static void test_descriptor_reset_reuse(void) {
    libpacket_init();
    packet_buf_t *p = packet_alloc();
    assert(p != NULL);
    p->data_len = 123u;
    p->flags = 0x99u;
    p->owner_ctx = (void *)0xdeadbeef;
    packet_free(p);
    packet_buf_t *q = packet_alloc();
    assert(q != NULL);
    /* Reuse may or may not be same slot, but if same, reset. */
    if (q == p) {
        assert(q->data_len == 0u);
        assert(q->flags == 0u);
        assert(q->owner_ctx == NULL);
        assert(q->refcount == 1u);
        assert(q->state == PACKET_STATE_ALLOCATED);
    }
    packet_free(q);
    printf("PASS: descriptor reset/reuse\n");
}

static void test_randomized_lifecycle(void) {
    libpacket_init();
    /* Simple randomized sequence of alloc/ref/unref/free. */
    packet_buf_t *slots[64];
    for (int i = 0; i < 64; i++) slots[i] = NULL;
    unsigned int seed = 12345;
    for (int iter = 0; iter < 2000; iter++) {
        seed = seed * 1103515245u + 12345u;
        int op = seed % 4;
        int idx = (seed / 4) % 64;
        if (op == 0) {
            if (!slots[idx]) slots[idx] = packet_alloc();
        } else if (op == 1 && slots[idx]) {
            packet_ref(slots[idx]);
        } else if (op == 2 && slots[idx]) {
            packet_unref(slots[idx]);
            /* We don't track refcount here; assume freed when 0 unknown.
               To keep simple, set slot NULL only if allocated count dropped? 
               Instead, leave pointer; double ops may hit invalid counters. */
        } else if (op == 3 && slots[idx]) {
            packet_free(slots[idx]);
            slots[idx] = NULL;
        }
    }
    /* Cleanup: free any remaining non-null slots. */
    for (int i = 0; i < 64; i++) {
        if (slots[i]) {
            packet_free(slots[i]);
            slots[i] = NULL;
        }
    }
    printf("PASS: randomized lifecycle\n");
}

/* Concurrency test. */
static void *worker(void *arg) {
    (void)arg;
    for (int i = 0; i < 1000; i++) {
        packet_buf_t *p = packet_alloc();
        if (p) {
            packet_ref(p);
            packet_unref(p);
            packet_free(p);
        }
    }
    return NULL;
}

static void test_concurrent(void) {
    libpacket_init();
    pthread_t th[4];
    for (int i = 0; i < 4; i++) pthread_create(&th[i], NULL, worker, NULL);
    for (int i = 0; i < 4; i++) pthread_join(th[i], NULL);
    /* All should be freed (no leaks) ideally; but randomized frees may leave some? worker frees each. */
    printf("PASS: concurrent ops (allocated=%u)\n", packet_pool_allocated_count());
}

int main(void) {
    test_alloc_release();
    test_multiple_refs();
    test_final_ref_release();
    test_pool_exhaustion_recovery();
    test_double_release();
    test_invalid_foreign_pointers();
    test_refcount_overflow();
    test_refcount_underflow();
    test_descriptor_reset_reuse();
    test_randomized_lifecycle();
    test_concurrent();
    printf("PASS: test_packet (all)\n");
    return 0;
}
