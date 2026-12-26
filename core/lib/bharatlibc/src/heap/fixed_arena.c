#include <bharat/libc/alloc.h>

void bh_fixed_arena_init(bh_fixed_arena_t *arena, void *buffer, size_t capacity) {
    if (arena != NULL) *arena = (bh_fixed_arena_t){.buffer = buffer, .capacity = capacity};
}

void *bh_fixed_arena_alloc(bh_fixed_arena_t *arena, size_t size, size_t alignment) {
    if (arena == NULL || arena->buffer == NULL || size == 0U || alignment == 0U ||
        (alignment & (alignment - 1U)) != 0U) return NULL;
    const size_t left = arena->capacity - arena->offset;
    const size_t skipped = (0U - ((uintptr_t)arena->buffer + arena->offset)) & (alignment - 1U);
    if (skipped > left || size > left - skipped) return NULL;
    void *const memory = arena->buffer + arena->offset + skipped;
    arena->offset += skipped + size;
    return memory;
}

void bh_fixed_arena_reset(bh_fixed_arena_t *arena) {
    if (arena != NULL) arena->offset = 0U;
}
