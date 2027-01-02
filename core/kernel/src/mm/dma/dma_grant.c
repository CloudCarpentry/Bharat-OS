#include "mm/dma_grant.h"
#include "bharat/kernel/ds/bh_id_allocator.h"
#include "kernel/primitive.h"
#include "hal/hal_hw_caps.h"
#include "mm/iommu.h"
#include "lib/base/string.h"

#if defined(BHARAT_COMPACT_RT_PROFILE)
#define MAX_DMA_GRANTS 4
#else
#define MAX_DMA_GRANTS 256
#endif

typedef struct {
    bh_dma_grant_create_args_t args;
    bh_dma_grant_state_t state;
    bool allocated;
} dma_grant_internal_t;

static dma_grant_internal_t g_dma_grants[MAX_DMA_GRANTS];
static uint8_t g_dma_grant_bitmap[(MAX_DMA_GRANTS + 7) / 8];
static bh_id_allocator_t g_dma_grant_allocator;
static bool g_dma_grant_allocator_ready = false;

static void dma_grant_ensure_allocator(void) {
    if (!g_dma_grant_allocator_ready) {
        (void)bh_id_allocator_init(&g_dma_grant_allocator, g_dma_grant_bitmap, MAX_DMA_GRANTS);
        g_dma_grant_allocator_ready = true;
    }
}

kstatus_t bh_dma_grant_create(
    const bh_dma_grant_create_args_t *args,
    bh_dma_grant_id_t *out_grant
) {
    if (!args || !out_grant) return K_ERR_INVALID_ARG;

    dma_grant_ensure_allocator();

    // Check if IOMMU is available
    bool iommu_avail = iommu_available();

    // If no IOMMU, only allow if explicitly permitted by profile/policy
    // For now, we strictly require IOMMU or return unsupported if enforcing.
    if (!iommu_avail) {
        // TODO: Consult profile/policy for fallback allowance
        // For this task, we'll allow creation but it might fail at 'map'
    }

    uint32_t slot = 0;
    if (bh_id_allocator_alloc(&g_dma_grant_allocator, &slot) != K_OK) {
        return K_ERR_NO_MEMORY;
    }

    g_dma_grants[slot].args = *args;
    g_dma_grants[slot].state = BH_DMA_GRANT_CREATED;
    g_dma_grants[slot].allocated = true;
    *out_grant = (bh_dma_grant_id_t)slot;
    return K_OK;
}

kstatus_t bh_dma_grant_map(
    bh_dma_grant_id_t grant
) {
    if (grant >= MAX_DMA_GRANTS || !g_dma_grants[grant].allocated) {
        return K_ERR_INVALID_ARG;
    }

    dma_grant_internal_t *g = &g_dma_grants[grant];
    if (g->state != BH_DMA_GRANT_CREATED) return K_ERR_BAD_STATE;

    if (iommu_available()) {
        // Look up or create a domain for the owner (Simplified for now)
        bh_iommu_domain_t *domain = NULL;
        kstatus_t ret = iommu_map(domain, g->args.iova, g->args.paddr, g->args.length, g->args.flags);
        if (ret != K_OK) {
            g->state = BH_DMA_GRANT_FAILED;
            return ret;
        }
        g->state = BH_DMA_GRANT_MAPPED;
        return K_OK;
    } else {
        // Fallback logic
        // If paddr == iova, it's a direct mapping (unsafe fallback)
        if (g->args.paddr == g->args.iova) {
             g->state = BH_DMA_GRANT_MAPPED;
             return K_OK;
        }
        return K_ERR_UNSUPPORTED;
    }
}

kstatus_t bh_dma_grant_activate(
    bh_dma_grant_id_t grant
) {
    if (grant >= MAX_DMA_GRANTS || !g_dma_grants[grant].allocated) {
        return K_ERR_INVALID_ARG;
    }

    dma_grant_internal_t *g = &g_dma_grants[grant];
    if (g->state != BH_DMA_GRANT_MAPPED) return K_ERR_BAD_STATE;

    g->state = BH_DMA_GRANT_ACTIVE;
    return K_OK;
}

kstatus_t bh_dma_grant_revoke(
    bh_dma_grant_id_t grant,
    uint32_t flags
) {
    (void)flags;
    if (grant >= MAX_DMA_GRANTS || !g_dma_grants[grant].allocated) {
        return K_ERR_INVALID_ARG;
    }

    dma_grant_internal_t *g = &g_dma_grants[grant];
    if (g->state == BH_DMA_GRANT_REVOKED) return K_OK;
    bool mapped = g->state == BH_DMA_GRANT_MAPPED || g->state == BH_DMA_GRANT_ACTIVE ||
                  g->state == BH_DMA_GRANT_REVOKING;
    g->state = BH_DMA_GRANT_REVOKING;

    if (mapped && iommu_available()) {
        bh_iommu_domain_t *domain = NULL;
        kstatus_t ret = iommu_unmap(domain, g->args.iova, g->args.length);
        if (ret != K_OK) {
            return ret; /* The device may still reach the memory: stays REVOKING */
        }
    }

    g->state = BH_DMA_GRANT_REVOKED;
    return K_OK;
}

kstatus_t bh_dma_grant_destroy(
    bh_dma_grant_id_t grant
) {
    if (grant >= MAX_DMA_GRANTS || !g_dma_grants[grant].allocated) {
        return K_ERR_INVALID_ARG;
    }

    dma_grant_internal_t *g = &g_dma_grants[grant];
    if (g->state != BH_DMA_GRANT_REVOKED && g->state != BH_DMA_GRANT_CREATED && g->state != BH_DMA_GRANT_FAILED) {
        return K_ERR_BAD_STATE;
    }

    g->allocated = false;
    (void)bh_id_allocator_free(&g_dma_grant_allocator, (uint32_t)grant);
    return K_OK;
}

kstatus_t bh_dma_grant_get_state(
    bh_dma_grant_id_t grant,
    bh_dma_grant_state_t *out_state
) {
    if (grant >= MAX_DMA_GRANTS || !g_dma_grants[grant].allocated || !out_state) {
        return K_ERR_INVALID_ARG;
    }

    *out_state = g_dma_grants[grant].state;
    return K_OK;
}
