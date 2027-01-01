#include <bharat/kernel/ds/bh_bitmap.h>
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static void test_bitmap_basic(void) {
    uint8_t storage[2]; // 16 bits
    bh_bitmap_t bitmap;
    kstatus_t status = bh_bitmap_init(&bitmap, storage, 16);
    assert(status == K_OK);

    assert(!bh_bitmap_test(&bitmap, 0));
    bh_bitmap_set(&bitmap, 0);
    assert(bh_bitmap_test(&bitmap, 0));

    bh_bitmap_set(&bitmap, 10);
    assert(bh_bitmap_test(&bitmap, 10));
    assert(!bh_bitmap_test(&bitmap, 11));

    bh_bitmap_clear(&bitmap, 0);
    assert(!bh_bitmap_test(&bitmap, 0));

    size_t first_clear = 0;
    status = bh_bitmap_find_first_clear(&bitmap, &first_clear);
    assert(status == K_OK);
    assert(first_clear == 0);

    size_t first_set = 0;
    status = bh_bitmap_find_first_set(&bitmap, &first_set);
    assert(status == K_OK);
    assert(first_set == 10);

    bh_bitmap_set_range(&bitmap, 2, 4); // set 2, 3, 4, 5
    assert(bh_bitmap_test(&bitmap, 2));
    assert(bh_bitmap_test(&bitmap, 5));
    assert(!bh_bitmap_test(&bitmap, 6));

    bh_bitmap_clear_range(&bitmap, 10, 1);
    assert(!bh_bitmap_test(&bitmap, 10));

    // Test out of bounds
    assert(bh_bitmap_set(&bitmap, 16) == K_ERR_INVALID_ARG);
    assert(!bh_bitmap_test(&bitmap, 16));
}

static void test_bitmap_edge_and_overflow(void) {
    uint8_t buf[16];
    bh_bitmap_t bm;
    size_t out = 999;

    // Invalid args
    assert(bh_bitmap_init(NULL, buf, 8) == K_ERR_INVALID_ARG);
    assert(bh_bitmap_init(&bm, NULL, 8) == K_ERR_INVALID_ARG);
    assert(bh_bitmap_find_first_clear(NULL, &out) == K_ERR_INVALID_ARG);
    assert(bh_bitmap_find_first_set(NULL, &out) == K_ERR_INVALID_ARG);

    // Zero-size bitmap
    assert(bh_bitmap_init(&bm, buf, 0) == K_OK);
    assert(bh_bitmap_find_first_clear(&bm, &out) == K_ERR_NOT_FOUND);
    assert(bh_bitmap_find_first_set(&bm, &out) == K_ERR_NOT_FOUND);
    assert(bh_bitmap_set(&bm, 0) == K_ERR_INVALID_ARG);
    assert(bh_bitmap_clear(&bm, 0) == K_ERR_INVALID_ARG);
    assert(bh_bitmap_set_range(&bm, 0, 0) == K_OK);
    assert(bh_bitmap_set_range(&bm, 0, 1) == K_ERR_INVALID_ARG);

    // Integer overflow in set_range / clear_range
    assert(bh_bitmap_init(&bm, buf, 32) == K_OK);
    assert(bh_bitmap_set(&bm, 3) == K_OK);
    assert(bh_bitmap_set_range(&bm, 10, (size_t)-5) == K_ERR_INVALID_ARG);
    assert(bh_bitmap_clear_range(&bm, 10, (size_t)-5) == K_ERR_INVALID_ARG);
    assert(bh_bitmap_set_range(&bm, (size_t)-2, 4) == K_ERR_INVALID_ARG);
    // Failed operations must preserve state
    assert(bh_bitmap_test(&bm, 3) == true);
    assert(bh_bitmap_test(&bm, 10) == false);
}

