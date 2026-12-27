#include "mm/mpu_user_window.h"

#include <stdbool.h>
#include <stdint.h>

#include "bharat_config.h"
#include "mm/mem_account.h"

#if BHARAT_MPU_USER_SIZE > 0

#define WINDOW_GRANULE 0x10000U
#define WINDOW_GRANULES (BHARAT_MPU_USER_SIZE / WINDOW_GRANULE)

_Static_assert(BHARAT_MPU_USER_SIZE % WINDOW_GRANULE == 0U, "window size");
_Static_assert(WINDOW_GRANULES <= 32U, "window does not fit the bitmap");
_Static_assert(BHARAT_USER_IMAGE_BASE % WINDOW_GRANULE == 0U, "window alignment");

/* A block must be aligned to its size, so it cannot be larger than the alignment of the
 * window. A device with little RAM has a window that is aligned to less than its size. */
#define WINDOW_ALIGNMENT ((uint32_t)BHARAT_USER_IMAGE_BASE & (0U - (uint32_t)BHARAT_USER_IMAGE_BASE))
#define WINDOW_LARGEST_BLOCK \
    (WINDOW_ALIGNMENT < BHARAT_MPU_USER_SIZE ? WINDOW_ALIGNMENT : BHARAT_MPU_USER_SIZE)

/* One bit for each granule in use. Any CPU may claim or release. */
static uint32_t g_window_used;

/* Blocks that capabilities keep, by their first granule. Size and account are written
 * before the first reference exists, and read by whoever drops the last one. */
static uint32_t g_shared_refs[32];
static uint32_t g_shared_granules[32];
static mem_account_t *g_shared_account[32];

static uint32_t block_bits(uint32_t first, uint32_t granules) {
    uint32_t bits = granules == 32U ? UINT32_MAX : (1U << granules) - 1U;
    return bits << first;
}

static kstatus_t take_granules(mem_account_t *account, size_t size, uint32_t *out_first,
                               uint32_t *out_granules) {
    if (size > WINDOW_LARGEST_BLOCK) return K_ERR_NO_RESOURCES;

    uint32_t granules = 1U;
    while ((size_t)granules * WINDOW_GRANULE < size) granules *= 2U;
    kstatus_t status = mem_account_charge(account, (size_t)granules * WINDOW_GRANULE);
    if (status != K_OK) return status;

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
            *out_first = first;
            *out_granules = granules;
            return K_OK;
        }
        first = 0U; /* another CPU changed the bitmap */
    }
    mem_account_uncharge(account, (size_t)granules * WINDOW_GRANULE);
    return K_ERR_NO_RESOURCES;
}

static void give_granules(mem_account_t *account, uint32_t first, uint32_t granules) {
    __atomic_fetch_and(&g_window_used, ~block_bits(first, granules), __ATOMIC_RELEASE);
    mem_account_uncharge(account, (size_t)granules * WINDOW_GRANULE);
}

kstatus_t mpu_user_window_claim(address_space_t *aspace, size_t size) {
    if (!aspace || size == 0U) return K_ERR_INVALID_ARG;
    if (aspace->window_granules != 0U) return K_ERR_BAD_STATE;

    uint32_t first = 0U;
    uint32_t granules = 0U;
    kstatus_t status = take_granules(aspace->account, size, &first, &granules);
    if (status != K_OK) return status;
    aspace->user_base = (uint64_t)BHARAT_USER_IMAGE_BASE + first * WINDOW_GRANULE;
    aspace->user_limit = aspace->user_base + granules * WINDOW_GRANULE - 1U;
    aspace->window_granules = granules;
    return K_OK;
}

bool mpu_user_window_holds(uint64_t base, size_t size) {
    return base >= BHARAT_USER_IMAGE_BASE && size <= BHARAT_MPU_USER_SIZE &&
           base - BHARAT_USER_IMAGE_BASE <= BHARAT_MPU_USER_SIZE - size;
}

kstatus_t mpu_user_window_alloc_shared(mem_account_t *account, size_t size,
                                       uintptr_t *out_base) {
    if (size == 0U || !out_base) return K_ERR_INVALID_ARG;
    uint32_t first = 0U;
    uint32_t granules = 0U;
    kstatus_t status = take_granules(account, size, &first, &granules);
    if (status != K_OK) return status;
    g_shared_granules[first] = granules;
    g_shared_account[first] = mem_account_get(account);
    __atomic_store_n(&g_shared_refs[first], 1U, __ATOMIC_RELEASE);
    *out_base = (uintptr_t)BHARAT_USER_IMAGE_BASE + first * WINDOW_GRANULE;
    return K_OK;
}

/* The count for the shared block at base, or NULL */
static uint32_t *shared_refs(uint64_t base) {
    if (base < BHARAT_USER_IMAGE_BASE || base - BHARAT_USER_IMAGE_BASE >= BHARAT_MPU_USER_SIZE ||
        (base - BHARAT_USER_IMAGE_BASE) % WINDOW_GRANULE != 0U) return NULL;
    uint32_t *refs = &g_shared_refs[(base - BHARAT_USER_IMAGE_BASE) / WINDOW_GRANULE];
    return __atomic_load_n(refs, __ATOMIC_ACQUIRE) != 0U ? refs : NULL;
}

bool mpu_user_window_is_shared(uint64_t base) { return shared_refs(base) != NULL; }

void mpu_user_window_get_shared(uint64_t base) {
    uint32_t *refs = shared_refs(base);
    if (refs) __atomic_fetch_add(refs, 1U, __ATOMIC_RELAXED);
}

void mpu_user_window_put_shared(uint64_t base) {
    uint32_t *refs = shared_refs(base);
    if (!refs) return;
    const uint32_t first = (uint32_t)(refs - g_shared_refs);
    const uint32_t granules = g_shared_granules[first];
    mem_account_t *account = g_shared_account[first];
    if (__atomic_fetch_sub(refs, 1U, __ATOMIC_ACQ_REL) == 1U) {
        give_granules(account, first, granules);
        mem_account_put(account);
    }
}

void mpu_user_window_release(address_space_t *aspace) {
    if (!aspace || aspace->window_granules == 0U) return;
    uint32_t first =
        (uint32_t)((aspace->user_base - BHARAT_USER_IMAGE_BASE) / WINDOW_GRANULE);
    const uint32_t granules = aspace->window_granules;
    aspace->window_granules = 0U;
    aspace->user_limit = aspace->user_base - 1U;
    give_granules(aspace->account, first, granules);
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

bool mpu_user_window_holds(uint64_t base, size_t size) {
    (void)base;
    (void)size;
    return false;
}

kstatus_t mpu_user_window_alloc_shared(mem_account_t *account, size_t size,
                                       uintptr_t *out_base) {
    (void)account;
    (void)size;
    (void)out_base;
    return K_ERR_UNSUPPORTED;
}

bool mpu_user_window_is_shared(uint64_t base) {
    (void)base;
    return false;
}

void mpu_user_window_get_shared(uint64_t base) {
    (void)base;
}

void mpu_user_window_put_shared(uint64_t base) {
    (void)base;
}

#endif
