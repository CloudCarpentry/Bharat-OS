#include <stdbool.h>
#include "bharat_config.h"
#include "hal/hal_capabilities.h"
#include "hal/hal_mmu.h"
#include "hal/hal_mm.h"

int hal_mem_get_caps(hal_mem_caps_t *caps) {
    if (!caps) return -1;

    *caps = (hal_mem_caps_t){0};

#if defined(BHARAT_PROFILE_MPU_ONLY) || (defined(BHARAT_ENABLE_MPU) && !defined(BHARAT_ENABLE_MMU))
    caps->model = HAL_MEMORY_MODEL_MPU;
    caps->va_bits = 32;
    caps->pa_bits = 32;
    caps->page_sizes_mask = 0;
    caps->max_mpu_regions = 14;
    caps->page_table_levels = 0;

    caps->supports_nx = true;
    caps->supports_execute_never = true;
    caps->supports_user_no_exec = false;
    caps->supports_asid = false;
    caps->supports_global = false;
    caps->supports_user_mode = true;
    caps->supports_user_kernel_isolation = true;
    caps->supports_write_protect = true;

    caps->supports_hugepages = false;
    caps->supports_dirty_accessed = false;
    caps->supports_iommu = false;
    caps->supports_tlb_shootdown = false;
    caps->supports_range_invalidate = false;
    caps->supports_dma_mapping = false;
    caps->supports_guard_pages = false;
    caps->supports_copy_user_validation = false;
#else
    caps->model = HAL_MEMORY_MODEL_MMU_LITE;
    caps->va_bits = 32;
    caps->pa_bits = 32;
    caps->page_sizes_mask = HAL_PAGE_SIZE_4K;

    caps->supports_nx = true;
    caps->supports_execute_never = true;
    caps->supports_user_no_exec = false;
    caps->supports_asid = false;
    caps->supports_global = true;
    caps->supports_user_mode = true;
    caps->supports_user_kernel_isolation = true;
    caps->supports_write_protect = true;

    caps->supports_hugepages = false;
    caps->supports_dirty_accessed = false;
    caps->supports_iommu = false;
    caps->supports_tlb_shootdown = true;
    caps->supports_range_invalidate = false;
    caps->supports_dma_mapping = false;
    caps->supports_guard_pages = false;
    caps->supports_copy_user_validation = false;

    caps->page_table_levels = 2;
#endif

    return 0;
}

// Required by pmm.c (pmm_register_region)
void hal_mm_get_zone_limits(hal_mm_zone_limits_t *out) {
    if (!out) return;
    out->dma_low_start = 0;
    out->dma_low_end   = 0;
    out->dma32_start   = 0x20000000UL; /* the lowest RAM of the supported boards */
    out->dma32_end     = 0xFFFFFFFFUL;
    out->normal_start  = 0x20000000UL;
    out->normal_end    = 0xFFFFFFFFUL;
    out->flags = 0;
}

// Required by prot_domain.c (prot_domain_init)
void hal_mm_backend_caps(hal_mm_backend_caps_t *out) {
    if (!out) return;
#if defined(BHARAT_PROFILE_MPU_ONLY) || (defined(BHARAT_ENABLE_MPU) && !defined(BHARAT_ENABLE_MMU))
    out->kind           = HAL_MM_BACKEND_MPU_ONLY;
    out->map_granule    = 64;
    out->protect_granule= 64;
    out->alloc_granule  = 64;
    out->max_regions    = 14; /* the kernel keeps two of the sixteen */
    out->flags          = 1;
#else
    out->kind           = HAL_MM_BACKEND_MMU_LITE;
    out->map_granule    = 4096;
    out->protect_granule= 4096;
    out->alloc_granule  = 4096;
    out->max_regions    = 0;
    out->flags          = 1;
#endif
}


static const hal_arch_capabilities_t g_arm32_caps = {
    .arch_name = "arm32",
    .arch_bits = 32,
    .support_level = BH_ARCH_SUPPORT_BOOT_SUPPORTED,
#if defined(BHARAT_PROFILE_MPU_ONLY) || (defined(BHARAT_ENABLE_MPU) && !defined(BHARAT_ENABLE_MMU))
    .memory_model = BH_MEMORY_MODEL_MPU_ONLY,
#if defined(BHARAT_ARM32_PMSAV8R)
    .has_smp = true,
    .max_supported_cores = 2,
#else
    .has_smp = false,
    .max_supported_cores = 1,
#endif
    .has_irq_controller = true,
    .has_monotonic_timer = true,
    .has_cycle_counter = true,
    .has_dma = false,
    .has_iommu = false,
    .has_cache_ops = false,
    .has_tlb_ops = false
#else
    .memory_model = BH_MEMORY_MODEL_MMU_LITE,
    .has_smp = true,
    .has_irq_controller = true,
    .has_monotonic_timer = true,
    .has_cycle_counter = true,
    .has_dma = true,
    .has_iommu = false,
    .has_cache_ops = true,
    .has_tlb_ops = true,
    .max_supported_cores = 8
#endif
};

const hal_arch_capabilities_t *hal_get_arch_capabilities(void) {
    return &g_arm32_caps;
}

static const hal_memory_caps_t arm32_memory_caps = {
#if defined(BHARAT_PROFILE_MPU_ONLY) || (defined(BHARAT_ENABLE_MPU) && !defined(BHARAT_ENABLE_MMU))
    .supports_mmu_full = false,
    .supports_mmu_lite = false,
    .supports_mpu_only = true,
    .supports_user_kernel_split = true,
    .supports_page_protection = true,
    .supports_execute_disable = true,
    .supports_asid = false,
    .supports_range_tlb_flush = false,
    .min_page_size = 64,
    .max_address_bits = 32
#else
    .supports_mmu_full = false,
    .supports_mmu_lite = true,
    .supports_mpu_only = false,
    .supports_user_kernel_split = true,
    .supports_page_protection = true,
    .supports_execute_disable = true,
    .supports_asid = false,
    .supports_range_tlb_flush = true,
    .min_page_size = 4096,
    .max_address_bits = 32
#endif
};

const hal_memory_caps_t *hal_memory_caps(void) {
    return &arm32_memory_caps;
}

size_t hal_mm_kernel_ranges(const hal_mm_range_t **out) {
#if defined(BHARAT_PROFILE_MPU_ONLY)
    *out = NULL; /* programs only get blocks of their own window */
    return 0U;
#else
    static const hal_mm_range_t ranges[] = {
        {0x08000000U, 0x10000000U}, /* devices */
        {0x3F000000U, 0x40000000U}, /* configuration of the PCI devices */
        {0x40000000U, 0x60000000U}, /* RAM, which the kernel uses at its physical address */
    };
    *out = ranges;
    return sizeof(ranges) / sizeof(ranges[0]);
#endif
}
