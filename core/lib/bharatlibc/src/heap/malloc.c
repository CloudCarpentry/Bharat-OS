#include <bharat/libc/alloc.h>
#include <bharat/libc/config.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "../bsys/lock.h"

/* The heap asks for as much as it already has, so that a program that uses a lot does not
 * ask often. Where the kernel allocates memory only when it is touched, this costs nothing. */
#define FIRST_REGION ((size_t)64U * 1024U)
#define LARGEST_STEP ((size_t)16U * 1024U * 1024U)

/* All under the lock */
static bh_libc_lock_t g_lock;
static bh_heap_t g_heap;
static size_t g_total;     /* bytes in all regions */
static uint32_t g_regions;
static bool g_is_fixed = !BH_LIBC_HAS_DYNAMIC_ALLOCATION; /* it cannot get more memory */

static bool add_region(void *memory, size_t length) {
    if (!bh_heap_add_region(&g_heap, memory, length)) return false;
    g_total += length;
    ++g_regions;
    return true;
}

/* Gets memory for a block of that size */
static bool grow(size_t size, size_t alignment) {
    const bh_bsys_backend_ops_t *backend = bh_bsys_get_backend();
    if (backend == NULL || g_is_fixed) return false;
    if (backend->heap_grow == NULL) {
        uintptr_t base = 0;
        uint32_t length = 0;
        g_is_fixed = true;
        return backend->heap_region != NULL && backend->heap_region(&base, &length) == 0 &&
               base != 0U && add_region((void *)base, length);
    }

    if (size > BH_HEAP_MAX_SIZE / 2U || alignment > BH_HEAP_MAX_SIZE / 4U) return false;
    const size_t minimum = size + alignment + 2U * BH_HEAP_REGION_OVERHEAD;
    size_t wanted = g_total < FIRST_REGION ? FIRST_REGION : g_total;
    if (wanted > LARGEST_STEP) wanted = LARGEST_STEP;
    if (wanted < minimum) wanted = minimum;
    void *base = NULL;
    size_t length = 0;
    if (backend->heap_grow(minimum, wanted, &base, &length) != 0) return false;
    if (add_region(base, length)) return true;
    (void)backend->heap_shrink(base);
    return false;
}

static void *allocate(size_t size, size_t alignment) {
    bh_libc_lock(&g_lock);
    void *memory = bh_heap_alloc(&g_heap, size, alignment);
    if (memory == NULL && grow(size, alignment)) memory = bh_heap_alloc(&g_heap, size, alignment);
    bh_libc_unlock(&g_lock);
    if (memory == NULL) errno = ENOMEM;
    return memory;
}

static void check(const void *pointer) {
    if (bh_heap_is_used(pointer)) return;
    static const char text[] = "malloc: this memory was not allocated, or was freed already\n";
    const bh_bsys_backend_ops_t *backend = bh_bsys_get_backend();
    uint32_t written = 0;
    if (backend != NULL) (void)backend->write(2U, text, sizeof(text) - 1U, &written);
    abort();
}

bool bh_malloc_use_memory(void *memory, size_t length) {
    bh_libc_lock(&g_lock);
    const bool is_first = g_regions == 0U && add_region(memory, length);
    if (is_first) g_is_fixed = true;
    bh_libc_unlock(&g_lock);
    return is_first;
}

void *malloc(size_t size) { return allocate(size, BH_HEAP_ALIGNMENT); }

void *calloc(size_t count, size_t size) {
    size_t bytes = 0;
    if (__builtin_mul_overflow(count, size, &bytes)) {
        errno = ENOMEM;
        return NULL;
    }
    void *memory = malloc(bytes);
    if (memory != NULL) (void)memset(memory, 0, bytes);
    return memory;
}

void *aligned_alloc(size_t alignment, size_t size) {
    if (alignment == 0U || (alignment & (alignment - 1U)) != 0U) {
        errno = EINVAL;
        return NULL;
    }
    return allocate(size, alignment < BH_HEAP_ALIGNMENT ? BH_HEAP_ALIGNMENT : alignment);
}

void *realloc(void *pointer, size_t size) {
    if (pointer == NULL) return malloc(size);
    bh_libc_lock(&g_lock);
    check(pointer);
    const bool is_resized = bh_heap_resize(&g_heap, pointer, size);
    const size_t old_size = bh_heap_size_of(pointer);
    bh_libc_unlock(&g_lock);
    if (is_resized) return pointer;

    void *memory = malloc(size);
    if (memory == NULL) return NULL;
    (void)memcpy(memory, pointer, old_size < size ? old_size : size);
    free(pointer);
    return memory;
}

void free(void *pointer) {
    if (pointer == NULL) return;
    bh_libc_lock(&g_lock);
    check(pointer);
    void *region = NULL;
    bh_heap_free(&g_heap, pointer, &region);
    /* The last region stays, so that a program that takes and frees one block in a loop does
     * not ask the kernel each time. */
    if (region != NULL && g_regions > 1U && !g_is_fixed) {
        const size_t length = bh_heap_size_of((char *)region + BH_HEAP_ALIGNMENT) +
                              2U * BH_HEAP_ALIGNMENT;
        bh_heap_remove_region(&g_heap, region);
        if (bh_bsys_get_backend()->heap_shrink(region) == 0) {
            g_total -= length;
            --g_regions;
        } else {
            bh_heap_add_region(&g_heap, region, length);
        }
    }
    bh_libc_unlock(&g_lock);
}
