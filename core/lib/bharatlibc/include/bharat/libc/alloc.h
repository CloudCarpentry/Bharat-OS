#ifndef BHARATLIBC_ALLOC_H
#define BHARATLIBC_ALLOC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Memory that is only given out, and taken back all at once */
typedef struct {
    uint8_t *buffer;
    size_t capacity;
    size_t offset;
} bh_fixed_arena_t;

void bh_fixed_arena_init(bh_fixed_arena_t *arena, void *buffer, size_t capacity);
/* alignment: a power of two. NULL if the rest is too small. */
void *bh_fixed_arena_alloc(bh_fixed_arena_t *arena, size_t size, size_t alignment);
void bh_fixed_arena_reset(bh_fixed_arena_t *arena);

/* The heap under malloc(), for a program that wants one of its own in memory that it
 * supplies. It has no lock. Taking and giving back a block takes the same few steps,
 * however many blocks there are (two-level segregated fit). */
#define BH_HEAP_ALIGNMENT 16U
#define BH_HEAP_CLASSES (sizeof(size_t) == 8U ? 34U : 26U)
#define BH_HEAP_MAX_CLASSES 34U
#define BH_HEAP_STEPS 8U /* sizes between two powers of two */

typedef struct bh_heap_block bh_heap_block_t;

typedef struct {
    uint64_t classes;                   /* bit n: steps[n] is not 0 */
    uint8_t steps[BH_HEAP_MAX_CLASSES]; /* bit n: free_blocks[class][n] is not NULL */
    bh_heap_block_t *free_blocks[BH_HEAP_MAX_CLASSES][BH_HEAP_STEPS];
} bh_heap_t; /* starts as {0} */

/* The largest block, and what a region needs besides the size of one block in it */
#define BH_HEAP_MAX_SIZE ((size_t)1 << (sizeof(size_t) == 8U ? 39U : 30U))
#define BH_HEAP_REGION_OVERHEAD (3U * BH_HEAP_ALIGNMENT)

/* False if the memory is too small or too large */
bool bh_heap_add_region(bh_heap_t *heap, void *memory, size_t length);
/* alignment: a power of two. NULL if there is no memory. */
void *bh_heap_alloc(bh_heap_t *heap, size_t size, size_t alignment);
/* Grows or shrinks the block where it is, or returns false and changes nothing */
bool bh_heap_resize(bh_heap_t *heap, void *pointer, size_t size);
size_t bh_heap_size_of(const void *pointer);
/* Whether the pointer is a block that is in use. Finds a block that was freed twice and most
 * pointers from elsewhere, as long as they point to memory that can be read. */
bool bh_heap_is_used(const void *pointer);
/* If the whole region of the block is free now, *region is where it starts, otherwise NULL.
 * (For a region that did not start at a multiple of 16: the first such address in it.) */
void bh_heap_free(bh_heap_t *heap, void *pointer, void **region);
/* Only for a region that bh_heap_free() returned, before anything else is allocated */
void bh_heap_remove_region(bh_heap_t *heap, void *region);

/* malloc() then uses this memory and no other. Call it before the first allocation. */
bool bh_malloc_use_memory(void *memory, size_t length);

#ifdef __cplusplus
}
#endif

#endif /* BHARATLIBC_ALLOC_H */
