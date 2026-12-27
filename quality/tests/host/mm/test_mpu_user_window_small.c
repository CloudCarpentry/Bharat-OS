#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A device with little RAM: the window is aligned to half of its size only */
#include "bharat_config.h"
#undef BHARAT_USER_IMAGE_BASE
#undef BHARAT_MPU_USER_SIZE
#define BHARAT_USER_IMAGE_BASE 0x80280000
#define BHARAT_MPU_USER_SIZE 0x100000
#include "../../../../core/kernel/src/mm/mpu_user_window.c"

#define HALF (BHARAT_MPU_USER_SIZE / 2U)

void *kmalloc(size_t size) { return malloc(size); }
void kfree(void *p) { free(p); }

int main(void) {
    address_space_t as[3];
    memset(as, 0, sizeof(as));

    /* No block that large can be aligned to its size */
    assert(mpu_user_window_claim(&as[0], HALF + 1U) == K_ERR_NO_RESOURCES);
    assert(mpu_user_window_claim(&as[0], BHARAT_MPU_USER_SIZE) == K_ERR_NO_RESOURCES);

    /* The whole window is used all the same, and every block is aligned */
    for (int i = 0; i < 2; ++i) {
        assert(mpu_user_window_claim(&as[i], HALF) == K_OK);
        assert(as[i].user_base == BHARAT_USER_IMAGE_BASE + (uint64_t)i * HALF);
        assert(as[i].user_base % HALF == 0U && as[i].user_limit == as[i].user_base + HALF - 1U);
    }
    assert(mpu_user_window_claim(&as[2], 1U) == K_ERR_NO_RESOURCES);
    mpu_user_window_release(&as[0]);
    assert(mpu_user_window_claim(&as[2], 1U) == K_OK && as[2].user_base == BHARAT_USER_IMAGE_BASE);

    printf("small MPU user window tests passed\n");
    return 0;
}
