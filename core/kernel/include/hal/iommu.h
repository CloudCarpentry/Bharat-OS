#ifndef BHARAT_HAL_IOMMU_H
#define BHARAT_HAL_IOMMU_H

#include <stddef.h>
#include <stdint.h>
#include "security/isolation.h"

typedef struct hal_iommu_domain hal_iommu_domain_t;
typedef struct hal_iommu_group hal_iommu_group_t;

typedef struct hal_iommu_ops_legacy {
    int (*init)(void);
    int (*domain_create)(const bharat_iommu_domain_config_t *cfg, hal_iommu_domain_t **out);
    int (*domain_destroy)(hal_iommu_domain_t *domain);
    int (*group_attach)(hal_iommu_group_t *group, hal_iommu_domain_t *domain);
    int (*group_detach)(hal_iommu_group_t *group);
    int (*map)(hal_iommu_domain_t *domain, uint64_t iova, uint64_t phys, size_t size, uint64_t prot);
    int (*unmap)(hal_iommu_domain_t *domain, uint64_t iova, size_t size);
    int (*block_device)(bharat_device_t *dev);
    int (*get_group)(bharat_device_t *dev, hal_iommu_group_t **out_group);
} hal_iommu_ops_legacy_t;

// Backend registration
void hal_iommu_register_ops(hal_iommu_ops_legacy_t *ops);

// Public API
int hal_iommu_init(void);
int hal_iommu_domain_create(const bharat_iommu_domain_config_t *cfg, hal_iommu_domain_t **out);
int hal_iommu_domain_destroy(hal_iommu_domain_t *domain);
int hal_iommu_group_attach(hal_iommu_group_t *group, hal_iommu_domain_t *domain);
int hal_iommu_group_detach(hal_iommu_group_t *group);
/* An error can leave a part mapped. The caller then unmaps the whole range. */
int hal_iommu_map(hal_iommu_domain_t *domain, uint64_t iova, uint64_t phys, size_t size, uint64_t prot);
/* 0 is a promise that the device can no longer reach the range: the translation is gone, its
 * invalidation has completed, and so have the accesses that were under way. The address and the
 * memory are reused after it. Any error means that the device may still reach them. A range that
 * is not mapped, or only in part, is no error, so the call can be repeated. */
int hal_iommu_unmap(hal_iommu_domain_t *domain, uint64_t iova, size_t size);
int hal_iommu_block_device(bharat_device_t *dev);
int hal_iommu_get_group(bharat_device_t *dev, hal_iommu_group_t **out_group);

#endif // BHARAT_HAL_IOMMU_H
