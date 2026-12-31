#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A device with little RAM: window base 0x80280000 is 512 KiB aligned, while
 * 0x80280000..0x80380000 spans 1 MiB. Absolute-address alignment allows 512 KiB
 * power-of-two blocks and 16 KiB non-power-of-two blocks without window-base caps. */
#include "bharat_config.h"
#undef BHARAT_USER_IMAGE_BASE
#undef BHARAT_MPU_USER_SIZE
#define BHARAT_USER_IMAGE_BASE 0x80280000
#define BHARAT_MPU_USER_SIZE 0x100000
#include "../../../../core/kernel/src/mm/mpu_user_window.c"

#define HALF (BHARAT_MPU_USER_SIZE / 2U)
#define KIB 1024U

void *kmalloc(size_t size) { return malloc(size); }
void kfree(void *p) { free(p); }

int main(void) {
    address_space_t as[10];
    memset(as, 0, sizeof(as));

    /* Power-of-two 1 MiB cannot align inside 0x80280000..0x80380000, while non-pow2 up to 1 MiB fits */
    assert(mpu_user_window_claim(&as[0], BHARAT_MPU_USER_SIZE) == K_ERR_NO_RESOURCES);

    /* Two 512 KiB power-of-two blocks fit with natural alignment */
    for (int i = 0; i < 2; ++i) {
        assert(mpu_user_window_claim(&as[i], HALF) == K_OK);
        assert(as[i].user_base == BHARAT_USER_IMAGE_BASE + (uint64_t)i * HALF);
        assert(as[i].user_base % HALF == 0U && as[i].user_limit == as[i].user_base + HALF - 1U);
    }
    assert(mpu_user_window_claim(&as[2], 1U) == K_ERR_NO_RESOURCES);
    mpu_user_window_release(&as[0]);
    mpu_user_window_release(&as[1]);

    /* 6 x 112 KiB + 128 KiB + 64 KiB = 864 KiB fits inside 1 MiB (and even 896 KiB) */
    for (int i = 0; i < 6; ++i) {
        assert(mpu_user_window_claim(&as[i], 108U * KIB) == K_OK);
        assert(as[i].user_limit - as[i].user_base + 1U == 112U * KIB);
    }
    assert(mpu_user_window_claim(&as[6], 128U * KIB) == K_OK);
    assert(as[6].user_base % (128U * KIB) == 0U);
    assert(mpu_user_window_claim(&as[7], 64U * KIB) == K_OK);
    assert(as[7].user_base % (64U * KIB) == 0U);
    for (int i = 0; i < 8; ++i) mpu_user_window_release(&as[i]);

    printf("small MPU user window tests passed\n");
    return 0;
}
