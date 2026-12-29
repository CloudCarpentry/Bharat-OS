#include "hal/hal_iommu.h"
#include "hal/hal_dma.h"
#include "mm/dma.h"
#include "mm.h"
#include "capability.h"
#include "capability/cap_access.h"
#include "sched/sched.h"
#include "mm/physmap.h"
#include "numa.h"
#include "spinlock.h"

// External allocators
extern void *kmalloc(size_t size);
extern void kfree(void *ptr);

static hal_dma_direction_t dma_to_hal_direction(dma_direction_t dir) {
    switch (dir) {
        case DMA_MAP_FROM_DEVICE:
            return HAL_DMA_FROM_DEVICE;
        case DMA_MAP_BIDIRECTIONAL:
            return HAL_DMA_BIDIRECTIONAL;
        case DMA_MAP_TO_DEVICE:
        default:
            return HAL_DMA_TO_DEVICE;
    }
}

// Basic global accounting (in reality, belongs per process/aspace structure)
static spinlock_t global_pin_lock;
static uint64_t global_pinned_bytes = 0; // Simple accounting for demo
static int global_pin_lock_ready = 0;

static inline void dma_accounting_init_once(void) {
    if (!global_pin_lock_ready) {
        spin_lock_init(&global_pin_lock);
        global_pin_lock_ready = 1;
    }
}

static inline int dma_direction_valid(dma_direction_t dir) {
    return (dir == DMA_MAP_TO_DEVICE) ||
           (dir == DMA_MAP_FROM_DEVICE) ||
           (dir == DMA_MAP_BIDIRECTIONAL);
}

int dma_account_pin(uint64_t as_id, size_t bytes) {
    (void)as_id; // Per-process check goes here
    dma_accounting_init_once();

    spin_lock(&global_pin_lock);
    if (bytes > DMA_MAX_PIN_BYTES_PER_PROCESS ||
        global_pinned_bytes > (DMA_MAX_PIN_BYTES_PER_PROCESS - bytes)) {
        spin_unlock(&global_pin_lock);
        return -1; // Exceeded budget
    }
    global_pinned_bytes += bytes;
    spin_unlock(&global_pin_lock);
    return 0;
}

void dma_account_unpin(uint64_t as_id, size_t bytes) {
    (void)as_id;
    dma_accounting_init_once();
    spin_lock(&global_pin_lock);
    if (global_pinned_bytes >= bytes) {
        global_pinned_bytes -= bytes;
    }
    spin_unlock(&global_pin_lock);
}

/* Only one call at a time may change a buffer. The others are refused instead of waiting,
 * because the holder may be waiting for the IOMMU. */
static bool dma_buffer_enter(dma_buffer_t *buffer) {
    return __atomic_exchange_n(&buffer->in_call, 1U, __ATOMIC_ACQUIRE) == 0U;
}

static void dma_buffer_leave(dma_buffer_t *buffer) {
    __atomic_store_n(&buffer->in_call, 0U, __ATOMIC_RELEASE);
}

// DMA Buffer Objects
int dma_buffer_alloc(size_t size, uint32_t flags, dma_buffer_t **out) {
    if (!out || size == 0) return -1;
    if (size > (1ULL << (11 + 12))) return -1;

    dma_buffer_t *buf = (dma_buffer_t *)kmalloc(sizeof(dma_buffer_t));
    if (!buf) return -2;

    // Allocate contiguous physical pages for simple DMA
    // (If using an IOMMU, pages don't need to be contiguous, but we keep it simple here)
    int order = 0; // Find correct order for size
    while (order < 11 && (1ULL << (order + 12)) < size) order++;

    size_t alloc_size = 1ULL << (order + 12);
    if (alloc_size < size) {
        kfree(buf);
        return -1;
    }

    pmm_zone_t zone = (flags & DMA_ALLOC_DMA32) ? PMM_ZONE_DMA32 : PMM_ZONE_ANY;
    int ret = pmm_alloc_pages(order, zone, 0, &buf->allocation);
    if (ret != 0) {
        kfree(buf);
        return -3;
    }
    phys_addr_t pa = buf->allocation.phys_addr;

    buf->phys_addr = pa;
    buf->size = size;
    buf->flags = flags;
    buf->cpu_addr = physmap_phys_to_virt(pa);

    if (!buf->cpu_addr && (flags & DMA_ALLOC_ZERO)) {
        pmm_free_pages(&buf->allocation);
        kfree(buf);
        return -4;
    }

    buf->iova = 0;
    buf->pin_count = 0;
    buf->owner_as_id = 0;
    buf->domain = NULL;
    buf->active_dir = DMA_MAP_TO_DEVICE;
    buf->mapped_to_device = false;
    buf->owned_by_device = false;
    buf->mapped_by_capability = false;
    buf->in_call = 0U;
    buf->next = NULL;

    // Zero memory if requested
    if (flags & DMA_ALLOC_ZERO) {
        uint8_t *ptr = (uint8_t *)buf->cpu_addr;
        for (size_t i = 0; i < alloc_size; i++) ptr[i] = 0;
    }

    *out = buf;
    return 0;
}

