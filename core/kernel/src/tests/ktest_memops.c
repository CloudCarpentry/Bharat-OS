#include "hal/hal_memops.h"
#include <tests/ktest.h>
#include <stdint.h>
#include <stddef.h>

#define TEST_BUF_SIZE 128

static uint8_t buf1[TEST_BUF_SIZE] __attribute__((aligned(16)));
static uint8_t buf2[TEST_BUF_SIZE] __attribute__((aligned(16)));

static int test_memcpy_aligned(void) {
    for (int i = 0; i < TEST_BUF_SIZE; i++) buf1[i] = (uint8_t)i;
    hal_memset_scalar(buf2, 0, TEST_BUF_SIZE);

    hal_memcpy(buf2, buf1, 64, BH_MEMCTX_F_DEFAULT);
    for (int i = 0; i < 64; i++) {
        if (buf2[i] != (uint8_t)i) return -1;
    }
    for (int i = 64; i < TEST_BUF_SIZE; i++) {
        if (buf2[i] != 0) return -2;
    }
    return 0;
}

static int test_memcpy_unaligned(void) {
    for (int i = 0; i < TEST_BUF_SIZE; i++) buf1[i] = (uint8_t)i;
    hal_memset_scalar(buf2, 0, TEST_BUF_SIZE);

    // Unaligned src and dst
    hal_memcpy(buf2 + 1, buf1 + 3, 15, BH_MEMCTX_F_DEFAULT);
    for (int i = 0; i < 15; i++) {
        if (buf2[i + 1] != (uint8_t)(i + 3)) return -1;
    }
    return 0;
}

/* Each way to lie in memory, and sizes around those that a backend treats differently */
static int test_memcpy_every_offset(void) {
    static const size_t sizes[] = {0, 1, 7, 8, 9, 15, 16, 17, 24, 31, 33, 63, 64, 65, 79, 95};
    for (size_t i = 0; i < TEST_BUF_SIZE; i++) buf1[i] = (uint8_t)(i + 1U);
    for (size_t to = 0; to < 16U; to++) {
        for (size_t from = 0; from < 16U; from++) {
            for (size_t k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++) {
                hal_memset_scalar(buf2, 0, TEST_BUF_SIZE);
                hal_memcpy(buf2 + to, buf1 + from, sizes[k], BH_MEMCTX_F_DEFAULT);
                for (size_t i = 0; i < TEST_BUF_SIZE; i++) {
                    const bool copied = i >= to && i < to + sizes[k];
                    if (buf2[i] != (copied ? (uint8_t)(i - to + from + 1U) : 0U)) return -1;
                }
            }
        }
    }
    return 0;
}

static int test_memset_aligned(void) {
    hal_memset_scalar(buf1, 0, TEST_BUF_SIZE);
    hal_memset(buf1, 0xAA, 64, BH_MEMCTX_F_DEFAULT);
    for (int i = 0; i < 64; i++) {
        if (buf1[i] != 0xAA) return -1;
    }
    for (int i = 64; i < TEST_BUF_SIZE; i++) {
        if (buf1[i] != 0) return -2;
    }
    return 0;
}

static int test_memset_unaligned(void) {
    hal_memset_scalar(buf1, 0, TEST_BUF_SIZE);
    hal_memset(buf1 + 1, 0xBB, 7, BH_MEMCTX_F_DEFAULT);
    if (buf1[0] != 0) return -1;
    for (int i = 1; i < 8; i++) {
        if (buf1[i] != 0xBB) return -2;
    }
    if (buf1[8] != 0) return -3;
    return 0;
}

static int test_memmove_overlapping_forward(void) {
    for (int i = 0; i < 32; i++) buf1[i] = (uint8_t)i;
    // Copy [0..15] to [5..20] - overlap
    hal_memmove(buf1 + 5, buf1, 16, BH_MEMCTX_F_DEFAULT);
    for (int i = 0; i < 16; i++) {
        if (buf1[i + 5] != (uint8_t)i) return -1;
    }
    return 0;
}

static int test_memmove_overlapping_backward(void) {
    for (int i = 0; i < 32; i++) buf1[i] = (uint8_t)i;
    // Copy [5..20] to [0..15] - overlap
    hal_memmove(buf1, buf1 + 5, 16, BH_MEMCTX_F_DEFAULT);
    for (int i = 0; i < 16; i++) {
        if (buf1[i] != (uint8_t)(i + 5)) return -1;
    }
    return 0;
}

static int test_memops_zero_length(void) {
    uint8_t b = 0xFF;
    hal_memcpy(&b, buf1, 0, BH_MEMCTX_F_DEFAULT);
    if (b != 0xFF) return -1;
    hal_memset(&b, 0, 0, BH_MEMCTX_F_DEFAULT);
    if (b != 0xFF) return -2;
    hal_memmove(&b, buf1, 0, BH_MEMCTX_F_DEFAULT);
    if (b != 0xFF) return -3;
    return 0;
}

static int ktest_memops_run(void) {
    if (test_memcpy_aligned() != 0) return -1;
    if (test_memcpy_unaligned() != 0) return -2;
    if (test_memset_aligned() != 0) return -3;
    if (test_memset_unaligned() != 0) return -4;
    if (test_memmove_overlapping_forward() != 0) return -5;
    if (test_memmove_overlapping_backward() != 0) return -6;
    if (test_memops_zero_length() != 0) return -7;
    if (test_memcpy_every_offset() != 0) return -8;
    return 0;
}

REGISTER_BOOT_SELFTEST("arch_memops", "arch", ktest_memops_run, BOOT_TEST_STAGE_RUNTIME, BOOT_TEST_MANDATORY, 0, false)
