#include <bharat/libc/alloc.h>

/*
 * A region is a row of blocks. Each has this header, and the last one has the size 0 and is
 * always in use. Two free blocks are never next to each other.
 *
 * Free blocks are in lists by size. free_blocks[0] holds sizes below 128 in steps of 16.
 * After that each class covers a power of two in 8 steps. A block is looked for in the
 * first list in which every block is large enough.
 */
struct bh_heap_block {
    _Alignas(BH_HEAP_ALIGNMENT) size_t size; /* what follows the header; bit 0: free */
    bh_heap_block_t *before;                 /* NULL for the first one */
};

/* At the start of a free block */
typedef struct {
    bh_heap_block_t *next;
    bh_heap_block_t *previous;
} links_t;

#define HEADER sizeof(bh_heap_block_t)
#define IS_FREE ((size_t)1)
#define SMALL 128U /* BH_HEAP_STEPS * BH_HEAP_ALIGNMENT */
#define SMALL_LOG2 7U
#define STEPS_LOG2 3U

_Static_assert(HEADER == BH_HEAP_ALIGNMENT, "a block starts right after its header");
_Static_assert(sizeof(links_t) <= BH_HEAP_ALIGNMENT, "the smallest block holds the links");

static size_t size_of(const bh_heap_block_t *block) { return block->size & ~IS_FREE; }
static bool is_free(const bh_heap_block_t *block) { return (block->size & IS_FREE) != 0U; }
static void *memory_of(bh_heap_block_t *block) { return block + 1; }
static links_t *links_of(bh_heap_block_t *block) { return memory_of(block); }

static bh_heap_block_t *block_of(const void *pointer) {
    return (bh_heap_block_t *)(uintptr_t)pointer - 1;
}

static bh_heap_block_t *after(const bh_heap_block_t *block) {
    return (bh_heap_block_t *)((uintptr_t)(block + 1) + size_of(block));
}

static size_t round_up(size_t value, size_t unit) { return (value + unit - 1U) & ~(unit - 1U); }

static unsigned log2_of(size_t value) {
    return (unsigned)(sizeof(unsigned long long) * 8U - 1U) -
           (unsigned)__builtin_clzll((unsigned long long)value);
}

/* ---- The lists ---- */

typedef struct {
    unsigned class;
    unsigned step;
} place_t;

static place_t place_of(size_t size) {
    if (size < SMALL) return (place_t){0U, (unsigned)(size / BH_HEAP_ALIGNMENT)};
    const unsigned log2 = log2_of(size);
    return (place_t){log2 - SMALL_LOG2 + 1U,
                     (unsigned)(size >> (log2 - STEPS_LOG2)) - BH_HEAP_STEPS};
}

static void list_add(bh_heap_t *heap, bh_heap_block_t *block) {
    const place_t place = place_of(size_of(block));
    bh_heap_block_t **first = &heap->free_blocks[place.class][place.step];
    *links_of(block) = (links_t){.next = *first, .previous = NULL};
    if (*first != NULL) links_of(*first)->previous = block;
    *first = block;
    heap->steps[place.class] |= (uint8_t)(1U << place.step);
    heap->classes |= UINT64_C(1) << place.class;
    block->size |= IS_FREE;
}

static void list_remove(bh_heap_t *heap, bh_heap_block_t *block) {
    const place_t place = place_of(size_of(block));
    const links_t links = *links_of(block);
    if (links.next != NULL) links_of(links.next)->previous = links.previous;
    if (links.previous != NULL) {
        links_of(links.previous)->next = links.next;
    } else {
        heap->free_blocks[place.class][place.step] = links.next;
        if (links.next == NULL) {
            heap->steps[place.class] &= (uint8_t)~(1U << place.step);
            if (heap->steps[place.class] == 0U) heap->classes &= ~(UINT64_C(1) << place.class);
        }
    }
    block->size &= ~IS_FREE;
}

static bh_heap_block_t *list_find(const bh_heap_t *heap, size_t size) {
    if (size > BH_HEAP_MAX_SIZE) return NULL;
    /* A block that fits may also be first in the list that has smaller ones too */
    const place_t exact = place_of(size);
    bh_heap_block_t *candidate = heap->free_blocks[exact.class][exact.step];
    if (candidate != NULL && size_of(candidate) >= size) return candidate;

    place_t place = exact;
    if (++place.step == BH_HEAP_STEPS) place = (place_t){exact.class + 1U, 0U};
    if (place.class >= BH_HEAP_CLASSES) return NULL;
    unsigned steps = heap->steps[place.class] & (0xFFU << place.step);
    if (steps == 0U) {
        const uint64_t larger = heap->classes & (~UINT64_C(0) << (place.class + 1U));
        if (larger == 0U) return NULL;
        place.class = (unsigned)__builtin_ctzll(larger);
        steps = heap->steps[place.class];
    }
    return heap->free_blocks[place.class][__builtin_ctz(steps)];
}

/* ---- Blocks ---- */

