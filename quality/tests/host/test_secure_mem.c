#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crypto/secure_mem.h"
#include "kernel/status.h"
#include "slab.h"

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #condition); \
            abort(); \
        } \
    } while (0)

#define MAX_TRACKED_ALLOCS 32

typedef struct {
    void *ptr;
    size_t size;
} tracked_alloc_t;

static tracked_alloc_t tracked_allocs[MAX_TRACKED_ALLOCS];
static size_t kmalloc_count;
static size_t kfree_count;
static int force_kmalloc_fail;
static int last_free_was_zeroed;
static size_t last_free_size;

void *kmalloc(size_t size) {
    CHECK(size != 0U);
    if (force_kmalloc_fail) return NULL;

    void *ptr = malloc(size);
    if (ptr) {
        memset(ptr, 0xAA, size);
        kmalloc_count++;
        size_t i;
        for (i = 0; i < MAX_TRACKED_ALLOCS; ++i) {
            if (tracked_allocs[i].ptr == NULL) {
                tracked_allocs[i].ptr = ptr;
                tracked_allocs[i].size = size;
                break;
            }
        }
        CHECK(i < MAX_TRACKED_ALLOCS);
    }
    return ptr;
}

void kfree(void *ptr) {
    CHECK(ptr != NULL);
    size_t i;
    for (i = 0; i < MAX_TRACKED_ALLOCS; ++i) {
        if (tracked_allocs[i].ptr == ptr) break;
    }
    CHECK(i < MAX_TRACKED_ALLOCS);

    last_free_size = tracked_allocs[i].size;
    last_free_was_zeroed = 1;
    const unsigned char *bytes = ptr;
    for (size_t j = 0; j < last_free_size; ++j) {
        if (bytes[j] != 0U) last_free_was_zeroed = 0;
    }
    tracked_allocs[i].ptr = NULL;
    free(ptr);
    kfree_count++;
}

static void check_zeroed(const void *buffer, size_t size) {
    const unsigned char *bytes = buffer;
    for (size_t i = 0; i < size; ++i) {
        CHECK(bytes[i] == 0U);
    }
}

static void test_secure_memzero_explicit(void) {
    unsigned char buffer[16];
    memset(buffer, 0xBB, sizeof(buffer));
    secure_memzero_explicit(buffer, sizeof(buffer));
    check_zeroed(buffer, sizeof(buffer));

    secure_memzero_explicit(NULL, sizeof(buffer));
    memset(buffer, 0xCC, sizeof(buffer));
    secure_memzero_explicit(buffer, 0);
    for (size_t i = 0; i < sizeof(buffer); ++i) CHECK(buffer[i] == 0xCCU);

    memset(buffer, 0xDD, sizeof(buffer));
    secure_memzero_explicit(buffer + 2, 10);
    CHECK(buffer[0] == 0xDDU);
    CHECK(buffer[1] == 0xDDU);
    check_zeroed(buffer + 2, 10);
    CHECK(buffer[12] == 0xDDU);
    CHECK(buffer[13] == 0xDDU);
    CHECK(buffer[14] == 0xDDU);
    CHECK(buffer[15] == 0xDDU);
}

static void test_secure_page_allocation(void) {
    size_t allocs_before = kmalloc_count;
    size_t frees_before = kfree_count;
    void *page = secure_page_alloc(SECURE_MEM_ZERO_ON_FREE);
    CHECK(page != NULL);
    CHECK(kmalloc_count == allocs_before + 1U);
    check_zeroed(page, PAGE_SIZE);
    secure_page_free(page, SECURE_MEM_ZERO_ON_FREE);
    CHECK(kfree_count == frees_before + 1U);
    CHECK(last_free_was_zeroed);
    CHECK(last_free_size == PAGE_SIZE);

    force_kmalloc_fail = 1;
    page = secure_page_alloc(0);
    CHECK(page == NULL);
    force_kmalloc_fail = 0;

    CHECK(secure_page_alloc(UINT32_C(1) << 31) == NULL);
    CHECK(secure_page_alloc(SECURE_MEM_NODUMP) == NULL);
    CHECK(secure_page_alloc(SECURE_MEM_NOSHARE) == NULL);
    CHECK(secure_page_alloc(SECURE_MEM_DMA_PINNED) == NULL);
}

static void test_secure_page_free(void) {
    void *page = secure_page_alloc(0);
    CHECK(page != NULL);
    memset(page, 0xDD, PAGE_SIZE);
    secure_page_free(page, 0);
    CHECK(last_free_was_zeroed);
    CHECK(last_free_size == PAGE_SIZE);

    page = secure_page_alloc(0);
    CHECK(page != NULL);
    memset(page, 0xEE, PAGE_SIZE);
    secure_page_free(page, SECURE_MEM_ZERO_ON_FREE);
    CHECK(last_free_was_zeroed);

    size_t frees_before = kfree_count;
    secure_page_free(NULL, 0);
    CHECK(kfree_count == frees_before);
}

static void test_repeated_allocate_free(void) {
    for (size_t i = 0; i < 20U; ++i) {
        unsigned char value = (unsigned char)(i + 1U);
        void *page = secure_page_alloc(0);
        CHECK(page != NULL);
        memset(page, value, PAGE_SIZE);
        secure_page_free(page, 0);
        CHECK(last_free_was_zeroed);
        CHECK(last_free_size == PAGE_SIZE);
    }
}

static void test_unimplemented_mapping(void) {
    CHECK(secure_buffer_map_for_service(0x1000U, PAGE_SIZE, 0) == K_ERR_UNSUPPORTED);
    CHECK(secure_buffer_unmap_for_service(0x1000U, PAGE_SIZE) == K_ERR_UNSUPPORTED);
    CHECK(secure_buffer_map_for_service(0, PAGE_SIZE, 0) == K_ERR_INVALID_ARG);
    CHECK(secure_buffer_map_for_service(0x1000U, 0, 0) == K_ERR_INVALID_ARG);
    CHECK(secure_buffer_map_for_service(0x1001U, PAGE_SIZE, 0) == K_ERR_INVALID_ARG);
    CHECK(secure_buffer_map_for_service(0x1000U, PAGE_SIZE + 1U, 0) == K_ERR_INVALID_ARG);
    CHECK(secure_buffer_map_for_service(UINT64_MAX - PAGE_SIZE + 1U, PAGE_SIZE, 0) ==
          K_ERR_INVALID_ARG);
    CHECK(secure_buffer_map_for_service(0x1000U, PAGE_SIZE, UINT32_C(1) << 31) ==
          K_ERR_INVALID_ARG);
    CHECK(secure_buffer_map_for_service(0x1000U, PAGE_SIZE, SECURE_MEM_NODUMP) ==
          K_ERR_UNSUPPORTED);
    CHECK(secure_buffer_unmap_for_service(0, PAGE_SIZE) == K_ERR_INVALID_ARG);
    CHECK(secure_buffer_unmap_for_service(0x1000U, 0) == K_ERR_INVALID_ARG);
    CHECK(secure_buffer_unmap_for_service(0x1001U, PAGE_SIZE) == K_ERR_INVALID_ARG);
    CHECK(secure_buffer_unmap_for_service(UINT64_MAX - PAGE_SIZE + 1U, PAGE_SIZE) ==
          K_ERR_INVALID_ARG);
}

int main(void) {
    test_secure_memzero_explicit();
    test_secure_page_allocation();
    test_secure_page_free();
    test_repeated_allocate_free();
    test_unimplemented_mapping();

    printf("All host secure_mem tests passed.\n");
    return 0;
}
