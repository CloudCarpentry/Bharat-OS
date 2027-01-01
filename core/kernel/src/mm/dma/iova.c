/*
 * I/O virtual addresses of one IOMMU domain: which pages of the aperture are in use.
 *
 * Two bits describe each page. busy: the page is allocated or reserved. joined: it belongs to
 * the same allocation as the page before it. The second one is what makes a wrong free
 * detectable: a range can only be freed exactly as it was allocated.
 *
 * The allocator does not know the IOMMU. Whoever frees a range has to have ended the device's
 * access first, see docs/architecture/memory/dma-iommu-lifecycle.md.
 */
#include "mm/dma.h"
#include "mm.h"
#include "slab.h"
#include "bharat/kernel/ds/bh_bitmap.h"
#include "lib/base/string.h"

typedef struct {
    size_t first;
    size_t count;
} iova_page_range_t;

typedef struct {
    size_t pages;
    size_t next;   /* where the next search starts, so that a freed address rests first */
    size_t in_use; /* allocated pages, without the reserved ones */
    bh_bitmap_t busy;
    bh_bitmap_t joined;
    iova_page_range_t reserved[IOVA_DOMAIN_MAX_RESERVED];
    uint32_t reserved_count;
} iova_allocator_t;

_Static_assert(IOVA_DOMAIN_MAX_PAGES / 8U * 2U <= IOVA_DOMAIN_MAX_METADATA_BYTES,
               "the bitmaps of the largest domain must stay within the limit");

int iova_domain_create(uint64_t base, uint64_t limit, iova_domain_t **out_domain) {
    if (!out_domain || limit <= base) {
        return K_ERR_INVALID_ARG;
    }

    /* Only whole pages. Address 0 means "no address" to drivers and to dma_buffer_t. */
    const uint64_t page_mask = (uint64_t)PAGE_SIZE - 1U;
    uint64_t first = base;
    if (first == 0U) {
        first = PAGE_SIZE;
    } else if ((first & page_mask) != 0U) {
        if (first > UINT64_MAX - page_mask) {
            return K_ERR_INVALID_ARG;
        }
        first = (first + page_mask) & ~page_mask;
    }
    limit &= ~page_mask;
    if (limit <= first) {
        return K_ERR_INVALID_ARG;
    }
    const uint64_t pages = (limit - first) / PAGE_SIZE;
    if (pages > IOVA_DOMAIN_MAX_PAGES) {
        return K_ERR_UNSUPPORTED;
    }

    const size_t word_bits = sizeof(size_t) * 8U;
    const size_t bitmap_bytes = (((size_t)pages + word_bits - 1U) / word_bits) * sizeof(size_t);
    iova_domain_t *domain = kmalloc(sizeof(*domain));
    iova_allocator_t *alloc = kmalloc(sizeof(*alloc));
    uint8_t *bits = kmalloc(bitmap_bytes * 2U);
    if (!domain || !alloc || !bits) {
        kfree(bits);
        kfree(alloc);
        kfree(domain);
        return K_ERR_NO_MEMORY;
    }

    memset(alloc, 0, sizeof(*alloc));
    alloc->pages = (size_t)pages;
    (void)bh_bitmap_init(&alloc->busy, bits, (size_t)pages);
    (void)bh_bitmap_init(&alloc->joined, bits + bitmap_bytes, (size_t)pages);

    memset(domain, 0, sizeof(*domain));
    domain->id = 1; /* Generic ID */
    domain->base = first;
    domain->limit = limit;
    spin_lock_init(&domain->lock);
    domain->allocator_data = alloc;

    *out_domain = domain;
    return K_OK;
}

int iova_domain_destroy(iova_domain_t *domain) {
    if (!domain || !domain->allocator_data) {
        return K_ERR_INVALID_ARG;
    }

    spin_lock(&domain->lock);
    iova_allocator_t *alloc = domain->allocator_data;
    if (alloc->in_use != 0U) {
        spin_unlock(&domain->lock);
        return K_ERR_BUSY;
    }
    domain->allocator_data = NULL;
    spin_unlock(&domain->lock);

    kfree(alloc->busy.bits);
    kfree(alloc);
    kfree(domain);
    return K_OK;
}

