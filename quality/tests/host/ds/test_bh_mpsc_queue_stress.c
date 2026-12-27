#include <assert.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bharat/kernel/ds/bh_mpsc_queue.h"

#define NUM_PRODUCERS 4u
#define ITEMS_PER_PRODUCER 25000u
#define CONTENDED_CAPACITY 16u

typedef struct {
    uint32_t producer_id;
    uint32_t seq;
} mpsc_item_t;

typedef struct {
    bh_mpsc_queue_t *q;
    uint32_t producer_id;
} producer_ctx_t;

static mpsc_item_t g_items[NUM_PRODUCERS][ITEMS_PER_PRODUCER];

static void *producer_thread(void *arg) {
    producer_ctx_t *ctx = (producer_ctx_t *)arg;
    for (uint32_t i = 0; i < ITEMS_PER_PRODUCER; i++) {
        g_items[ctx->producer_id][i].producer_id = ctx->producer_id;
        g_items[ctx->producer_id][i].seq = i;
        while (bh_mpsc_queue_push(ctx->q, &g_items[ctx->producer_id][i]) == K_ERR_AGAIN) {
            /* Backpressure: retry until consumer frees a slot */
        }
    }
    return NULL;
}

static void test_invalid_init(void) {
    bh_mpsc_queue_t q;
    bh_mpsc_slot_t slots[8];

    assert(bh_mpsc_queue_init(NULL, slots, 8u) == K_ERR_INVALID_ARG);
    assert(bh_mpsc_queue_init(&q, NULL, 8u) == K_ERR_INVALID_ARG);
    assert(bh_mpsc_queue_init(&q, slots, 0u) == K_ERR_INVALID_ARG);
    assert(bh_mpsc_queue_init(&q, slots, 1u) == K_ERR_INVALID_ARG);
    assert(bh_mpsc_queue_init(&q, slots, 3u) == K_ERR_INVALID_ARG);
    assert(bh_mpsc_queue_init(&q, slots, 6u) == K_ERR_INVALID_ARG);
    assert(bh_mpsc_queue_init(&q, slots, BH_MPSC_MAX_CAPACITY + 1u) == K_ERR_INVALID_ARG);
    assert(bh_mpsc_queue_empty(NULL) == true);
    assert(bh_mpsc_queue_capacity(NULL) == 0u);
}

static void test_wraparound_exact(uint32_t capacity) {
    bh_mpsc_queue_t q;
    bh_mpsc_slot_t slots[8];
    assert(capacity <= 8u);
    assert(bh_mpsc_queue_init(&q, slots, capacity) == K_OK);

    uint32_t vals[8];
    uint32_t next_push = 0u;
    uint32_t next_pop = 0u;

    /* Fill, verify K_ERR_AGAIN, drain partially, refill repeatedly across wraps */
    for (uint32_t round = 0; round < capacity * 128u; round++) {
        while (bh_mpsc_queue_push(&q, &vals[next_push % capacity]) == K_OK) {
            vals[next_push % capacity] = next_push;
            next_push++;
        }
        assert(next_push - next_pop == capacity);

        void *out = NULL;
        assert(bh_mpsc_queue_pop(&q, &out) == K_OK);
        assert(*(uint32_t *)out == next_pop);
        next_pop++;
    }

    while (next_pop < next_push) {
        void *out = NULL;
        assert(bh_mpsc_queue_pop(&q, &out) == K_OK);
        assert(*(uint32_t *)out == next_pop);
        next_pop++;
    }

    void *empty_out = NULL;
    assert(bh_mpsc_queue_empty(&q));
    assert(bh_mpsc_queue_pop(&q, &empty_out) == K_ERR_AGAIN);
}

static void test_mpsc_contention_fifo(void) {
    bh_mpsc_queue_t q;
    bh_mpsc_slot_t slots[CONTENDED_CAPACITY];
    assert(bh_mpsc_queue_init(&q, slots, CONTENDED_CAPACITY) == K_OK);

    pthread_t threads[NUM_PRODUCERS];
    producer_ctx_t ctxs[NUM_PRODUCERS];
    for (uint32_t p = 0; p < NUM_PRODUCERS; p++) {
        ctxs[p].q = &q;
        ctxs[p].producer_id = p;
        assert(pthread_create(&threads[p], NULL, producer_thread, &ctxs[p]) == 0);
    }

    uint32_t next_expected[NUM_PRODUCERS];
    memset(next_expected, 0, sizeof(next_expected));

    const uint32_t total = NUM_PRODUCERS * ITEMS_PER_PRODUCER;
    uint32_t consumed = 0u;
    while (consumed < total) {
        void *val = NULL;
        if (bh_mpsc_queue_pop(&q, &val) == K_OK) {
            mpsc_item_t *item = (mpsc_item_t *)val;
            assert(item->producer_id < NUM_PRODUCERS);
            assert(item->seq == next_expected[item->producer_id]);
            next_expected[item->producer_id]++;
            consumed++;
        }
    }

    for (uint32_t p = 0; p < NUM_PRODUCERS; p++) {
        assert(pthread_join(threads[p], NULL) == 0);
        assert(next_expected[p] == ITEMS_PER_PRODUCER);
    }

    void *extra = NULL;
    assert(bh_mpsc_queue_empty(&q));
    assert(bh_mpsc_queue_pop(&q, &extra) == K_ERR_AGAIN);
}

int main(void) {
    test_invalid_init();
    test_wraparound_exact(2u);
    test_wraparound_exact(8u);
    test_mpsc_contention_fifo();
    printf("PASS: test_bh_mpsc_queue_stress (init bounds, wraparound, 4P1C %u items)\n",
           NUM_PRODUCERS * ITEMS_PER_PRODUCER);
    return 0;
}