int dma_buffer_free(dma_buffer_t *buffer) {
    if (!buffer) return -1;
    if (!dma_buffer_enter(buffer)) return K_ERR_BUSY;

    int ret = 0;
    if (buffer->mapped_to_device) {
        ret = -2;
    } else if (buffer->pin_count > 0) {
        ret = -3; // Reject freeing pinned pages
    } else if (buffer->owned_by_device) {
        ret = -4; // Reject freeing device-owned pages
    } else if (buffer->domain && buffer->iova != 0) {
        ret = iova_free(buffer->domain, buffer->iova, buffer->size);
    }
    if (ret != 0) {
        dma_buffer_leave(buffer);
        return ret;
    }

    pmm_free_pages(&buffer->allocation);

    kfree(buffer);
    return 0;
}

int dma_buffer_pin(dma_buffer_t *buffer, uint64_t as_id) {
    if (!buffer) return -1;
    if (!dma_buffer_enter(buffer)) return K_ERR_BUSY;

    int ret = 0;
    if (buffer->pin_count == UINT64_MAX) {
        ret = -4; // Overflow
    } else if (buffer->pin_count == 0) {
        ret = dma_account_pin(as_id, buffer->size); // Fails if the pin budget is exceeded
        if (ret == 0) buffer->owner_as_id = as_id;
    } else if (buffer->owner_as_id != as_id) {
        ret = -5; // Ownership mismatch
    }
    if (ret == 0) buffer->pin_count++;

    dma_buffer_leave(buffer);
    return ret;
}

int dma_buffer_unpin(dma_buffer_t *buffer) {
    if (!buffer) return -1;
    if (!dma_buffer_enter(buffer)) return K_ERR_BUSY;

    int ret = 0;
    if (buffer->pin_count == 0) {
        ret = -1;
    } else if (buffer->pin_count == 1 && buffer->mapped_to_device) {
        ret = K_ERR_BAD_STATE; // The device can still reach the memory
    } else if (--buffer->pin_count == 0) {
        dma_account_unpin(buffer->owner_as_id, buffer->size);
        buffer->owner_as_id = 0;
    }

    dma_buffer_leave(buffer);
    return ret;
}

int dma_buffer_bind_domain(dma_buffer_t *buffer, iova_domain_t *domain) {
    if (!buffer || !domain) return -1;
    if (!dma_buffer_enter(buffer)) return K_ERR_BUSY;

    int ret;
    if (buffer->iova != 0) {
        ret = -2; // Already bound
    } else if (buffer->mapped_to_device) {
        ret = -3;
    } else {
        uint64_t iova = 0;
        ret = iova_alloc(domain, buffer->size, &iova);
        if (ret == 0) {
            buffer->domain = domain;
            buffer->iova = iova;
        }
    }

    dma_buffer_leave(buffer);
    return ret;
}

void dma_sync_for_device(dma_buffer_t *buffer, dma_direction_t dir) {
    if (!buffer || !buffer->cpu_addr || buffer->size == 0) {
        return;
    }
    if (!dma_direction_valid(dir)) {
        return;
    }
    if (buffer->owned_by_device && buffer->active_dir == dir) {
        return;
    }
    if (hal_dma_needs_sync()) {
        hal_dma_buffer_t hbuf;
        hbuf.cpu_addr = buffer->cpu_addr;
        hbuf.phys_addr = buffer->phys_addr;
        hbuf.dma_addr = buffer->iova;
        hbuf.size = buffer->size;
        hbuf.dir = dma_to_hal_direction(dir);
        hbuf.flags = buffer->flags;
        hbuf.backend_priv = NULL;
        hal_dma_sync_for_device(&hbuf);
    }
}