static void test_bitmap_unaligned_and_tail_bits(void) {
    // Unaligned storage offsets 0..7 and non-byte-aligned sizes
    uint8_t backing[48];
    for (size_t offset = 0; offset < 8; offset++) {
        for (size_t size_bits = 1; size_bits <= 75; size_bits++) {
            memset(backing, 0xA5, sizeof(backing));
            uint8_t *storage = backing + offset;
            size_t num_bytes = (size_bits + 7u) / 8u;

            // Pre-poison unused tail bits in final byte to ensure they are ignored
            bh_bitmap_t bm;
            assert(bh_bitmap_init(&bm, storage, size_bits) == K_OK);
            if ((size_bits % 8u) != 0u) {
                storage[num_bytes - 1u] |= (uint8_t)(0xFFu << (size_bits % 8u));
            }

            // Empty: first clear is 0, first set is NOT_FOUND (tail bits ignored!)
            size_t idx = 0;
            assert(bh_bitmap_find_first_clear(&bm, &idx) == K_OK && idx == 0);
            assert(bh_bitmap_find_first_set(&bm, &idx) == K_ERR_NOT_FOUND);

            // Set only the last valid bit
            assert(bh_bitmap_set(&bm, size_bits - 1u) == K_OK);
            assert(bh_bitmap_find_first_set(&bm, &idx) == K_OK && idx == size_bits - 1u);

            // Fill entire bitmap, clear tail bits in storage to 0 to test find_first_clear ignores them
            assert(bh_bitmap_set_range(&bm, 0, size_bits) == K_OK);
            if ((size_bits % 8u) != 0u) {
                storage[num_bytes - 1u] &= (uint8_t)((1u << (size_bits % 8u)) - 1u);
            }
            assert(bh_bitmap_find_first_clear(&bm, &idx) == K_ERR_NOT_FOUND);

            // Guard byte after storage must remain untouched (0xA5)
            assert(backing[offset + num_bytes] == 0xA5);
            if (offset > 0) {
                assert(backing[offset - 1u] == 0xA5);
            }
        }
    }
}

static void test_bitmap_randomized_reference_model(void) {
    uint8_t backing[128];
    uint8_t ref[256];
    uint32_t rng = 0xCAFEBABEu;

    for (size_t trial = 0; trial < 200; trial++) {
        rng = rng * 1664525u + 1013904223u;
        size_t offset = rng & 7u;
        size_t size_bits = 1u + ((rng >> 3) % 200u);

        bh_bitmap_t bm;
        assert(bh_bitmap_init(&bm, backing + offset, size_bits) == K_OK);
        memset(ref, 0, size_bits);

        for (int step = 0; step < 50; step++) {
            rng = rng * 1664525u + 1013904223u;
            int op = (int)(rng % 4u);
            size_t a = (rng >> 4) % size_bits;
            size_t b = (rng >> 12) % (size_bits - a + 1u);

            if (op == 0) {
                assert(bh_bitmap_set(&bm, a) == K_OK);
                ref[a] = 1;
            } else if (op == 1) {
                assert(bh_bitmap_clear(&bm, a) == K_OK);
                ref[a] = 0;
            } else if (op == 2) {
                assert(bh_bitmap_set_range(&bm, a, b) == K_OK);
                for (size_t k = 0; k < b; k++) ref[a + k] = 1;
            } else {
                assert(bh_bitmap_clear_range(&bm, a, b) == K_OK);
                for (size_t k = 0; k < b; k++) ref[a + k] = 0;
            }

            size_t got_clear = 0, exp_clear = size_bits;
            for (size_t k = 0; k < size_bits; k++) {
                if (ref[k] == 0) { exp_clear = k; break; }
            }
            kstatus_t st_c = bh_bitmap_find_first_clear(&bm, &got_clear);
            if (exp_clear == size_bits) {
                assert(st_c == K_ERR_NOT_FOUND);
            } else {
                assert(st_c == K_OK && got_clear == exp_clear);
            }

            size_t got_set = 0, exp_set = size_bits;
            for (size_t k = 0; k < size_bits; k++) {
                if (ref[k] == 1) { exp_set = k; break; }
            }
            kstatus_t st_s = bh_bitmap_find_first_set(&bm, &got_set);
            if (exp_set == size_bits) {
                assert(st_s == K_ERR_NOT_FOUND);
            } else {
                assert(st_s == K_OK && got_set == exp_set);
            }
        }
    }
}

