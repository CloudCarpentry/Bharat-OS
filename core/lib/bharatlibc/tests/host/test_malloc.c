#include <bharat/bsys/backend.h>
#include <bharat/libc/alloc.h>
#include <errno.h>
#include <string.h>

#include "check.h"
#include "reference.h"

static const bh_bsys_backend_ops_t *g_system;
static size_t g_most = SIZE_MAX; /* the system refuses more at once */
static bool g_cannot_shrink;
static uint32_t g_regions;

static int32_t grow(size_t minimum, size_t wanted, void **base, size_t *size) {
    if (wanted > g_most) wanted = minimum;
    if (wanted > g_most) return -ENOMEM;
    const int32_t status = g_system->heap_grow(minimum, wanted, base, size);
    if (status == 0) (void)__atomic_add_fetch(&g_regions, 1U, __ATOMIC_RELAXED);
    return status;
}

static int32_t shrink(void *base) {
    if (g_cannot_shrink) return -EAGAIN;
    (void)__atomic_sub_fetch(&g_regions, 1U, __ATOMIC_RELAXED);
    return g_system->heap_shrink(base);
}

static bool is_filled(const uint8_t *memory, size_t size, uint8_t value) {
    for (size_t i = 0; i < size; ++i) {
        if (memory[i] != value) return false;
    }
    return true;
}

/* Many blocks in random order, each full of its own value */
static void use(void *argument, unsigned index) {
    enum { BLOCKS = 200 };
    struct { uint8_t *memory; size_t size; uint8_t value; } blocks[BLOCKS] = {0};
    uint64_t random = 0x123456789ABCDEFU + index;
    const unsigned steps = *(const unsigned *)argument;
    for (unsigned step = 0; step < steps + BLOCKS; ++step) {
        const uint64_t bits = next_random(&random);
        const unsigned i = step < steps ? (unsigned)(bits % BLOCKS) : step - steps;
        const uint8_t value = (uint8_t)(bits >> 8);
        size_t size = (size_t)(bits >> 20) % (1U << (bits >> 16) % 16U);
        CHECK(is_filled(blocks[i].memory, blocks[i].size, blocks[i].value));
        if (step >= steps) {
            free(blocks[i].memory);
            continue;
        }
        switch (blocks[i].memory == NULL ? bits >> 60 & 3U : 4U + (bits >> 60 & 1U)) {
        case 0:
            blocks[i].memory = calloc(size, 1U);
            CHECK(is_filled(blocks[i].memory, size, 0U));
            break;
        case 1: {
            const size_t alignment = (size_t)1 << (bits >> 56 & 15U) % 13U;
            blocks[i].memory = aligned_alloc(alignment, size);
            CHECK((uintptr_t)blocks[i].memory % alignment == 0U);
            break;
        }
        case 2:
        case 3:
            blocks[i].memory = malloc(size);
            break;
        case 4: {
            uint8_t *memory = realloc(blocks[i].memory, size);
            CHECK(memory != NULL);
            const size_t kept = size < blocks[i].size ? size : blocks[i].size;
            CHECK(is_filled(memory, kept, blocks[i].value));
            blocks[i].memory = memory;
            break;
        }
        default:
            free(blocks[i].memory);
            blocks[i].memory = NULL;
            size = 0U;
        }
        CHECK(size == 0U || blocks[i].memory != NULL);
        CHECK((uintptr_t)blocks[i].memory % 16U == 0U);
        if (size != 0U) memset(blocks[i].memory, value, size);
        blocks[i].size = size;
        blocks[i].value = value;
    }
}

static void free_twice(void) {
    void *volatile block = malloc(40U);
    void *volatile other = malloc(40U);
    (void)other;
    free(block);
    free(block);
}
static void free_inside(void) {
    char *volatile block = calloc(1U, 100U);
    free(block + 32);
}
static void free_stack(void) {
    _Alignas(16) char memory[128] = {0};
    char *volatile pointer = memory + 64;
    free(pointer);
}
static void resize_freed(void) {
    void *volatile block = malloc(40U);
    void *volatile other = malloc(40U);
    (void)other;
    free(block);
    (void)!realloc(block, 80U);
}

static void impossible_sizes(void) {
    static const size_t sizes[] = {SIZE_MAX, SIZE_MAX - 15U, SIZE_MAX - 31U, SIZE_MAX / 2U,
                                   SIZE_MAX / 2U + 1U, BH_HEAP_MAX_SIZE + 1U};
    char *block = malloc(10U);
    strcpy(block, "unchanged");
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        const volatile size_t size = sizes[i];
        errno = 0;
        CHECK(malloc(size) == NULL && errno == ENOMEM);
        CHECK(calloc(1U, size) == NULL && aligned_alloc(64U, size) == NULL);
        CHECK(realloc(block, size) == NULL && strcmp(block, "unchanged") == 0);
    }
    const volatile size_t half = SIZE_MAX / 2U + 1U;
    errno = 0;
    CHECK(calloc(half, 2U) == NULL && errno == ENOMEM); /* the product is 0 */
    CHECK(aligned_alloc(24U, 8U) == NULL && errno == EINVAL);
    CHECK(aligned_alloc(0U, 8U) == NULL && aligned_alloc(half, 8U) == NULL);
    free(block);
}

