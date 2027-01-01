# DMA Layer
- Owns pinning, IOVA domains, cache sync, device-visible mappings.
- May call: PMM and HAL IOMMU.
- Forbidden: Generic VMM internals for device mappings.
- `iova.c`: device addresses. An address is freed only after `hal_iommu_unmap()` has succeeded, see [the lifecycle contract](../../../../../docs/architecture/memory/dma-iommu-lifecycle.md).
