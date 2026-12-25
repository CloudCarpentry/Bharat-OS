#include "mm/mpu_user_window.h"

#include <stdbool.h>
#include <stdint.h>

#include "bharat_config.h"

#if BHARAT_MPU_USER_SIZE > 0

#define WINDOW_GRANULE 0x10000U
#define WINDOW_GRANULES (BHARAT_MPU_USER_SIZE / WINDOW_GRANULE)

_Static_assert(BHARAT_MPU_USER_SIZE % WINDOW_GRANULE == 0U, "window size");
_Static_assert(BHARAT_USER_IMAGE_BASE % BHARAT_MPU_USER_SIZE == 0U, "window alignment");
_Static_assert(WINDOW_GRANULES <= 32U, "window does not fit the bitmap");

/* One bit for each granule in use. Any CPU may claim or release. */
static uint32_t g_window_used;

static uint32_t block_bits(uint32_t first, uint32_t granules) {
    uint32_t bits = granules == 32U ? UINT32_MAX : (1U << granules) - 1U;
    return bits << first;
}

kstatus_t mpu_user_window_claim(address_space_t *aspace, size_t size) {
    if (!aspace || size == 0U) return K_ERR_INVALID_ARG;
    if (aspace->window_granules != 0U) return K_ERR_BAD_STATE;
    if (size > BHARAT_MPU_USER_SIZE) return K_ERR_NO_RESOURCES;

    uint32_t granules = 1U;
    while ((size_t)granules * WINDOW_GRANULE < size) granules *= 2U;

    uint32_t used = __atomic_load_n(&g_window_used, __ATOMIC_ACQUIRE);
    uint32_t first = 0U;
    while (first + granules <= WINDOW_GRANULES) {
        uint32_t bits = block_bits(first, granules);
        if ((used & bits) != 0U) {
            first += granules;
            continue;
        }
        if (__atomic_compare_exchange_n(&g_window_used, &used, used | bits, false,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            aspace->user_base = (uint64_t)BHARAT_USER_IMAGE_BASE + first * WINDOW_GRANULE;
            aspace->user_limit = aspace->user_base + granules * WINDOW_GRANULE - 1U;
            aspace->window_granules = granules;
            return K_OK;
        }
        first = 0U; /* another CPU changed the bitmap */
    }
    return K_ERR_NO_RESOURCES;
}

void mpu_user_window_release(address_space_t *aspace) {
    if (!aspace || aspace->window_granules == 0U) return;
    uint32_t first =
        (uint32_t)((aspace->user_base - BHARAT_USER_IMAGE_BASE) / WINDOW_GRANULE);
    uint32_t bits = block_bits(first, aspace->window_granules);
    aspace->window_granules = 0U;
    aspace->user_limit = aspace->user_base - 1U;
    __atomic_fetch_and(&g_window_used, ~bits, __ATOMIC_RELEASE);
}

#else

kstatus_t mpu_user_window_claim(address_space_t *aspace, size_t size) {
    (void)aspace;
    (void)size;
    return K_ERR_UNSUPPORTED;
}

void mpu_user_window_release(address_space_t *aspace) {
    (void)aspace;
}

#endif
