#include <assert.h>
#include <bharat/kernel/ds/bh_id_allocator.h>
#include <kernel/status.h>
#include <stdio.h>
#include <string.h>

static void test_id_allocator_basic(void) {
    bh_id_allocator_t alloc;
    uint8_t bitmap[2]; // 16 bits
    uint32_t capacity = 10;

    assert(bh_id_allocator_init(&alloc, bitmap, capacity) == K_OK);
    assert(bh_id_allocator_capacity(&alloc) == capacity);

    uint32_t id1, id2, id3;
    assert(bh_id_allocator_alloc(&alloc, &id1) == K_OK);
    assert(id1 == 0);
    assert(bh_id_allocator_is_allocated(&alloc, id1) == true);

    assert(bh_id_allocator_alloc(&alloc, &id2) == K_OK);
    assert(id2 == 1);
    assert(bh_id_allocator_is_allocated(&alloc, id2) == true);

    assert(bh_id_allocator_free(&alloc, id1) == K_OK);
    assert(bh_id_allocator_is_allocated(&alloc, id1) == false);

    assert(bh_id_allocator_alloc(&alloc, &id3) == K_OK);
    assert(id3 == 2); // next_hint was 2
}

static void test_id_allocator_full(void) {
    bh_id_allocator_t alloc;
    uint8_t bitmap[1];
    uint32_t capacity = 4;
    uint32_t id;

    bh_id_allocator_init(&alloc, bitmap, capacity);

    for (int i = 0; i < 4; i++) {
        assert(bh_id_allocator_alloc(&alloc, &id) == K_OK);
    }

    assert(bh_id_allocator_alloc(&alloc, &id) == K_ERR_PMM_EXHAUSTED);

    assert(bh_id_allocator_free(&alloc, 0) == K_OK);
    assert(bh_id_allocator_alloc(&alloc, &id) == K_OK);
    assert(id == 0);
}

static void test_id_allocator_invalid_free(void) {
    bh_id_allocator_t alloc;
    uint8_t bitmap[1];
    bh_id_allocator_init(&alloc, bitmap, 4);

    assert(bh_id_allocator_free(&alloc, 5) == K_ERR_INVALID_ARG);
    assert(bh_id_allocator_free(&alloc, 0) == K_ERR_ALREADY_EXISTS);
    assert(bh_id_allocator_init(NULL, bitmap, 4) == K_ERR_INVALID_ARG);
    assert(bh_id_allocator_init(&alloc, NULL, 4) == K_ERR_INVALID_ARG);
    assert(bh_id_allocator_init(&alloc, bitmap, 0) == K_ERR_INVALID_ARG);
}

static void test_id_allocator_grow(void) {
    bh_id_allocator_t alloc;
    uint8_t bitmap[2] = {0, 0xFF}; // what was there does not matter
    uint32_t id;
    bh_id_allocator_init(&alloc, bitmap, 5);
    for (int i = 0; i < 5; i++) {
        assert(bh_id_allocator_alloc(&alloc, &id) == K_OK);
    }
    assert(bh_id_allocator_free(&alloc, 2) == K_OK);

    assert(bh_id_allocator_grow(&alloc, 5) == K_ERR_INVALID_ARG);
    assert(bh_id_allocator_grow(&alloc, 13) == K_OK);
    assert(bh_id_allocator_capacity(&alloc) == 13);
    assert(bh_id_allocator_is_allocated(&alloc, 4) && !bh_id_allocator_is_allocated(&alloc, 5));
    for (uint32_t expected = 5; expected < 13; expected++) {
        assert(bh_id_allocator_alloc(&alloc, &id) == K_OK && id == expected);
    }
    assert(bh_id_allocator_alloc(&alloc, &id) == K_OK && id == 2);
    assert(bh_id_allocator_alloc(&alloc, &id) == K_ERR_PMM_EXHAUSTED);
}

static void test_id_allocator_wraparound_and_randomized(void) {
    uint8_t backing[128];
    uint8_t ref[300];
    uint32_t rng = 0xDEADBEEFu;

    for (uint32_t trial = 0; trial < 100; trial++) {
        rng = rng * 1664525u + 1013904223u;
        uint32_t offset = rng & 7u;
        uint32_t cap = 1u + ((rng >> 3) % 250u);
        uint32_t ref_hint = 0;
        uint32_t ref_count = 0;

        bh_id_allocator_t alloc;
        assert(bh_id_allocator_init(&alloc, backing + offset, cap) == K_OK);
        memset(ref, 0, cap);

        for (int step = 0; step < 300; step++) {
            rng = rng * 1664525u + 1013904223u;
            if ((rng % 3u) != 0u) {
                uint32_t got_id = 0;
                kstatus_t st = bh_id_allocator_alloc(&alloc, &got_id);
                if (ref_count == cap) {
                    assert(st == K_ERR_PMM_EXHAUSTED);
                } else {
                    uint32_t exp_id = UINT32_MAX;
                    for (uint32_t i = 0; i < cap; i++) {
                        uint32_t cand = (ref_hint + i) % cap;
                        if (!ref[cand]) { exp_id = cand; break; }
                    }
                    assert(st == K_OK && got_id == exp_id);
                    ref[exp_id] = 1;
                    ref_count++;
                    ref_hint = (exp_id + 1u) % cap;
                }
            } else {
                uint32_t target = (rng >> 8) % cap;
                kstatus_t st = bh_id_allocator_free(&alloc, target);
                if (ref[target]) {
                    assert(st == K_OK);
                    ref[target] = 0;
                    ref_count--;
                } else {
                    assert(st == K_ERR_ALREADY_EXISTS);
                }
            }
        }
    }
}

int main(void) {
    test_id_allocator_basic();
    test_id_allocator_full();
    test_id_allocator_invalid_free();
    test_id_allocator_grow();
    test_id_allocator_wraparound_and_randomized();
    printf("All bh_id_allocator tests passed.\n");
    return 0;
}
