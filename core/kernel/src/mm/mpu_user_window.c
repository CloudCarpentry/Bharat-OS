#include "mm/mpu_user_window.h"

#include <stdbool.h>
#include <stdint.h>

#include "bharat_config.h"
#include "mm/mem_account.h"

#if BHARAT_MPU_USER_SIZE > 0

/*
 * Compact 16 KiB contiguous granule allocator for MPU/PMP user windows.
 *
 * Neither RV32 PMP (which decomposes arbitrary page-aligned ranges via
 * loader_piece() into power-of-two NAPOT regions) nor ARM32 PMSAv8-R
 * (64-byte base/limit regions) requires an entire process window to be
 * rounded up to a power-of-two size or aligned to its full size.
 * Using 16 KiB granules with exact contiguous allocation eliminates
 * power-of-two internal fragmentation and window-base alignment caps.
 */
#define WINDOW_GRANULE 0x4000U
#define WINDOW_GRANULES (BHARAT_MPU_USER_SIZE / WINDOW_GRANULE)

_Static_assert(BHARAT_MPU_USER_SIZE % WINDOW_GRANULE == 0U, "window size");
_Static_assert(WINDOW_GRANULES <= 64U, "window does not fit the bitmap");
_Static_assert(BHARAT_USER_IMAGE_BASE % WINDOW_GRANULE == 0U, "window alignment");

/* 32-bit lock-free guard so RV32 (-Werror=atomic-alignment) never emits 64-bit atomics. */
static uint32_t g_window_lock;
static uint64_t g_window_used;

/* Blocks that capabilities keep, by their first granule. Size and account are written
 * before the first reference exists, and read by whoever drops the last one. */
static uint32_t g_shared_refs[64];
static uint32_t g_shared_granules[64];
static mem_account_t *g_shared_account[64];

static void window_lock(void) {
    while (__atomic_exchange_n(&g_window_lock, 1U, __ATOMIC_ACQUIRE) != 0U) {
        while (__atomic_load_n(&g_window_lock, __ATOMIC_RELAXED) != 0U) {
        }
    }
}

static void window_unlock(void) {
    __atomic_store_n(&g_window_lock, 0U, __ATOMIC_RELEASE);
}

static uint64_t block_bits(uint32_t first, uint32_t granules) {
    uint64_t bits = granules == 64U ? UINT64_MAX : (1ULL << granules) - 1ULL;
    return bits << first;
}

static kstatus_t take_granules(mem_account_t *account, size_t size, uint32_t *out_first,
                               uint32_t *out_granules) {
    if (size == 0U || size > (size_t)BHARAT_MPU_USER_SIZE) {
        return K_ERR_NO_RESOURCES;
    }

    uint32_t granules = (uint32_t)((size - 1U) / WINDOW_GRANULE + 1U);
    if (granules > WINDOW_GRANULES) {
        return K_ERR_NO_RESOURCES;
    }

    /* Power-of-two requests (e.g. 64 KiB / 128 KiB shared or private regions) get
     * natural absolute-address alignment so RV32 PMP maps them in a single region.
     * Non-power-of-two requests (e.g. ELF + stack) pack at 16 KiB granularity. */
    uint32_t align_granules = 1U;
    if ((size & (size - 1U)) == 0U && granules > 1U) {
        align_granules = granules;
    }
    const uint32_t base_granule = (uint32_t)(BHARAT_USER_IMAGE_BASE / WINDOW_GRANULE);

    kstatus_t status = mem_account_charge(account, (size_t)granules * WINDOW_GRANULE);
    if (status != K_OK) {
        return status;
    }

    window_lock();
    uint64_t used = g_window_used;
    uint32_t first = 0U;
    while (first + granules <= WINDOW_GRANULES) {
        uint32_t rem = (base_granule + first) % align_granules;
        if (rem != 0U) {
            first += align_granules - rem;
            continue;
        }
        uint64_t bits = block_bits(first, granules);
        uint64_t conflict = used & bits;
        if (conflict != 0ULL) {
            /* Advance past the highest conflicting granule in this candidate window. */
            uint32_t highest = 63U - (uint32_t)__builtin_clzll(conflict);
            first = highest + 1U;
            continue;
        }
        g_window_used = used | bits;
        window_unlock();
        *out_first = first;
        *out_granules = granules;
        return K_OK;
    }
    window_unlock();
    mem_account_uncharge(account, (size_t)granules * WINDOW_GRANULE);
    return K_ERR_NO_RESOURCES;
}

static void give_granules(mem_account_t *account, uint32_t first, uint32_t granules) {
    window_lock();
    g_window_used &= ~block_bits(first, granules);
    window_unlock();
    mem_account_uncharge(account, (size_t)granules * WINDOW_GRANULE);
}

kstatus_t mpu_user_window_claim(address_space_t *aspace, size_t size) {
    if (!aspace || size == 0U) return K_ERR_INVALID_ARG;
    if (aspace->window_granules != 0U) return K_ERR_BAD_STATE;

    uint32_t first = 0U;
    uint32_t granules = 0U;
    kstatus_t status = take_granules(aspace->account, size, &first, &granules);
    if (status != K_OK) return status;
    aspace->user_base = (uint64_t)BHARAT_USER_IMAGE_BASE + (uint64_t)first * WINDOW_GRANULE;
    aspace->user_limit = aspace->user_base + (uint64_t)granules * WINDOW_GRANULE - 1U;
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
    *out_base = (uintptr_t)((uint64_t)BHARAT_USER_IMAGE_BASE + (uint64_t)first * WINDOW_GRANULE);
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