void dma_sync_for_cpu(dma_buffer_t *buffer, dma_direction_t dir) {
    if (!buffer || !buffer->cpu_addr || buffer->size == 0) {
        return;
    }
    if (!dma_direction_valid(dir)) {
        return;
    }
    if (!buffer->owned_by_device) {
        return;
    }
    if (hal_dma_needs_sync()) {
        hal_dma_buffer_t hbuf;
        hbuf.cpu_addr = buffer->cpu_addr;
        hbuf.phys_addr = buffer->phys_addr;
        hbuf.dma_addr = buffer->iova;
        hbuf.size = buffer->size;
        hbuf.dir = dma_to_hal_direction(dir);
        hbuf.flags = buffer->flags;
        hbuf.backend_priv = NULL;
        hal_dma_sync_for_cpu(&hbuf);
    }
}

static int dma_buffer_can_map(const dma_buffer_t *buffer, dma_direction_t dir) {
    if (buffer->pin_count == 0) return -2;
    if (!dma_direction_valid(dir)) return -3;
    if (buffer->mapped_to_device) return -4;
    return 0;
}

/* The IOMMU works in pages, and the buffer owns all of its last page. */
static size_t dma_buffer_span(const dma_buffer_t *buffer) {
    return (buffer->size + PAGE_SIZE - 1U) & ~((size_t)PAGE_SIZE - 1U);
}

static bool dma_buffer_is_bound(const dma_buffer_t *buffer) {
    return buffer->domain && buffer->iova != 0;
}

static hal_dma_buffer_t dma_buffer_to_hal(const dma_buffer_t *buffer, dma_direction_t dir) {
    return (hal_dma_buffer_t){
        .cpu_addr = buffer->cpu_addr,
        .phys_addr = buffer->phys_addr,
        .dma_addr = (buffer->iova != 0) ? buffer->iova : buffer->phys_addr,
        .size = buffer->size,
        .dir = dma_to_hal_direction(dir),
        .flags = buffer->flags,
        .backend_priv = NULL,
    };
}

/* If this fails and the buffer still counts as mapped, the device may reach the memory. */
static int dma_buffer_setup(dma_buffer_t *buffer, dma_direction_t dir) {
    hal_dma_buffer_t hbuf = dma_buffer_to_hal(buffer, dir);
    hal_iommu_domain_t *hw_dom = NULL;
    int ret = 0;

    if (dma_buffer_is_bound(buffer)) {
        hw_dom = (hal_iommu_domain_t *)buffer->domain->iommu_hw_state;
        if (!hw_dom) return -5;
        ret = hal_iommu_map(hw_dom, buffer->iova, buffer->phys_addr, dma_buffer_span(buffer),
                            (uint64_t)dir);
    }
    if (ret == 0) {
        ret = hal_dma_map_buffer(&hbuf);
    }
    if (ret != 0) {
        /* A failed map may have left a part behind. */
        if (hw_dom && hal_iommu_unmap(hw_dom, buffer->iova, dma_buffer_span(buffer)) != 0) {
            buffer->mapped_to_device = true;
            buffer->owned_by_device = true;
            buffer->active_dir = dir;
        }
        return ret;
    }
    dma_sync_for_device(buffer, dir);
    buffer->mapped_to_device = true;
    buffer->owned_by_device = true;
    buffer->active_dir = dir;
    if (!hw_dom) {
        /* The backends answer with the physical address, which is right without an IOMMU only. */
        buffer->iova = hbuf.dma_addr;
    }
    return 0;
}

/* Ends the device's access. The buffer counts as mapped until that has succeeded. Can be called
 * again after a failure. */
static int dma_buffer_teardown(dma_buffer_t *buffer) {
    dma_direction_t dir = buffer->active_dir;
    const bool bound = dma_buffer_is_bound(buffer);

    /* The cache comes last: until the access has ended the device may still write. */
    if (bound) {
        hal_iommu_domain_t *hw_dom = (hal_iommu_domain_t *)buffer->domain->iommu_hw_state;
        if (!hw_dom) return -4;
        int unmap_ret = hal_iommu_unmap(hw_dom, buffer->iova, dma_buffer_span(buffer));
        if (unmap_ret != 0) return unmap_ret;
    }

    dma_sync_for_cpu(buffer, dir);
    hal_dma_buffer_t hbuf = dma_buffer_to_hal(buffer, dir);
    hal_dma_unmap_buffer(&hbuf);

    if (!bound) {
        buffer->iova = 0; /* was the physical address */
    }
    buffer->mapped_to_device = false;
    buffer->owned_by_device = false;
    buffer->mapped_by_capability = false;
    return 0;
}