/* Joins the block with the next one, which is not in a list */
static void join(bh_heap_block_t *block, const bh_heap_block_t *next) {
    block->size += HEADER + size_of(next);
    after(block)->before = block;
}

/* Puts a block that is not in a list back, together with its free neighbours */
static bh_heap_block_t *give_back(bh_heap_t *heap, bh_heap_block_t *block) {
    bh_heap_block_t *next = after(block);
    if (is_free(next)) {
        list_remove(heap, next);
        join(block, next);
    }
    bh_heap_block_t *before = block->before;
    if (before != NULL && is_free(before)) {
        list_remove(heap, before);
        join(before, block);
        block = before;
    }
    list_add(heap, block);
    return block;
}

/* Cuts the block, which is in use, after size. The rest is returned, or NULL if it is too
 * small for a block. */
static bh_heap_block_t *split(bh_heap_block_t *block, size_t size) {
    if (size_of(block) < size + HEADER + BH_HEAP_ALIGNMENT) return NULL;
    bh_heap_block_t *rest = (bh_heap_block_t *)((uintptr_t)(block + 1) + size);
    rest->size = size_of(block) - size - HEADER;
    rest->before = block;
    after(rest)->before = rest;
    block->size = size;
    return rest;
}

static void trim(bh_heap_t *heap, bh_heap_block_t *block, size_t size) {
    bh_heap_block_t *rest = split(block, size);
    if (rest != NULL) (void)give_back(heap, rest);
}

/* The size of a block for a request of at most BH_HEAP_MAX_SIZE */
static size_t block_size(size_t size) {
    return size == 0U ? BH_HEAP_ALIGNMENT : round_up(size, BH_HEAP_ALIGNMENT);
}

/* ---- Public ---- */

static bh_heap_block_t *first_block(const void *region) {
    return (bh_heap_block_t *)round_up((uintptr_t)region, BH_HEAP_ALIGNMENT);
}

bool bh_heap_add_region(bh_heap_t *heap, void *memory, size_t length) {
    bh_heap_block_t *block = first_block(memory);
    const size_t skipped = (uintptr_t)block - (uintptr_t)memory;
    if (length < skipped || length - skipped < 2U * HEADER + BH_HEAP_ALIGNMENT) return false;
    const size_t usable = (length - skipped) & ~(size_t)(BH_HEAP_ALIGNMENT - 1U);
    if (usable > BH_HEAP_MAX_SIZE) return false;

    *block = (bh_heap_block_t){.size = usable - 2U * HEADER, .before = NULL};
    *after(block) = (bh_heap_block_t){.size = 0U, .before = block};
    list_add(heap, block);
    return true;
}

void *bh_heap_alloc(bh_heap_t *heap, size_t size, size_t alignment) {
    if (size > BH_HEAP_MAX_SIZE || alignment > BH_HEAP_MAX_SIZE) return NULL;
    size = block_size(size);
    /* Room to move the start, so that what is before it can be a block */
    const bool is_special = alignment > BH_HEAP_ALIGNMENT;
    bh_heap_block_t *block = list_find(heap, is_special ? size + alignment + HEADER : size);
    if (block == NULL) return NULL;
    list_remove(heap, block);

    const uintptr_t start = (uintptr_t)memory_of(block);
    if (is_special && start % alignment != 0U) {
        const uintptr_t aligned = round_up(start + HEADER + BH_HEAP_ALIGNMENT, alignment);
        bh_heap_block_t *rest = split(block, aligned - start - HEADER);
        (void)give_back(heap, block);
        block = rest;
    }
    trim(heap, block, size);
    return memory_of(block);
}

bool bh_heap_resize(bh_heap_t *heap, void *pointer, size_t size) {
    if (size > BH_HEAP_MAX_SIZE) return false;
    size = block_size(size);
    bh_heap_block_t *block = block_of(pointer);
    bh_heap_block_t *next = after(block);
    if (size > size_of(block)) {
        if (!is_free(next) || size_of(block) + HEADER + size_of(next) < size) return false;
        list_remove(heap, next);
        join(block, next);
    }
    trim(heap, block, size);
    return true;
}

size_t bh_heap_size_of(const void *pointer) { return size_of(block_of(pointer)); }

bool bh_heap_is_used(const void *pointer) {
    const bh_heap_block_t *block = block_of(pointer);
    if ((uintptr_t)pointer % BH_HEAP_ALIGNMENT != 0U || is_free(block)) return false;
    const size_t size = block->size;
    return size != 0U && size % BH_HEAP_ALIGNMENT == 0U && size <= BH_HEAP_MAX_SIZE &&
           after(block)->before == block;
}

void bh_heap_free(bh_heap_t *heap, void *pointer, void **region) {
    bh_heap_block_t *block = give_back(heap, block_of(pointer));
    *region = block->before == NULL && size_of(after(block)) == 0U ? block : NULL;
}

void bh_heap_remove_region(bh_heap_t *heap, void *region) { list_remove(heap, region); }
