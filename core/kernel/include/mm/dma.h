#ifndef BHARAT_MM_DMA_H
#define BHARAT_MM_DMA_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "../../include/spinlock.h"
#include "mm/iommu.h"
#include "mm/pmm.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    DMA_MAP_TO_DEVICE = 0,
    DMA_MAP_FROM_DEVICE,
    DMA_MAP_BIDIRECTIONAL,
} dma_direction_t;

typedef enum {
    DMA_ALLOC_NONE      = 0u,
    DMA_ALLOC_COHERENT  = 1u << 0,
    DMA_ALLOC_DMA32     = 1u << 1,
    DMA_ALLOC_ZERO      = 1u << 2,
} dma_alloc_flags_t;


// Forward declaration of IOMMU backend ops
typedef struct iommu_ops iommu_ops_t;

// IOVA Domain (I/O Virtual Address Space)
typedef struct iova_domain {
    uint64_t id;
    uint64_t base;
    uint64_t limit;
    spinlock_t lock;
    void *allocator_data; // Private to iova.c

    const iommu_ops_t *iommu; // Binding to physical IOMMU backend (VT-d, SMMU, etc)
    void *iommu_hw_state;     // Hardware context table pointer
    iommu_domain_t *generic_domain;
} iova_domain_t;

typedef struct dma_buffer {
    void *cpu_addr;
    uint64_t phys_addr;
    uint64_t iova;
    size_t size;
    uint32_t flags;

    // Pin Accounting
    uint64_t pin_count;
    uint64_t owner_as_id; // Address space ID owning the pinned memory

    // Binding
    iova_domain_t *domain;
    dma_direction_t active_dir;
    bool mapped_to_device;
    bool owned_by_device;
    bool mapped_by_capability; /* revoking that capability unmaps the buffer */
    uint32_t in_call;          /* one call at a time may change the buffer */

    struct dma_buffer *next;

    // Physical allocation
    pmm_block_t allocation;
} dma_buffer_t;

// Pin Budgets
#define DMA_MAX_PIN_BYTES_PER_PROCESS (64ULL * 1024ULL * 1024ULL) // 64MB default quota

// Accounting global struct (can be embedded in `vm_address_space_t` eventually)
int dma_account_pin(uint64_t as_id, size_t bytes);
void dma_account_unpin(uint64_t as_id, size_t bytes);

int dma_buffer_alloc(size_t size, uint32_t flags, dma_buffer_t **out);
int dma_buffer_pin(dma_buffer_t *buffer, uint64_t as_id);
int dma_buffer_unpin(dma_buffer_t *buffer);
int dma_buffer_free(dma_buffer_t *buffer);

/*
 * IOVA domains. The addresses of [base, limit) in whole pages, without address 0.
 *
 * A domain costs two bits per page. One domain is limited to IOVA_DOMAIN_MAX_PAGES (1 GiB with
 * 4 KiB pages, 64 KiB of bitmaps); more is refused, not cut. Its creator owns it, and also owns
 * iommu_hw_state and generic_domain, which destroying the domain does not touch.
 *
 * All calls may be made from any CPU, but not from interrupt context. In a build without
 * BHARAT_ENABLE_IOMMU they all return K_ERR_UNSUPPORTED.
 */
#define IOVA_DOMAIN_MAX_METADATA_BYTES (64U * 1024U)
#define IOVA_DOMAIN_MAX_PAGES (IOVA_DOMAIN_MAX_METADATA_BYTES * 4U)
#define IOVA_DOMAIN_MAX_RESERVED 4U

/* K_ERR_UNSUPPORTED if the range is larger than IOVA_DOMAIN_MAX_PAGES. */
int iova_domain_create(uint64_t base, uint64_t limit, iova_domain_t **out_domain);
/* K_ERR_BUSY, with nothing changed, while an address is allocated. On success the caller must
 * have made sure that nobody else still uses the pointer. */
int iova_domain_destroy(iova_domain_t *domain);
/* Never hand out these addresses, such as the window for interrupt messages. For the life of
 * the domain. The part outside the domain is ignored. K_ERR_BUSY if any of it is in use. */
int iova_domain_reserve(iova_domain_t *domain, uint64_t base, uint64_t size);
int iova_alloc(iova_domain_t *domain, size_t size, uint64_t *out_iova);
/* alignment is a power of two in bytes. K_ERR_NO_RESOURCES if no free range fits. */
int iova_alloc_aligned(iova_domain_t *domain, size_t size, uint64_t alignment,
                       uint64_t *out_iova);
/* Makes the address available again, so the unmap must have succeeded first. Only a whole
 * allocation can be freed: K_ERR_NOT_FOUND, with nothing changed, for anything else. */
int iova_free(iova_domain_t *domain, uint64_t iova, size_t size);

/*
 * Binding only picks the address. The device gets access in dma_buffer_map_device().
 * mapped_to_device stays true until the IOMMU has confirmed the end of the access. If mapping
 * fails and cannot be undone, or unmapping fails, the buffer therefore keeps its address and
 * its memory, cannot be freed, and dma_buffer_unmap_device() can be called again.
 * K_ERR_BUSY if another call on the same buffer is running.
 */
int dma_buffer_bind_domain(dma_buffer_t *buffer, iova_domain_t *domain);
int dma_buffer_map_device(uint64_t device_id, dma_buffer_t *buffer, dma_direction_t dir);
int dma_buffer_unmap_device(uint64_t device_id, dma_buffer_t *buffer, dma_direction_t dir);
void dma_sync_for_device(dma_buffer_t *buffer, dma_direction_t dir);
void dma_sync_for_cpu(dma_buffer_t *buffer, dma_direction_t dir);


struct dma_caps {
    uint64_t dma_mask;
    uint64_t max_segment_size;
    size_t   alignment;
    bool     coherent;
    bool     require_isolation;
    bool     allow_bypass;
    bool     allow_identity;
    bool     require_contiguous;
};

typedef struct dma_mapping {
    iommu_device_t *dev;
    void *cpu_addr;
    uint64_t dma_addr;
    uint64_t phys_addr;
    size_t len;
    dma_direction_t dir;
    dma_translation_mode_t mode;
    bool coherent;
    bool bounced;
    struct dma_mapping *next;
} dma_mapping_t;

int dma_map_buffer(iommu_device_t *dev, void *cpu_addr, uint64_t phys_addr, size_t len,
                   dma_direction_t dir, dma_mapping_t **out_mapping);

int dma_unmap_buffer(dma_mapping_t *mapping);

void *dma_alloc_coherent(iommu_device_t *dev, size_t len, uint64_t *dma_addr_out, dma_mapping_t **out_mapping);
void dma_free_coherent(dma_mapping_t *mapping);

#ifdef __cplusplus
}
#endif

#endif // BHARAT_MM_DMA_H
