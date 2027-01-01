#include "crypto/secure_mem.h"
#include "kernel/status.h"
#include "mm.h"
#include "slab.h"

#define SECURE_MEM_KNOWN_FLAGS \
    (SECURE_MEM_ZERO_ON_FREE | SECURE_MEM_NODUMP | SECURE_MEM_NOSHARE | SECURE_MEM_DMA_PINNED)
#define SECURE_MEM_UNSUPPORTED_FLAGS \
    (SECURE_MEM_NODUMP | SECURE_MEM_NOSHARE | SECURE_MEM_DMA_PINNED)

/* Explicit memory zeroing that won't be optimized away. */
void secure_memzero_explicit(void *s, size_t n) {
    if (!s) return;
    volatile unsigned char *p = s;
    while (n--) {
        *p++ = 0;
    }
    __asm__ volatile("" ::: "memory");
}

/* Allocate one zeroed PAGE_SIZE buffer; kmalloc does not promise page alignment. */
void *secure_page_alloc(uint32_t flags) {
    if ((flags & ~SECURE_MEM_KNOWN_FLAGS) != 0U) return NULL;
    if ((flags & SECURE_MEM_UNSUPPORTED_FLAGS) != 0U) return NULL;

    void *page = kmalloc(PAGE_SIZE);
    if (!page) return NULL;

    secure_memzero_explicit(page, PAGE_SIZE);
    return page;
}

/* Always wipe the full secure allocation before returning it to the heap. */
void secure_page_free(void *page, uint32_t flags) {
    if (!page) return;

    (void)flags;
    secure_memzero_explicit(page, PAGE_SIZE);
    kfree(page);
}

static int secure_mem_range_is_valid(uint64_t vaddr, uint64_t size) {
    const uint64_t page_size = (uint64_t)PAGE_SIZE;

    return vaddr != 0U && size != 0U &&
           (vaddr & (page_size - 1U)) == 0U &&
           (size & (page_size - 1U)) == 0U &&
           size <= UINT64_MAX - vaddr;
}

/* Service mappings remain unsupported until an enforcing implementation exists. */
int secure_buffer_map_for_service(uint64_t vaddr, uint64_t size, uint32_t flags) {
    if (!secure_mem_range_is_valid(vaddr, size)) return K_ERR_INVALID_ARG;
    if ((flags & ~SECURE_MEM_KNOWN_FLAGS) != 0U) return K_ERR_INVALID_ARG;
    if ((flags & SECURE_MEM_UNSUPPORTED_FLAGS) != 0U) return K_ERR_UNSUPPORTED;
    return K_ERR_UNSUPPORTED;
}

/* Service mappings remain unsupported until an enforcing implementation exists. */
int secure_buffer_unmap_for_service(uint64_t vaddr, uint64_t size) {
    if (!secure_mem_range_is_valid(vaddr, size)) return K_ERR_INVALID_ARG;
    return K_ERR_UNSUPPORTED;
}
