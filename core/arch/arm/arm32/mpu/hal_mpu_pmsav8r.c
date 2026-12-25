#include "hal/hal_mpu.h"
#include "hal/hal_pt.h"
#include "bharat_config.h"
#include "hal/hal_discovery.h"
#include "arm32_mpu.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * EL1 memory protection unit of ARMv8-R AArch32 (PMSAv8-32), as in the Cortex-R52.
 *
 * Regions must not overlap: an access that two of them match faults. The kernel's own
 * memory therefore has one region below the block for user programs and one above it.
 * What no region covers is closed to programs, and the kernel reaches it through the
 * background map, which makes the devices above 0x80000000 device memory.
 */
#define PMSA_GRANULE  64U
#define FIXED_REGIONS 2U

#define PRBAR_XN          (1U << 0)
#define PRBAR_AP_USER     (1U << 1)
#define PRBAR_AP_READONLY (1U << 2)
#define PRBAR_SH_INNER    (3U << 3)
#define PRLAR_ENABLE      (1U << 0) /* attribute index 0 */

#define MAIR0_NORMAL_WRITE_BACK 0xFFU

#define SCTLR_M  (1U << 0)
#define SCTLR_C  (1U << 2)
#define SCTLR_I  (1U << 12)
#define SCTLR_BR (1U << 17) /* background map for the kernel */

static hal_mpu_caps_t g_caps;
static uint32_t g_shareability;

static bool write_region(uint32_t region, uint32_t prbar, uint32_t prlar) {
    uint32_t seen_base, seen_limit;
    __asm__ volatile(
        "dsb\n\t"
        "mcr p15, 0, %2, c6, c2, 1\n\t" /* PRSELR */
        "isb\n\t"
        "mcr p15, 0, %5, c6, c3, 1\n\t" /* off while base and limit do not match */
        "isb\n\t"
        "mcr p15, 0, %3, c6, c3, 0\n\t" /* PRBAR */
        "mcr p15, 0, %4, c6, c3, 1\n\t" /* PRLAR */
        "dsb\n\t"
        "isb\n\t"
        "mrc p15, 0, %0, c6, c3, 0\n\t"
        "mrc p15, 0, %1, c6, c3, 1\n\t"
        : "=&r"(seen_base), "=&r"(seen_limit)
        : "r"(region), "r"(prbar), "r"(prlar), "r"(0)
        : "memory");
    return seen_base == prbar && seen_limit == prlar;
}

static uint32_t limit_of(uint32_t base, uint32_t size) {
    return (base + (size - 1U)) & ~(PMSA_GRANULE - 1U);
}

static int pmsav8r_program_region(uint32_t region_id, phys_addr_t base, size_t size, uint32_t flags) {
    if (region_id >= g_caps.max_regions || size < PMSA_GRANULE ||
        (size % PMSA_GRANULE) != 0U || (base % PMSA_GRANULE) != 0U ||
        base > UINT32_MAX || size - 1U > UINT32_MAX - (uint32_t)base) {
        return K_ERR_INVALID_ARG;
    }
    if ((flags & HAL_PT_FLAG_WRITE) != 0U && (flags & HAL_PT_FLAG_READ) == 0U) {
        return K_ERR_INVALID_ARG;
    }
    uint32_t prbar = (uint32_t)base | g_shareability;
    if ((flags & HAL_PT_FLAG_USER) != 0U && (flags & HAL_PT_FLAG_READ) != 0U) {
        prbar |= PRBAR_AP_USER;
    }
    if ((flags & HAL_PT_FLAG_WRITE) == 0U) prbar |= PRBAR_AP_READONLY;
    if ((flags & HAL_PT_FLAG_EXEC) == 0U) prbar |= PRBAR_XN;
    return write_region(region_id, prbar, limit_of((uint32_t)base, (uint32_t)size) | PRLAR_ENABLE)
               ? K_OK : K_ERR_UNSUPPORTED;
}

static int pmsav8r_disable_region(uint32_t region_id) {
    if (region_id >= g_caps.max_regions) return K_ERR_INVALID_ARG;
    return write_region(region_id, 0U, 0U) ? K_OK : K_ERR_UNSUPPORTED;
}

static const hal_mpu_caps_t *pmsav8r_get_caps(void) {
    return &g_caps;
}

static hal_mpu_ops_t g_ops = {
    .program_region = pmsav8r_program_region,
    .disable_region = pmsav8r_disable_region,
    .get_caps = pmsav8r_get_caps,
};

uint32_t arm32_mpu_enable_local(void) {
    uint32_t mpuir;
    __asm__ volatile("mrc p15, 0, %0, c0, c0, 4" : "=r"(mpuir));
    uint32_t regions = (mpuir >> 8) & 0xFFU;
    const system_topology_t *topology = &hal_get_system_discovery()->topology;
    const uint32_t user_end = BHARAT_USER_IMAGE_BASE + BHARAT_MPU_USER_SIZE;
    const uint32_t ram_base = (uint32_t)topology->mem_regions[0].base;
    const uint32_t ram_end = ram_base + (uint32_t)topology->mem_regions[0].size;
    if (regions <= FIXED_REGIONS || ram_base >= BHARAT_USER_IMAGE_BASE || ram_end <= user_end) {
        return 0U;
    }

    for (uint32_t i = 0; i < regions; ++i) {
        if (!write_region(i, 0U, 0U)) return 0U;
    }
    /* The Cortex-R52 does not keep the data caches of its cores coherent, so they stay
     * off as soon as several of them share memory. */
    const bool shared = topology->cpu_count > 1U;
    const uint32_t enable = SCTLR_M | SCTLR_I | SCTLR_BR | (shared ? 0U : SCTLR_C);
    g_shareability = shared ? PRBAR_SH_INNER : 0U;
    if (!write_region(regions - 1U, ram_base | g_shareability,
                      limit_of(ram_base, BHARAT_USER_IMAGE_BASE - ram_base) | PRLAR_ENABLE) ||
        !write_region(regions - 2U, user_end | g_shareability,
                      limit_of(user_end, ram_end - user_end) | PRLAR_ENABLE)) {
        return 0U;
    }

    uint32_t sctlr;
    __asm__ volatile(
        "mcr p15, 0, %1, c10, c2, 0\n\t" /* MAIR0 */
        "mcr p15, 0, %2, c7, c5, 0\n\t"  /* ICIALLU */
        "dsb\n\t"
        "isb\n\t"
        "mrc p15, 0, %0, c1, c0, 0\n\t"
        "orr %0, %0, %3\n\t"
        "mcr p15, 0, %0, c1, c0, 0\n\t"
        "isb\n\t"
        : "=&r"(sctlr)
        : "r"(MAIR0_NORMAL_WRITE_BACK), "r"(0), "r"(enable)
        : "memory");

    return regions - FIXED_REGIONS;
}

void hal_mpu_init(void) {
    uint32_t regions = arm32_mpu_enable_local();
    if (regions != 0U) {
        g_caps = (hal_mpu_caps_t){
            .max_regions = regions,
            .min_region_alignment = PMSA_GRANULE,
        };
        hal_mpu_register_ops(&g_ops);
    }
}