static void own_heap(void) {
    static _Alignas(64) uint8_t memory[4096];
    bh_heap_t heap = {0};
    void *region = NULL;
    CHECK(!bh_heap_add_region(&heap, memory, 32U));
    CHECK(bh_heap_add_region(&heap, memory + 1, sizeof(memory) - 1U));
    CHECK(bh_heap_alloc(&heap, SIZE_MAX, 16U) == NULL);
    CHECK(bh_heap_alloc(&heap, sizeof(memory), 16U) == NULL);
    /* All of it, in blocks of one size, twice */
    for (unsigned round = 0; round < 2U; ++round) {
        void *blocks[128];
        unsigned count = 0;
        while ((blocks[count] = bh_heap_alloc(&heap, 48U, 16U)) != NULL) ++count;
        CHECK(count == (4080U - 32U + 16U) / 64U);
        for (unsigned i = 0; i < count; ++i) {
            CHECK(region == NULL);
            bh_heap_free(&heap, blocks[(i * 11U) % count], &region);
        }
        CHECK(region == memory + 16);
        region = NULL;
    }
    bh_heap_remove_region(&heap, memory + 16);
    CHECK(bh_heap_alloc(&heap, 1U, 16U) == NULL);

    bh_fixed_arena_t arena;
    bh_fixed_arena_init(&arena, memory, 256U);
    CHECK(bh_fixed_arena_alloc(&arena, SIZE_MAX, 16U) == NULL);
    CHECK(bh_fixed_arena_alloc(&arena, 1U, 1U) == memory);
    CHECK(bh_fixed_arena_alloc(&arena, 8U, 64U) == memory + 64);
    CHECK(bh_fixed_arena_alloc(&arena, 185U, 1U) == NULL);
    CHECK(bh_fixed_arena_alloc(&arena, 184U, 1U) == memory + 72);
    bh_fixed_arena_reset(&arena);
    CHECK(bh_fixed_arena_alloc(&arena, 256U, 16U) == memory);
}

static void only_own_memory(void) {
    static _Alignas(16) uint8_t memory[8192];
    CHECK(bh_malloc_use_memory(memory, sizeof(memory)));
    CHECK(!bh_malloc_use_memory(memory, sizeof(memory)));
    uint8_t *block = malloc(8000U);
    CHECK(block >= memory && block < memory + sizeof(memory));
    CHECK(malloc(8000U) == NULL && errno == ENOMEM);
    free(block);
    CHECK(malloc(8000U) == block && g_regions == 0U);
    _Exit(0);
}

int main(void) {
    static const struct { void (*function)(void); const char *name; } mistakes[] = {
        {free_twice, "free_twice"}, {free_inside, "free_inside"}, {free_stack, "free_stack"},
        {resize_freed, "resize_freed"}};
    char errors[256];
    unsigned steps = 300000U;

    g_system = bh_bsys_get_backend();
    bh_bsys_backend_ops_t backend = *g_system;
    backend.heap_grow = grow;
    backend.heap_shrink = shrink;
    bh_bsys_register_backend(&backend);

    CHECK(ref_run_process(only_own_memory, errors, sizeof(errors)) == 0);
    for (unsigned i = 0; i < 4U; ++i) {
        const int status = ref_run_process(mistakes[i].function, errors, sizeof(errors));
        if (status != REF_FAULT || strstr(errors, "freed already") == NULL) {
            fprintf(stderr, "%s: %d %s\n", mistakes[i].name, status, errors);
            return 1;
        }
    }
    free(NULL);
    own_heap();
    impossible_sizes();

    use(&steps, 0U);
    CHECK(g_regions == 1U); /* the others went back */
    steps = 50000U;
    ref_run_threads(use, &steps, 8U);
    CHECK(g_regions == 1U);

    /* More than any region has now.
     * Memory that the system does not take back stays usable */
    g_cannot_shrink = true;
    for (unsigned i = 0; i < 3U; ++i) free(malloc(20000000U));
    CHECK(g_regions == 2U);
    g_cannot_shrink = false;
    free(malloc(20000000U));
    CHECK(g_regions == 1U);

    /* No memory, then some again */
    g_most = 0U;
    errno = 0;
    CHECK(malloc(30000000U) == NULL && errno == ENOMEM);
    g_most = 31000000U;
    void *block = malloc(30000000U);
    CHECK(block != NULL);
    free(block);
    bh_bsys_register_backend(g_system);
    return 0;
}