static void test_bitmap_find_clear_range(void) {
    uint8_t backing[40];
    bh_bitmap_t bm;
    size_t bit = 0;

    assert(bh_bitmap_init(&bm, backing, 256) == K_OK);
    assert(bh_bitmap_find_clear_range(NULL, 0, 1, 1, 0, &bit) == K_ERR_INVALID_ARG);
    assert(bh_bitmap_find_clear_range(&bm, 0, 1, 1, 0, NULL) == K_ERR_INVALID_ARG);
    assert(bh_bitmap_find_clear_range(&bm, 0, 0, 1, 0, &bit) == K_ERR_INVALID_ARG);
    assert(bh_bitmap_find_clear_range(&bm, 0, 1, 0, 0, &bit) == K_ERR_INVALID_ARG);
    assert(bh_bitmap_find_clear_range(&bm, 0, 1, 3, 0, &bit) == K_ERR_INVALID_ARG);

    /* Values near the top of size_t must not wrap */
    const size_t top = ((size_t)-1 >> 1) + 1u;
    assert(bh_bitmap_find_clear_range(&bm, 0, (size_t)-1, 1, 0, &bit) == K_ERR_NOT_FOUND);
    assert(bh_bitmap_find_clear_range(&bm, (size_t)-1, 1, 1, 0, &bit) == K_ERR_NOT_FOUND);
    assert(bh_bitmap_find_clear_range(&bm, 0, 1, top, 1, &bit) == K_ERR_NOT_FOUND);
    assert(bh_bitmap_find_clear_range(&bm, 0, 1, top, top - 5u, &bit) == K_OK && bit == 5);

    assert(!bh_bitmap_range_is_clear(&bm, 0, 257) && !bh_bitmap_range_is_set(&bm, 257, 0));
    assert(!bh_bitmap_range_is_clear(&bm, 8, (size_t)-1));
    assert(bh_bitmap_range_is_clear(&bm, 256, 0) && bh_bitmap_range_is_set(&bm, 256, 0));

    uint8_t ref[256];
    uint32_t rng = 7u;
    for (int round = 0; round < 20000; round++) {
        rng = rng * 1664525u + 1013904223u;
        const size_t offset = (rng >> 5) & 7u;
        const size_t size = 1u + ((rng >> 9) % 256u);
        assert(bh_bitmap_init(&bm, backing + offset, size) == K_OK);
        /* Bits behind the end must not count */
        if ((size % 8u) != 0u) {
            backing[offset + size / 8u] = (rng & 1u) ? (uint8_t)(0xFFu << (size % 8u)) : 0u;
        }
        memset(ref, 0, sizeof(ref));
        for (uint32_t i = 0; i < (round & 15u); i++) {
            rng = rng * 1664525u + 1013904223u;
            const size_t a = (rng >> 8) % size;
            size_t n = 1u + ((rng >> 20) % 24u);
            if (n > size - a) n = size - a;
            assert(bh_bitmap_set_range(&bm, a, n) == K_OK);
            memset(ref + a, 1, n);
        }
        rng = rng * 1664525u + 1013904223u;
        const size_t start = (rng >> 4) % (size + 1u);
        const size_t count = 1u + ((rng >> 13) % ((round & 1u) ? 90u : 8u));
        const size_t align = (size_t)1u << ((rng >> 21) % 6u);
        const size_t align_offset = (rng >> 25) % 70u;

        size_t expected = size;
        for (size_t p = start; p < size && expected == size; p++) {
            if (((p + align_offset) % align) != 0u || count > size - p) continue;
            size_t k = 0;
            while (k < count && ref[p + k] == 0) k++;
            if (k == count) expected = p;
        }
        const kstatus_t st = bh_bitmap_find_clear_range(&bm, start, count, align,
                                                        align_offset, &bit);
        if (expected == size) {
            assert(st == K_ERR_NOT_FOUND);
        } else {
            assert(st == K_OK && bit == expected);
        }

        if (count <= size - start) {
            size_t set = 0;
            for (size_t k = 0; k < count; k++) set += ref[start + k];
            assert(bh_bitmap_range_is_set(&bm, start, count) == (set == count));
            assert(bh_bitmap_range_is_clear(&bm, start, count) == (set == 0));
        }
    }
}

int main(void) {
    test_bitmap_basic();
    test_bitmap_edge_and_overflow();
    test_bitmap_unaligned_and_tail_bits();
    test_bitmap_randomized_reference_model();
    test_bitmap_find_clear_range();
    printf("All bh_bitmap tests passed.\n");
    return 0;
}
