#include <stdio.h>
#include <assert.h>
#include <string.h>
#include "mm/dma_grant.h"
#include "kernel/status.h"
#include "mm/iommu.h"

// Mocks
static bool g_iommu_avail = false;
#ifndef BHARAT_HOST_TEST_STUB
bool iommu_available(void) { return g_iommu_avail; }
kstatus_t iommu_map(bh_iommu_domain_t *d, uint64_t iova, uint64_t pa, size_t len, uint32_t flags) {
    (void)d; (void)iova; (void)pa; (void)len; (void)flags; return K_OK;
}
kstatus_t iommu_unmap(bh_iommu_domain_t *d, uint64_t iova, size_t len) {
    (void)d; (void)iova; (void)len; return K_OK;
}
#endif

// Mock for console
void console_write_raw(const char *s, size_t len) { (void)s; (void)len; }

void test_dma_grant_lifecycle(void) {
    printf("Testing DMA grant lifecycle...\n");

    bh_dma_grant_create_args_t args = {0};
    args.paddr = 0x1000;
    args.iova = 0x1000;
    args.length = 0x1000;
    args.owner_id = 1;
    args.device_id = 2;

    bh_dma_grant_id_t grant;
    bh_dma_grant_state_t state;

    // Test creation
    kstatus_t status = bh_dma_grant_create(&args, &grant);
    assert(status == K_OK);
    bh_dma_grant_get_state(grant, &state);
    assert(state == BH_DMA_GRANT_CREATED);

    // Test mapping with IOMMU off (direct allowed)
    g_iommu_avail = false;
    status = bh_dma_grant_map(grant);
    assert(status == K_OK);
    bh_dma_grant_get_state(grant, &state);
    assert(state == BH_DMA_GRANT_MAPPED);

    // Test activation
    status = bh_dma_grant_activate(grant);
    assert(status == K_OK);
    bh_dma_grant_get_state(grant, &state);
    assert(state == BH_DMA_GRANT_ACTIVE);

    // Test revocation
    status = bh_dma_grant_revoke(grant, 0);
    assert(status == K_OK);
    bh_dma_grant_get_state(grant, &state);
    assert(state == BH_DMA_GRANT_REVOKED);

    // Test destruction
    status = bh_dma_grant_destroy(grant);
    assert(status == K_OK);

    // Test mapping with IOMMU off and translation required (should fail)
    args.iova = 0x2000; // Translation required
    status = bh_dma_grant_create(&args, &grant);
    assert(status == K_OK);
    status = bh_dma_grant_map(grant);
    assert(status == K_ERR_UNSUPPORTED);

    // Clean up second grant
    assert(bh_dma_grant_destroy(grant) == K_OK);

    printf("DMA grant lifecycle tests passed!\n");
}

void test_dma_grant_exhaustion_and_reuse(void) {
    printf("Testing DMA grant exhaustion and reuse...\n");
    bh_dma_grant_create_args_t args = {0};
    args.paddr = 0x4000;
    args.iova = 0x4000;
    args.length = 0x1000;
    args.owner_id = 1;
    args.device_id = 3;

    bh_dma_grant_id_t grants[256];
    for (int i = 0; i < 256; i++) {
        assert(bh_dma_grant_create(&args, &grants[i]) == K_OK);
    }

    bh_dma_grant_id_t extra = 0;
    assert(bh_dma_grant_create(&args, &extra) == K_ERR_NO_MEMORY);

    /* Free a middle slot and verify reuse + double-destroy rejection */
    assert(bh_dma_grant_destroy(grants[137]) == K_OK);
    assert(bh_dma_grant_destroy(grants[137]) == K_ERR_INVALID_ARG);
    assert(bh_dma_grant_create(&args, &extra) == K_OK);
    assert(extra == grants[137]);

    for (int i = 0; i < 256; i++) {
        assert(bh_dma_grant_destroy(grants[i]) == K_OK);
    }
    printf("DMA grant exhaustion and reuse tests passed!\n");
}

int main() {
    test_dma_grant_lifecycle();
    test_dma_grant_exhaustion_and_reuse();
    return 0;
}
