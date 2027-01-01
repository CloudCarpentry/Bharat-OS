#include "mm/dma.h"
#include "mm.h"
#include "tests/ktest.h"

#define APERTURE_BASE 0x100000U
#define APERTURE_PAGES 64U

/* The address allocator on the real kernel heap. It does not touch an IOMMU, so it says nothing
 * about the hardware. */
static int test_iova_reuse(void) {
    iova_domain_t *domain = NULL;
    if (iova_domain_create(APERTURE_BASE, APERTURE_BASE + APERTURE_PAGES * PAGE_SIZE,
                           &domain) != K_OK) {
        return -1;
    }

    int ret = 0;
    uint64_t big = 0U;
    uint64_t one = 0U;
    /* Ten times the size of the aperture */
    for (uint32_t i = 0U; i < 40U && ret == 0; ++i) {
        if (iova_alloc(domain, 16U * PAGE_SIZE, &big) != K_OK ||
            iova_free(domain, big, 8U * PAGE_SIZE) == K_OK ||
            iova_free(domain, big, 16U * PAGE_SIZE) != K_OK ||
            iova_free(domain, big, 16U * PAGE_SIZE) == K_OK) {
            ret = -2;
        }
    }
    if (ret == 0 && (iova_alloc(domain, APERTURE_PAGES * PAGE_SIZE, &big) != K_OK ||
                     iova_alloc(domain, PAGE_SIZE, &one) == K_OK ||
                     iova_domain_destroy(domain) != K_ERR_BUSY ||
                     iova_free(domain, big, APERTURE_PAGES * PAGE_SIZE) != K_OK)) {
        ret = -3;
    }
    if (ret == 0 && iova_domain_destroy(domain) != K_OK) {
        ret = -4;
    }
    return ret;
}

REGISTER_BOOT_SELFTEST("iova_allocator_reuse", "memory", test_iova_reuse,
                       BOOT_TEST_STAGE_RUNTIME, BOOT_TEST_MANDATORY, 0, false)
