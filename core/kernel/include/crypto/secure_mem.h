#ifndef BHARAT_SECURE_MEM_H
#define BHARAT_SECURE_MEM_H

#include <stdint.h>
#include <stddef.h>
#include "mm.h"

/*
 * ZERO_ON_FREE is accepted for allocation compatibility; secure allocations are
 * always zeroed on free. NODUMP, NOSHARE, and DMA_PINNED are not enforced and
 * are rejected by allocation and mapping requests.
 */
#define SECURE_MEM_ZERO_ON_FREE  (1U << 0)
#define SECURE_MEM_NODUMP        (1U << 1)
#define SECURE_MEM_NOSHARE       (1U << 2)
#define SECURE_MEM_DMA_PINNED    (1U << 3)

/* Explicit zeroing is optimization-resistant; NULL and zero-length inputs are no-ops. */
void secure_memzero_explicit(void *s, size_t n);

/*
 * Returns a zero-initialized PAGE_SIZE buffer from kmalloc, or NULL for
 * allocation failure, unknown flags, or unsupported protection flags.
 * The allocator does not guarantee physical alignment, contiguity, NODUMP,
 * NOSHARE, or DMA pinning.
 */
void *secure_page_alloc(uint32_t flags);

/* Wipes all PAGE_SIZE bytes before kfree; flags are retained for API compatibility. */
void secure_page_free(void *page, uint32_t flags);

/*
 * Mapping is not implemented: invalid/unaligned/overflowing ranges return
 * K_ERR_INVALID_ARG; otherwise this returns K_ERR_UNSUPPORTED.
 */
int secure_buffer_map_for_service(uint64_t vaddr, uint64_t size, uint32_t flags);

/* Unmapping is not implemented: invalid ranges return K_ERR_INVALID_ARG, else unsupported. */
int secure_buffer_unmap_for_service(uint64_t vaddr, uint64_t size);

#endif /* BHARAT_SECURE_MEM_H */
