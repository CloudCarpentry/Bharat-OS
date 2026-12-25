#include <assert.h>
#include <stdio.h>
#include <string.h>

/* The host configuration has no MPU window, so give the code under test one */
#include "bharat_config.h"
#undef BHARAT_USER_IMAGE_BASE
#undef BHARAT_MPU_USER_SIZE
#define BHARAT_USER_IMAGE_BASE 0x84000000
#define BHARAT_MPU_USER_SIZE 0x100000
#include "../../../../core/kernel/src/mm/mpu_user_window.c"

#define KIB 1024U

static void check_block(const address_space_t *as, uint64_t size) {
    uint64_t base = as->user_base;
    assert(as->user_limit - base + 1U == size);
    assert(base % size == 0U);
    assert(base >= BHARAT_USER_IMAGE_BASE);
    assert(as->user_limit < (uint64_t)BHARAT_USER_IMAGE_BASE + BHARAT_MPU_USER_SIZE);
}

int main(void) {
    address_space_t as[17];
    memset(as, 0, sizeof(as));

    assert(mpu_user_window_claim(NULL, 1) == K_ERR_INVALID_ARG);
    assert(mpu_user_window_claim(&as[0], 0) == K_ERR_INVALID_ARG);
    assert(mpu_user_window_claim(&as[0], BHARAT_MPU_USER_SIZE + 1U) == K_ERR_NO_RESOURCES);

    /* Sizes are rounded up to a power of two and blocks never overlap */
    assert(mpu_user_window_claim(&as[0], 80U * KIB) == K_OK);
    assert(mpu_user_window_claim(&as[1], 1U) == K_OK);
    assert(mpu_user_window_claim(&as[2], 256U * KIB) == K_OK);
    check_block(&as[0], 128U * KIB);
    check_block(&as[1], 64U * KIB);
    check_block(&as[2], 256U * KIB);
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
    assert(mpu_user_window_claim(&as[3], 128U * KIB) == K_OK);
    assert(as[3].user_base == base);
    for (int i = 1; i < 4; ++i) mpu_user_window_release(&as[i]);

    /* The window fills up completely, refuses more, and can be used whole again */
    for (int i = 0; i < 16; ++i) assert(mpu_user_window_claim(&as[i], 64U * KIB) == K_OK);
    assert(mpu_user_window_claim(&as[16], 1U) == K_ERR_NO_RESOURCES);
    for (int i = 0; i < 16; ++i) mpu_user_window_release(&as[i]);
    assert(mpu_user_window_claim(&as[16], BHARAT_MPU_USER_SIZE) == K_OK);
    check_block(&as[16], BHARAT_MPU_USER_SIZE);

    printf("MPU user window tests passed\n");
    return 0;
}