int iova_domain_reserve(iova_domain_t *domain, uint64_t base, uint64_t size) {
    if (!domain || size == 0U || base > UINT64_MAX - (size - 1U)) {
        return K_ERR_INVALID_ARG;
    }

    const uint64_t last = base + (size - 1U);
    if (last < domain->base || base >= domain->limit) {
        return K_OK; /* never handed out anyway */
    }
    const uint64_t from = base > domain->base ? base - domain->base : 0U;
    const uint64_t to = (last < domain->limit ? last : domain->limit - 1U) - domain->base;
    const size_t first = (size_t)(from / PAGE_SIZE);
    const size_t count = (size_t)(to / PAGE_SIZE) - first + 1U;

    int ret = K_OK;
    spin_lock(&domain->lock);
    iova_allocator_t *alloc = domain->allocator_data;
    if (!alloc) {
        ret = K_ERR_BAD_STATE;
    } else if (!bh_bitmap_range_is_clear(&alloc->busy, first, count)) {
        ret = K_ERR_BUSY;
    } else if (alloc->reserved_count == IOVA_DOMAIN_MAX_RESERVED) {
        ret = K_ERR_NO_RESOURCES;
    } else {
        (void)bh_bitmap_set_range(&alloc->busy, first, count);
        alloc->reserved[alloc->reserved_count++] = (iova_page_range_t){first, count};
    }
    spin_unlock(&domain->lock);
    return ret;
}

int iova_alloc_aligned(iova_domain_t *domain, size_t size, uint64_t alignment,
                       uint64_t *out_iova) {
    if (!domain || !out_iova || size == 0U || (alignment & (alignment - 1U)) != 0U) {
        return K_ERR_INVALID_ARG;
    }

    const size_t pages = size / PAGE_SIZE + ((size % PAGE_SIZE) != 0U ? 1U : 0U);
    uint64_t align_pages = alignment / PAGE_SIZE;
    if (align_pages == 0U) {
        align_pages = 1U;
    }
    if ((size_t)align_pages != align_pages) {
        return K_ERR_NO_RESOURCES;
    }
    const size_t align = (size_t)align_pages;
    const size_t base_offset = (size_t)((domain->base / PAGE_SIZE) & (align_pages - 1U));

    int ret = K_ERR_NO_RESOURCES;
    size_t page = 0U;
    spin_lock(&domain->lock);
    iova_allocator_t *alloc = domain->allocator_data;
    if (!alloc) {
        ret = K_ERR_BAD_STATE;
    } else if (pages <= alloc->pages - alloc->in_use) {
        ret = bh_bitmap_find_clear_range(&alloc->busy, alloc->next, pages, align,
                                         base_offset, &page);
        if (ret != K_OK && alloc->next != 0U) {
            ret = bh_bitmap_find_clear_range(&alloc->busy, 0U, pages, align, base_offset, &page);
        }
        if (ret == K_OK) {
            (void)bh_bitmap_set_range(&alloc->busy, page, pages);
            (void)bh_bitmap_set_range(&alloc->joined, page + 1U, pages - 1U);
            alloc->in_use += pages;
            alloc->next = page + pages < alloc->pages ? page + pages : 0U;
            *out_iova = domain->base + (uint64_t)page * PAGE_SIZE;
        } else {
            ret = K_ERR_NO_RESOURCES;
        }
    }
    spin_unlock(&domain->lock);
    return ret;
}

int iova_alloc(iova_domain_t *domain, size_t size, uint64_t *out_iova) {
    return iova_alloc_aligned(domain, size, PAGE_SIZE, out_iova);
}

/* Whether the pages are one whole allocation */
static bool is_allocation(const iova_allocator_t *alloc, size_t first, size_t pages) {
    for (uint32_t i = 0U; i < alloc->reserved_count; ++i) {
        if (first >= alloc->reserved[i].first &&
            first - alloc->reserved[i].first < alloc->reserved[i].count) {
            return false;
        }
    }
    return bh_bitmap_test(&alloc->busy, first) && !bh_bitmap_test(&alloc->joined, first) &&
           bh_bitmap_range_is_set(&alloc->joined, first + 1U, pages - 1U) &&
           !bh_bitmap_test(&alloc->joined, first + pages);
}

int iova_free(iova_domain_t *domain, uint64_t iova, size_t size) {
    if (!domain || size == 0U || iova < domain->base || iova >= domain->limit ||
        ((iova - domain->base) % PAGE_SIZE) != 0U) {
        return K_ERR_INVALID_ARG;
    }

    const size_t first = (size_t)((iova - domain->base) / PAGE_SIZE);
    const size_t pages = size / PAGE_SIZE + ((size % PAGE_SIZE) != 0U ? 1U : 0U);

    int ret = K_ERR_NOT_FOUND;
    spin_lock(&domain->lock);
    iova_allocator_t *alloc = domain->allocator_data;
    if (!alloc) {
        ret = K_ERR_BAD_STATE;
    } else if (pages <= alloc->pages - first && is_allocation(alloc, first, pages)) {
        (void)bh_bitmap_clear_range(&alloc->busy, first, pages);
        (void)bh_bitmap_clear_range(&alloc->joined, first, pages);
        alloc->in_use -= pages;
        ret = K_OK;
    }
    spin_unlock(&domain->lock);
    return ret;
}