static kstatus_t dma_buffer_end_access(cap_access_t *access) {
    dma_buffer_t *buffer = access->object;
    if (!dma_buffer_enter(buffer)) return K_ERR_BUSY;
    int ret = dma_buffer_teardown(buffer);
    dma_buffer_leave(buffer);
    return (kstatus_t)ret;
}

/* Maps with the grant that authorizes it, so that revoking the grant unmaps again. */
static int dma_buffer_map_with_grant(capability_table_t *ct, uint32_t cap_id,
                                     dma_buffer_t *buffer, dma_direction_t dir) {
    cap_validation_request_t request = {
        .cap_id = cap_id,
        .expected_object_type = CAP_TYPE_DMA_GRANT,
        .required_rights = CAP_RIGHT_DMA_MAP,
        .requester_pid = ct->owner_pid,
        .expected_generation = bh_cap_generation(cap_id),
    };
    capability_entry_t entry;
    uint32_t slot;
    if (cap_validate_and_pin(ct, &request, &entry, &slot) != K_OK) {
        return -100; // Unauthorized
    }

    if (entry.object_ref != (uint64_t)(uintptr_t)buffer) {
        cap_unpin(ct, slot);
        return -101; // The grant is for another buffer
    }
    if (!dma_buffer_enter(buffer)) {
        cap_unpin(ct, slot);
        return K_ERR_BUSY;
    }

    int ret = dma_buffer_can_map(buffer, dir);
    if (ret == 0) {
        cap_access_t access = {.end = dma_buffer_end_access, .object = buffer,
                               .length = buffer->size};
        ret = cap_access_begin(ct, slot, &access);
    }
    if (ret == 0) {
        ret = dma_buffer_setup(buffer, dir);
        if (buffer->mapped_to_device) {
            /* Also after a failure that could not be undone: a revoke has to try again. */
            buffer->mapped_by_capability = true;
        } else {
            cap_access_cancel(buffer, 0U, buffer->size);
        }
    }
    /* Before the unpin, after which a revoke may end the access. */
    dma_buffer_leave(buffer);
    cap_unpin(ct, slot);
    return ret;
}

int dma_buffer_map_device(uint64_t device_id, dma_buffer_t *buffer, dma_direction_t dir) {
    if (!buffer) return -1;

    // device_id is a capability handle (CAP_TYPE_DMA_GRANT) for callers that have a CSpace.
    capability_table_t *ct = sched_current_cap_table();
    if (ct) {
        return dma_buffer_map_with_grant(ct, (uint32_t)device_id, buffer, dir);
    }

    // Preserve explicitly authorized kernel-driver path.
    // Userspace processes with a security sandbox context are required to use capability lookup.
    bh_process_t *curr_p = sched_current_process();
    if (curr_p != NULL && curr_p->security_sandbox_ctx != NULL) {
        return -100; // Unauthorized userspace caller
    }
    if (!dma_buffer_enter(buffer)) return K_ERR_BUSY;
    int ret = dma_buffer_can_map(buffer, dir);
    if (ret == 0) ret = dma_buffer_setup(buffer, dir);
    dma_buffer_leave(buffer);
    return ret;
}

int dma_buffer_unmap_device(uint64_t device_id, dma_buffer_t *buffer, dma_direction_t dir) {
    (void)device_id;
    if (!buffer) return -1;

    capability_table_t *ct = sched_current_cap_table();
    if (ct) {
        capability_entry_t entry;
        int ret = cap_table_lookup(ct, (uint32_t)device_id, CAP_TYPE_DMA_GRANT, CAP_RIGHT_MEMORY_UNMAP, &entry);
        if (ret != 0) {
            return -100; // Unauthorized
        }
        if (entry.object_ref != (uint64_t)buffer) {
            return -101; // Mismatch
        }
    } else {
        bh_process_t *curr_p = sched_current_process();
        if (curr_p != NULL && curr_p->security_sandbox_ctx != NULL) {
            return -100; // Unauthorized userspace caller
        }
    }

    if (!dma_buffer_enter(buffer)) return K_ERR_BUSY;
    int ret = 0;
    const bool by_capability = buffer->mapped_by_capability;
    if (!buffer->mapped_to_device) {
        ret = -2;
    } else if (dir != buffer->active_dir) {
        ret = -3;
    } else if (!by_capability) {
        ret = dma_buffer_teardown(buffer);
    }
    dma_buffer_leave(buffer);

    if (ret == 0 && by_capability) {
        /* K_ERR_NOT_FOUND on a CPU other than the one that mapped it */
        ret = cap_access_end(buffer, 0U, buffer->size);
    }
    return ret;
}
